#define _GNU_SOURCE
#include "study.h"
#include "pdf_text.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <glib/gstdio.h>

static void note_free(gpointer data)
{
    StudyNote *n=data;
    g_free(n->kind);g_free(n->label);g_free(n->memo);g_free(n->context);g_free(n->title);
    g_free(n->tags);g_free(n->search);g_free(n->status);g_free(n);
}
void study_free(Study *s)
{
    if(!s) return;
    if(s->ctx) {pdf_drop_document(s->ctx,s->doc);fz_drop_context(s->ctx);}
    g_free(s->bytes);g_free(s->name);g_free(s->hash);g_free(s->labels_dir);
    g_ptr_array_unref(s->notes);g_free(s);
}
char *study_fold(const char *s)
{
    char *lower=g_utf8_casefold(s,-1);
    char *norm=g_utf8_normalize(lower,-1,G_NORMALIZE_NFC);
    GString *out=g_string_new(NULL);
    gboolean space=FALSE;
    for(const char *p=norm;*p;p=g_utf8_next_char(p)) {
        gunichar c=g_utf8_get_char(p);
        if(g_unichar_isspace(c)) space=TRUE;
        else {
            if(space && out->len) g_string_append_c(out,' ');
            space=FALSE;g_string_append_unichar(out,c);
        }
    }
    g_free(norm);g_free(lower);return g_string_free(out,FALSE);
}
static void index_note(StudyNote *n)
{
    char *text=g_strjoin("\x1f",n->memo,n->context,n->title,n->tags,NULL);
    g_free(n->search);n->search=study_fold(text);g_free(text);
}
gboolean study_matches(const StudyNote *n,const char *folded_query)
{
    return strstr(n->search,folded_query)!=NULL;
}
static char *label_path(Study *s,StudyNote *n)
{
    return g_strdup_printf("%s/%d-%d.ini",s->labels_dir,n->page,n->object);
}
static gboolean load_label(Study *s,StudyNote *n,GError **error)
{
    char *path=label_path(s,n);
    GKeyFile *k=g_key_file_new();
    GError *err=NULL;
    gboolean loaded=g_key_file_load_from_file(k,path,G_KEY_FILE_NONE,&err);
    if(!loaded && g_error_matches(err,G_FILE_ERROR,G_FILE_ERROR_NOENT)) {
        /* Read existing labels from the previous application's data directory. */
        char *name=g_strdup_printf("%d-%d.ini",n->page,n->object);
        char *legacy=g_build_filename(g_get_user_data_dir(),"notecarry","notes",s->hash,name,NULL);
        g_clear_error(&err);
        loaded=g_key_file_load_from_file(k,legacy,G_KEY_FILE_NONE,&err);
        g_free(legacy);g_free(name);
    }
    if(loaded) {
        n->title=g_key_file_get_string(k,"note","title",&err);
        if(!err) n->tags=g_key_file_get_string(k,"note","tags",&err);
    } else if(g_error_matches(err,G_FILE_ERROR,G_FILE_ERROR_NOENT)) {
        g_clear_error(&err);n->title=g_strdup("");n->tags=g_strdup("");
    }
    g_key_file_unref(k);g_free(path);
    if(err) {g_propagate_error(error,err);return FALSE;}
    return TRUE;
}
gboolean study_label(Study *s,StudyNote *n,const char *title,const char *tags,GError **error)
{
    if(g_mkdir_with_parents(s->labels_dir,0700)<0) {
        g_set_error(error,G_FILE_ERROR,g_file_error_from_errno(errno),"제목·태그 폴더: %s",g_strerror(errno));
        return FALSE;
    }
    char *path=label_path(s,n);
    GKeyFile *k=g_key_file_new();
    g_key_file_set_string(k,"note","title",title);g_key_file_set_string(k,"note","tags",tags);
    gsize size;
    char *data=g_key_file_to_data(k,&size,NULL);
    gboolean ok=g_file_set_contents_full(path,data,size,G_FILE_SET_CONTENTS_CONSISTENT,0600,error);
    if(ok) {
        char *t=g_strdup(title),*u=g_strdup(tags);
        g_free(n->title);g_free(n->tags);n->title=t;n->tags=u;index_note(n);
    }
    g_free(path);g_free(data);g_key_file_unref(k);return ok;
}

static char *reference_text(fz_context *ctx,fz_stext_page *text,pdf_annot *a)
{
    gboolean markup=pdf_annot_has_quad_points(ctx,a);
    int quads=markup?pdf_annot_quad_point_count(ctx,a):0;
    GString *out=g_string_new(NULL);
    fz_try(ctx) {
        for(int i=0;i<MAX(quads,1);++i) {
            fz_rect r=quads?fz_rect_from_quad(pdf_annot_quad_point(ctx,a,i)):pdf_bound_annot(ctx,a);
            char *part=fz_copy_rectangle(ctx,text,r,0);
            if(*g_strstrip(part)) {
                if(out->len) g_string_append_c(out,' ');
                g_string_append(out,part);
            }
            fz_free(ctx,part);
        }
    }
    fz_catch(ctx) {g_string_free(out,TRUE);fz_rethrow(ctx);}
    return g_string_free(out,FALSE);
}

Study *study_open(const char *path,GError **error)
{
    Study *s=g_new0(Study,1);
    s->notes=g_ptr_array_new_with_free_func(note_free);
    gsize len;
    if(!g_file_get_contents(path,&s->bytes,&len,error)) {study_free(s);return NULL;}
    s->name=g_filename_display_basename(path);
    s->hash=g_compute_checksum_for_data(G_CHECKSUM_SHA256,(guchar *)s->bytes,len);
    s->labels_dir=g_build_filename(g_get_user_data_dir(),"notebridge","notes",s->hash,NULL);
    fz_context *ctx=s->ctx=fz_new_context(NULL,NULL,FZ_STORE_DEFAULT);
    if(!ctx) {
        g_set_error_literal(error,G_FILE_ERROR,G_FILE_ERROR_NOMEM,"MuPDF 초기화 실패");study_free(s);return NULL;
    }
    fz_stream *stream=NULL;pdf_page *p=NULL;fz_stext_page *text=NULL;
    fz_var(stream);fz_var(p);fz_var(text);
    fz_try(ctx) {
        stream=fz_open_memory(ctx,(unsigned char *)s->bytes,len);
        s->doc=pdf_open_document_with_stream(ctx,stream);
        if(pdf_needs_password(ctx,s->doc) || !pdf_has_permission(ctx,s->doc,FZ_PERMISSION_COPY))
            fz_throw(ctx,FZ_ERROR_GENERIC,"비밀번호 또는 복사 권한이 필요합니다");
        int pages=pdf_count_pages(ctx,s->doc);
        for(int i=0;i<pages;++i) {
            p=pdf_load_page(ctx,s->doc,i);
            if(pdf_first_annot(ctx,p)) text=body_text(ctx,p);
            char label[128]={0};
            pdf_page_label(ctx,s->doc,i,label,sizeof label);
            for(pdf_annot *a=pdf_first_annot(ctx,p);a;a=pdf_next_annot(ctx,a)) {
                StudyNote *n=g_new0(StudyNote,1);g_ptr_array_add(s->notes,n);
                n->page=i+1;n->label=g_strdup(label);
                n->object=pdf_to_num(ctx,pdf_annot_obj(ctx,a));n->rect=pdf_bound_annot(ctx,a);
                n->kind=g_strdup(pdf_string_from_annot_type(ctx,pdf_annot_type(ctx,a)));
                const char *memo=pdf_annot_contents(ctx,a);
                n->memo=g_strdup(memo?memo:"");n->context=reference_text(ctx,text,a);
                n->status=g_strdup("미확인 (B 단독)");
                if(!load_label(s,n,error)) fz_throw(ctx,FZ_ERROR_GENERIC,"제목·태그 읽기 실패");
                index_note(n);
            }
            fz_drop_stext_page(ctx,text);text=NULL;fz_drop_page(ctx,(fz_page *)p);p=NULL;
        }
    }
    fz_always(ctx) {fz_drop_stext_page(ctx,text);fz_drop_page(ctx,(fz_page *)p);fz_drop_stream(ctx,stream);}
    fz_catch(ctx) {
        if(error && !*error) g_set_error_literal(error,G_FILE_ERROR,G_FILE_ERROR_FAILED,fz_caught_message(ctx));
        study_free(s);return NULL;
    }
    return s;
}

/* Match an explicit F2 report to the immutable source bytes. A report may
   also contain page and visual candidates which are not PDF annotations. */
gboolean study_report(Study *s,const char *path,GError **error)
{
    char *data=NULL;
    if(!g_file_get_contents(path,&data,NULL,error)) return FALSE;
    char **lines=g_strsplit(data,"\n",-1);
    char *signature=g_strdup_printf("# B-SHA256\t%s",s->hash);
    GHashTable *statuses=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,g_free);
    gboolean matched=FALSE,header=FALSE,valid=TRUE;
    for(char **line=lines;*line && valid;++line) {
        if(!strcmp(*line,signature)) {matched=TRUE;continue;}
        if(!**line || g_str_has_prefix(*line,"# ")) continue;
        if(!header) {
            header=!strcmp(*line,"status\tb_page\tb_object\tc_page\tkind\tb_rect\tc_rect\treason\tmemo");
            valid=header;continue;
        }
        char **v=g_strsplit(*line,"\t",-1);
        valid=g_strv_length(v)==9;
        if(valid && strcmp(v[2],"0")) {
            const char *name=!strcmp(v[0],"placed")?"이전됨":!strcmp(v[0],"review")?"검수 대기":
                             !strcmp(v[0],"archived")?"미이동 보관":NULL;
            char *key=g_strdup_printf("%s:%s",v[1],v[2]);
            valid=name && !g_hash_table_contains(statuses,key);
            if(valid) {
                char *status=g_strdup_printf("%s · %s",name,v[7]);
                if(!strcmp(v[0],"placed")) {
                    char *with_page=g_strdup_printf("%s · C %s쪽",status,v[3]);g_free(status);status=with_page;
                }
                g_hash_table_insert(statuses,key,status);
            } else g_free(key);
        }
        g_strfreev(v);
    }
    if(valid && matched && header) {
        for(guint i=0;i<s->notes->len;++i) {
            StudyNote *n=g_ptr_array_index(s->notes,i);
            char *key=g_strdup_printf("%d:%d",n->page,n->object);
            const char *status=g_hash_table_lookup(statuses,key);
            g_free(n->status);n->status=g_strdup(status?status:"미확인 (보고서에 없음)");g_free(key);
        }
    } else g_set_error_literal(error,G_FILE_ERROR,G_FILE_ERROR_INVAL,"보고서 형식 또는 원본 B SHA-256이 일치하지 않습니다.");
    g_hash_table_unref(statuses);g_free(signature);g_strfreev(lines);g_free(data);
    return valid && matched && header;
}

static gboolean save_region(Study *s,StudyNote *n,const char *path,GError **error)
{
    fz_context *ctx=s->ctx;
    pdf_page *p=NULL;
    fz_pixmap *pix=NULL;fz_device *dev=NULL;
    fz_var(p);fz_var(pix);fz_var(dev);
    fz_try(ctx) {
        p=pdf_load_page(ctx,s->doc,n->page-1);
        fz_rect bounds=fz_bound_page(ctx,(fz_page *)p);
        fz_rect r=fz_intersect_rect(fz_expand_rect(n->rect,12),bounds);
        if(fz_is_empty_rect(r)) fz_throw(ctx,FZ_ERROR_GENERIC,"페이지 밖의 필기 영역");
        float scale=fminf(2,1800/fmaxf(r.x1-r.x0,r.y1-r.y0));
        fz_matrix m=fz_scale(scale,scale);
        pix=fz_new_pixmap_with_bbox(ctx,fz_device_rgb(ctx),fz_round_rect(fz_transform_rect(r,m)),NULL,0);
        fz_clear_pixmap_with_value(ctx,pix,255);
        dev=fz_new_draw_device(ctx,fz_identity,pix);
        fz_run_page(ctx,(fz_page *)p,dev,m,NULL);
        fz_close_device(ctx,dev);
        fz_save_pixmap_as_png(ctx,pix,path);
    }
    fz_always(ctx) {fz_drop_device(ctx,dev);fz_drop_pixmap(ctx,pix);fz_drop_page(ctx,(fz_page *)p);}
    fz_catch(ctx) {
        g_set_error_literal(error,G_FILE_ERROR,G_FILE_ERROR_FAILED,fz_caught_message(ctx));return FALSE;
    }
    return TRUE;
}

/* Keep PDF strings and user labels literal in Markdown, including multiline
   PDF comments. Only generated ASCII filenames enter image links. */
static char *literal(const char *text)
{
    GString *out=g_string_new(NULL);
    for(const char *p=text;*p;++p) {
        if(*p=='\n' || *p=='\r' || *p=='\t') g_string_append_c(out,' ');
        else if(*p=='<') g_string_append(out,"&lt;");
        else if(*p=='>') g_string_append(out,"&gt;");
        else if(*p=='&') g_string_append(out,"&amp;");
        else {if(strchr("\\*_`[]!|~",*p)) g_string_append_c(out,'\\');g_string_append_c(out,*p);}
    }
    return g_string_free(out,FALSE);
}
static void field(GString *md,const char *label,const char *value)
{
    char *escaped=literal(*value?value:"없음");
    g_string_append_printf(md,"- %s: %s\n",label,escaped);g_free(escaped);
}
gboolean study_export(Study *s,const char *dest,GError **error)
{
    guint selected=0;
    for(guint i=0;i<s->notes->len;++i) if(((StudyNote *)g_ptr_array_index(s->notes,i))->selected) ++selected;
    if(!selected) {g_set_error_literal(error,G_FILE_ERROR,G_FILE_ERROR_INVAL,"선택한 필기가 없습니다.");return FALSE;}
    char *tmp=g_strconcat(dest,".tmp-XXXXXX",NULL);
    if(!g_mkdtemp(tmp)) {
        g_set_error(error,G_FILE_ERROR,g_file_error_from_errno(errno),"출력 폴더 생성 실패: %s",g_strerror(errno));
        g_free(tmp);return FALSE;
    }
    GString *md=g_string_new("# 필기 복습 자료\n\n");
    field(md,"원본 문서",s->name);field(md,"원본 SHA-256",s->hash);
    GPtrArray *files=g_ptr_array_new_with_free_func(g_free);
    gboolean ok=TRUE;
    for(guint i=0;i<s->notes->len && ok;++i) {
        StudyNote *n=g_ptr_array_index(s->notes,i);
        if(!n->selected) continue;
        char *image=g_strdup_printf("p%d-obj%d.png",n->page,n->object);
        char *path=g_build_filename(tmp,image,NULL);g_ptr_array_add(files,path);
        ok=save_region(s,n,path,error);
        char *heading=literal(*n->title?n->title:n->kind);
        g_string_append_printf(md,"\n## %s · PDF %d쪽 · 객체 %d\n\n",heading,n->page,n->object);
        g_free(heading);
        field(md,"문서 페이지 라벨",n->label);field(md,"유형",n->kind);
        g_string_append_printf(md,"- 원본 위치 (pt, 좌상단 기준): %.2f, %.2f – %.2f, %.2f\n",
                               n->rect.x0,n->rect.y0,n->rect.x1,n->rect.y1);
        field(md,"태그",n->tags);field(md,"메모",n->memo);field(md,"주변 참고 본문",n->context);
        field(md,"이전·검수 상태",n->status);
        g_string_append_printf(md,"\n![원문 필기 영역](%s)\n",image);g_free(image);
    }
    char *index=g_build_filename(tmp,"review.md",NULL);g_ptr_array_add(files,index);
    if(ok) ok=g_file_set_contents(index,md->str,md->len,error);
    if(ok && renameat2(AT_FDCWD,tmp,AT_FDCWD,dest,RENAME_NOREPLACE)<0) {
        g_set_error(error,G_FILE_ERROR,g_file_error_from_errno(errno),"새 폴더 이름이 필요합니다: %s",g_strerror(errno));
        ok=FALSE;
    }
    if(!ok) {for(guint i=0;i<files->len;++i) g_unlink(g_ptr_array_index(files,i));g_rmdir(tmp);}
    g_ptr_array_unref(files);g_string_free(md,TRUE);g_free(tmp);return ok;
}
