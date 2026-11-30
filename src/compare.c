#define _GNU_SOURCE
#include "work.h"
#include "compare.h"
#include "pdf_text.h"
#include "image_match.h"
#include <errno.h>
#include <math.h>
#include <unistd.h>
#include <glib/gstdio.h>

typedef struct {
    GArray *chars,*boxes,*grams;
    fz_rect bounds;
    unsigned char pixel_hash[16];
    guint32 tiles[16][16];
    int mate;
    gboolean candidate;
    NBImage visual;
} Page;

static void free_page(gpointer data)
{
    Page *p=data;
    nb_image_drop(&p->visual);
    g_array_unref(p->chars);g_array_unref(p->boxes);g_array_unref(p->grams);g_free(p);
}
static void free_row(gpointer data)
{
    CompareRow *r=data;
    for(int i=0;i<2;i++) g_clear_pointer(&r->changed_glyphs[i],g_array_unref);
    g_free(r->reason);g_free(r->excerpt[0]);g_free(r->excerpt[1]);g_free(r);
}
void compare_free(Comparison *c)
{
    if(!c) return;
    for(int i=0;i<2;i++) {
        if(c->ctx) pdf_drop_document(c->ctx,c->doc[i]);
        g_free(c->name[i]);
    }
    fz_drop_context(c->ctx);if(c->rows) g_ptr_array_unref(c->rows);g_free(c);
}
static int gram_order(gconstpointer a,gconstpointer b)
{
    guint64 x=*(const guint64 *)a,y=*(const guint64 *)b;
    return (x>y)-(x<y);
}
static void index_page(fz_context *ctx,pdf_page *page,Page *p)
{
    fz_stext_page *text=body_text(ctx,page);
    fz_pixmap *pix=NULL;fz_var(pix);
    fz_try(ctx) {
        p->bounds=fz_bound_page(ctx,(fz_page *)page);
        float edge=fmaxf(p->bounds.x1-p->bounds.x0,p->bounds.y1-p->bounds.y0);
        if(!isfinite(edge) || edge<=0) fz_throw(ctx,FZ_ERROR_GENERIC,"페이지 크기 오류");
        float scale=fminf(1,1800/edge);
        pix=fz_new_pixmap_from_page_contents(ctx,(fz_page *)page,fz_scale(scale,scale),fz_device_rgb(ctx),0);
        fz_md5_pixmap(ctx,pix,p->pixel_hash);
        if(!nb_image_init(&p->visual,pix->samples,pix->w,pix->h,pix->stride,pix->n,
                         p->bounds.x1-p->bounds.x0,p->bounds.y1-p->bounds.y0))
            fz_throw(ctx,FZ_ERROR_GENERIC,"이미지 페이지 색인 할당 실패");
        /* Coarse visual localization is also available for diagrams without glyphs. */
        for(int y=0;y<pix->h;y++) {
            const unsigned char *rgb=pix->samples+y*pix->stride;
            for(int x=0;x<pix->w;x++,rgb+=3) {
                guint32 *h=&p->tiles[16*y/pix->h][16*x/pix->w];
                *h=(*h ^ ((guint32)rgb[0]<<16 | (guint32)rgb[1]<<8 | rgb[2]))*16777619u;
            }
        }
        for(fz_stext_block *b=text->first_block;b;b=b->next) {
            if(b->type!=FZ_STEXT_BLOCK_TEXT) continue;
            for(fz_stext_line *l=b->u.t.first_line;l;l=l->next) {
                for(fz_stext_char *ch=l->first_char;ch;ch=ch->next) {
                    gunichar rune=ch->c;
                    fz_rect rect=fz_rect_from_quad(ch->quad);
                    g_array_append_val(p->chars,rune);g_array_append_val(p->boxes,rect);
                }
                gunichar newline='\n';fz_rect empty=fz_empty_rect;
                g_array_append_val(p->chars,newline);g_array_append_val(p->boxes,empty);
            }
        }
        gunichar prev=0;
        for(guint i=0;i<p->chars->len;i++) {
            gunichar ch=g_array_index(p->chars,gunichar,i);
            if(g_unichar_isspace(ch)) continue;
            if(prev) {guint64 gram=((guint64)prev<<32)|ch;g_array_append_val(p->grams,gram);}
            prev=ch;
        }
        g_array_sort(p->grams,gram_order);
    }
    fz_always(ctx) {fz_drop_pixmap(ctx,pix);fz_drop_stext_page(ctx,text);}
    fz_catch(ctx) fz_rethrow(ctx);
}
static void load_pages(fz_context *ctx,pdf_document *doc,int *annotations,GPtrArray *pages,const char *stage)
{
    if(pdf_needs_password(ctx,doc) || !pdf_has_permission(ctx,doc,FZ_PERMISSION_COPY))
        fz_throw(ctx,FZ_ERROR_GENERIC,"비밀번호 또는 본문 복사 권한이 필요합니다");
    int count=pdf_count_pages(ctx,doc);
    for(int i=0;i<count;i++) {
        work_progress(ctx,stage,i,count);
        Page *p=g_new0(Page,1);g_ptr_array_add(pages,p);
        p->mate=-1;p->chars=g_array_new(FALSE,FALSE,sizeof(gunichar));
        p->boxes=g_array_new(FALSE,FALSE,sizeof(fz_rect));p->grams=g_array_new(FALSE,FALSE,sizeof(guint64));
        pdf_page *page=pdf_load_page(ctx,doc,i);
        fz_try(ctx) {
            index_page(ctx,page,p);
            for(pdf_annot *a=pdf_first_annot(ctx,page);a;a=pdf_next_annot(ctx,a)) ++*annotations;
        }
        fz_always(ctx) fz_drop_page(ctx,(fz_page *)page);
        fz_catch(ctx) fz_rethrow(ctx);
    }
    work_progress(ctx,stage,count,count);
}
static gboolean equal_text(const Page *a,const Page *b)
{
    return a->chars->len==b->chars->len && (!a->chars->len ||
        !memcmp(a->chars->data,b->chars->data,sizeof(gunichar)*a->chars->len));
}
static gboolean rect_equal(fz_rect a,fz_rect b)
{
    return a.x0==b.x0 && a.x1==b.x1 && a.y0==b.y0 && a.y1==b.y1;
}
static gboolean equal_image(const Page *a,const Page *b)
{
    return rect_equal(a->bounds,b->bounds) && !memcmp(a->pixel_hash,b->pixel_hash,16);
}
static double similarity(const Page *a,const Page *b)
{
    guint i=0,j=0,common=0;
    while(i<a->grams->len && j<b->grams->len) {
        guint64 x=g_array_index(a->grams,guint64,i),y=g_array_index(b->grams,guint64,j);
        if(x==y) ++common;
        if(x<=y) ++i;
        if(y<=x) ++j;
    }
    return common?2.*common/(a->grams->len+(double)b->grams->len):0;
}
typedef struct {int a,b,rank;double score;gboolean visual;NBImageMatch alignment;} Edge;
typedef struct {double best,second;int edge;} Best;
static void consider(Best *best,double value,int index)
{
    if(value>best->best) {best->second=best->best;best->best=value;best->edge=index;}
    else if(value>best->second) best->second=value;
}
static Page *at(GPtrArray *pages,int i) {return g_ptr_array_index(pages,i);}
static void match(fz_context *ctx,GPtrArray *a,GPtrArray *b,GArray *edges)
{
    for(guint i=0;i<a->len;i++) for(guint j=0;j<b->len;j++) {
        if(!j) work_progress(ctx,"페이지 대응",i,a->len);
        Page *x=at(a,i),*y=at(b,j);
        gboolean same=equal_text(x,y);
        Edge e={.a=(int)i,.b=(int)j,.score=1};
        if(same && equal_image(x,y)) e.rank=3;
        else if(same && x->chars->len) e.rank=2;
        else {
            if(!x->chars->len || !y->chars->len) {
                e.alignment=nb_image_match(&x->visual,&y->visual);
                if(!e.alignment.valid) continue;
                e.visual=TRUE;e.score=e.alignment.score;
            } else {
                e.score=similarity(x,y);
                if(e.score<.30) continue;
            }
            e.rank=1;
        }
        g_array_append_val(edges,e);
    }
    work_progress(ctx,"페이지 대응",a->len,a->len);
    /* Resolve stronger evidence first. A tied best remains ambiguous in both directions. */
    for(int rank=3;rank>=1;--rank) {
        work_check(ctx);
        Best *old=g_new0(Best,a->len),*new=g_new0(Best,b->len);
        for(guint k=0;k<edges->len;k++) {
            Edge e=g_array_index(edges,Edge,k);
            if(e.rank!=rank || at(a,e.a)->mate>=0 || at(b,e.b)->mate>=0) continue;
            consider(&old[e.a],e.score,k);consider(&new[e.b],e.score,k);
        }
        for(guint k=0;k<edges->len;k++) {
            Edge e=g_array_index(edges,Edge,k);
            if(at(a,e.a)->mate>=0 || at(b,e.b)->mate>=0) continue;
            if(e.rank!=rank || old[e.a].edge!=(int)k || new[e.b].edge!=(int)k) continue;
            double threshold=e.visual?.92:.72,margin=e.visual?.08:.12;
            if(e.score<threshold || e.score-old[e.a].second<margin || e.score-new[e.b].second<margin) continue;
            /* A weaker match must not claim either end of an unresolved stronger tie. */
            if(at(a,e.a)->candidate || at(b,e.b)->candidate) continue;
            at(a,e.a)->mate=e.b;at(b,e.b)->mate=e.a;
        }
        for(guint k=0;k<edges->len;k++) {
            Edge e=g_array_index(edges,Edge,k);
            if(e.rank==rank && at(a,e.a)->mate<0 && at(b,e.b)->mate<0) {
                at(a,e.a)->candidate=TRUE;at(b,e.b)->candidate=TRUE;
            }
        }
        g_free(old);g_free(new);
    }
}
/* Very short replacements can share no bigrams. Keep an isolated gap
   between the same confirmed neighbors as a positional candidate. */
static void positional_candidates(GPtrArray *a,GPtrArray *b,GArray *edges)
{
    for(guint i=0;i<a->len;i++) {
        Page *p=at(a,i);
        if(p->mate>=0 || p->candidate) continue;
        int left=i?(at(a,i-1)->mate):-1;
        int right=i+1<a->len?at(a,i+1)->mate:(int)b->len;
        if((i && left<0) || (i+1<a->len && right<0) || right-left!=2) continue;
        int j=left+1;
        Page *q=at(b,j);
        if(q->mate>=0 || q->candidate) continue;
        Edge e={.a=(int)i,.b=j,.rank=0};
        g_array_append_val(edges,e);p->candidate=q->candidate=TRUE;
    }
}
static CompareRow *row(Comparison *c,int a,int b,CompareKind kind,const char *reason)
{
    CompareRow *r=g_new0(CompareRow,1);g_ptr_array_add(c->rows,r);
    r->old_page=a+1;r->new_page=b+1;r->kind=kind;r->reason=g_strdup(reason);
    r->mark[0]=r->mark[1]=fz_empty_rect;return r;
}
static void excerpt(CompareRow *r,int side,Page *p,guint first,guint end)
{
    GString *s=g_string_new(NULL);
    /* Keep context on both sides, including for an insertion with an empty old span. */
    guint start=first>18?first-18:0,stop=MIN(p->chars->len,end+18);
    for(guint i=start;i<stop && i-start<200;i++) {
        gunichar ch=g_array_index(p->chars,gunichar,i);
        g_string_append_unichar(s,g_unichar_isspace(ch)?' ':ch);
    }
    if(stop-start>200) g_string_append(s,"…");
    for(guint i=first;i<end;i++)
        r->mark[side]=fz_union_rect(r->mark[side],g_array_index(p->boxes,fz_rect,i));
    r->excerpt[side]=g_string_free(s,FALSE);
}
static gboolean same_words(const Page *a,const Page *b)
{
    guint i=0,j=0;
    while(TRUE) {
        while(i<a->chars->len && g_unichar_isspace(g_array_index(a->chars,gunichar,i))) i++;
        while(j<b->chars->len && g_unichar_isspace(g_array_index(b->chars,gunichar,j))) j++;
        if(i==a->chars->len || j==b->chars->len) return i==a->chars->len && j==b->chars->len;
        if(g_array_index(a->chars,gunichar,i++)!=g_array_index(b->chars,gunichar,j++)) return FALSE;
    }
}
static void mark_visual(CompareRow *r,Page *a,Page *b)
{
    Page *pages[]={a,b};
    for(int y=0;y<16;y++) for(int x=0;x<16;x++) {
        if(a->tiles[y][x]==b->tiles[y][x]) continue;
        for(int side=0;side<2;side++) {
            fz_rect bounds=pages[side]->bounds;
            float w=(bounds.x1-bounds.x0)/16,h=(bounds.y1-bounds.y0)/16;
            fz_rect tile=fz_make_rect(bounds.x0+x*w,bounds.y0+y*h,bounds.x0+(x+1)*w,bounds.y0+(y+1)*h);
            r->mark[side]=fz_union_rect(r->mark[side],tile);
        }
    }
}
/* Prefix/suffix text can also move on a page with a separate text edit.
   Retain individual glyph boxes for the visual comparison in F2. */
static void changed_glyphs(CompareRow *r,Page *p,Page *other,int side,guint first,guint end,guint other_end)
{
    GArray *boxes=r->changed_glyphs[side]=g_array_new(FALSE,FALSE,sizeof(fz_rect));
    for(guint i=0;i<p->boxes->len;i++) {
        fz_rect box=g_array_index(p->boxes,fz_rect,i);
        if(fz_is_empty_rect(box)) continue;
        if(i<first || i>=end) {
            guint j=i<first?i:other_end+(i-end);
            if(rect_equal(box,g_array_index(other->boxes,fz_rect,j))) continue;
        }
        g_array_append_val(boxes,box);
    }
}
static void describe(CompareRow *r,Page *a,Page *b)
{
    gboolean same=equal_text(a,b);
    guint first=0,x=a->chars->len,y=b->chars->len;
    if(!same) {
        while(first<x && first<y && g_array_index(a->chars,gunichar,first)==g_array_index(b->chars,gunichar,first)) first++;
        while(x>first && y>first && g_array_index(a->chars,gunichar,x-1)==g_array_index(b->chars,gunichar,y-1)) {x--;y--;}
        if(r->kind!=CANDIDATE) r->kind=same_words(a,b)?LAYOUT_EDIT:TEXT_EDIT;
    } else if(!equal_image(a,b)) {
        while(first<x && rect_equal(g_array_index(a->boxes,fz_rect,first),g_array_index(b->boxes,fz_rect,first))) first++;
        gboolean layout=first<x || !rect_equal(a->bounds,b->bounds);
        if(r->kind!=CANDIDATE) r->kind=layout?LAYOUT_EDIT:GRAPHIC_EDIT;
        if(!layout) {mark_visual(r,a,b);return;}
        if(first==x) first=0;
        else while(x>first && rect_equal(g_array_index(a->boxes,fz_rect,x-1),g_array_index(b->boxes,fz_rect,x-1))) x--;
        y=x;
    } else return;
    if(r->kind==TEXT_EDIT || r->kind==LAYOUT_EDIT) {
        changed_glyphs(r,a,b,0,first,x,y);changed_glyphs(r,b,a,1,first,y,x);
    }
    excerpt(r,0,a,first,x);excerpt(r,1,b,first,y);
}
static void build_rows(fz_context *ctx,Comparison *c,GPtrArray *a,GPtrArray *b)
{
    GArray *edges=g_array_new(FALSE,FALSE,sizeof(Edge));
    fz_try(ctx) {
        match(ctx,a,b,edges);
        work_progress(ctx,"결과 준비",0,0);
        positional_candidates(a,b,edges);
        for(guint k=0;k<edges->len;k++) {
            work_check(ctx);
            Edge e=g_array_index(edges,Edge,k);Page *x=at(a,e.a),*y=at(b,e.b);
            gboolean confirmed=x->mate==e.b;
            if(!confirmed && (x->mate>=0 || y->mate>=0)) continue;
            char *reason;
            if(e.rank==3) reason=g_strdup(confirmed?"본문 문자열·페이지 크기·본문 렌더 일치":"동일 본문·렌더 반복, 대응 모호");
            else if(e.rank==2) reason=g_strdup(confirmed?"동일 문자열, 본문 렌더 또는 페이지 크기 차이":"동일 문자열의 경쟁 후보");
            else if(e.rank==0) reason=g_strdup("양쪽에 한 쪽씩 남은 같은 위치, 문자열 근거 부족");
            else if(e.visual) reason=g_strdup_printf("이미지 대응 %.3f · %s · 여백·배율 보정",e.score,
                confirmed?"양방향 단독 우세":"유사도 부족 또는 경쟁 후보");
            else reason=g_strdup_printf("인접 문자쌍 유사도 %.2f · %s",e.score,confirmed?"양방향 단독 우세":"약한 근거 또는 경쟁 후보");
            CompareRow *r=row(c,e.a,e.b,confirmed?SAME:CANDIDATE,reason);g_free(reason);
            if(e.visual) {
                r->image_matched=TRUE;r->image_score=e.score;
                r->image_transform=fz_make_matrix(e.alignment.sx,0,0,e.alignment.sy,
                    y->bounds.x0+e.alignment.tx-e.alignment.sx*x->bounds.x0,
                    y->bounds.y0+e.alignment.ty-e.alignment.sy*x->bounds.y0);
                if(confirmed) r->kind=GRAPHIC_EDIT;
                r->mark[0]=x->bounds;r->mark[1]=y->bounds;
            } else describe(r,x,y);
            if(confirmed) for(guint i=0;i<a->len;i++) {
                int other=at(a,i)->mate;
                if(other>=0 && (((int)i<e.a && other>e.b) || ((int)i>e.a && other<e.b))) {
                    r->reordered=TRUE;
                    char *evidence=g_strdup_printf("%s · 구 %u쪽→신 %d쪽과 상대 순서 역전",r->reason,i+1,other+1);
                    g_free(r->reason);r->reason=evidence;break;
                }
            }
        }
        for(guint i=0;i<a->len;i++) if(at(a,i)->mate<0 && !at(a,i)->candidate)
            row(c,i,-1,REMOVED,"신 문서에서 대응 근거 없음");
        for(guint i=0;i<b->len;i++) if(at(b,i)->mate<0 && !at(b,i)->candidate)
            row(c,-1,i,ADDED,"구 문서에서 대응 근거 없음");
    }
    fz_always(ctx) g_array_unref(edges);
    fz_catch(ctx) fz_rethrow(ctx);
}
GPtrArray *compare_page_rows(fz_context *ctx,pdf_document *old,pdf_document *new,int annotations[2])
{
    Comparison c={.rows=g_ptr_array_new_with_free_func(free_row)};
    GPtrArray *a=g_ptr_array_new_with_free_func(free_page),*b=g_ptr_array_new_with_free_func(free_page);
    fz_try(ctx) {
        load_pages(ctx,old,&annotations[0],a,"구 문서 읽기");
        load_pages(ctx,new,&annotations[1],b,"새 문서 읽기");
        build_rows(ctx,&c,a,b);
    }
    fz_always(ctx) {g_ptr_array_unref(a);g_ptr_array_unref(b);}
    fz_catch(ctx) {g_ptr_array_unref(c.rows);fz_rethrow(ctx);}
    return c.rows;
}
Comparison *compare_open(const char *old_path,const char *new_path,GError **error)
{
    Comparison *c=g_new0(Comparison,1);
    c->name[0]=g_filename_display_basename(old_path);c->name[1]=g_filename_display_basename(new_path);
    fz_context *ctx=c->ctx=fz_new_context(NULL,NULL,FZ_STORE_DEFAULT);
    if(!ctx) {g_set_error_literal(error,G_FILE_ERROR,G_FILE_ERROR_NOMEM,"MuPDF 초기화 실패");compare_free(c);return NULL;}
    gboolean ok=TRUE;fz_var(ok);
    fz_try(ctx) {
        work_progress(ctx,"문서 열기",0,0);
        c->doc[0]=pdf_open_document(ctx,old_path);c->doc[1]=pdf_open_document(ctx,new_path);
        c->rows=compare_page_rows(ctx,c->doc[0],c->doc[1],c->annotations);
    }
    fz_catch(ctx) {g_set_error_literal(error,G_FILE_ERROR,G_FILE_ERROR_FAILED,fz_caught_message(ctx));ok=FALSE;}
    if(!ok) {compare_free(c);return NULL;}
    return c;
}
const char *compare_kind(CompareKind kind)
{
    static const char *names[]={"동일","본문 변경","배치 변경","시각 변경","추가","미대응 · 삭제 추정","대응 후보"};
    return names[kind];
}
static void field(GString *s,const char *value)
{
    for(const char *p=value?value:"";*p;p++) g_string_append_c(s,strchr("\t\r\n",*p)?' ':*p);
}
char *compare_report(const Comparison *c)
{
    GString *s=g_string_new("# 구 문서\t");field(s,c->name[0]);g_string_append(s,"\n# 신 문서\t");field(s,c->name[1]);
    g_string_append_printf(s,"\n# 비교에서 제외한 별도 주석\t구 %d\t신 %d\n",c->annotations[0],c->annotations[1]);
    g_string_append(s,"# 본문 렌더에 합쳐진 필기와 자료 수정의 작성 원인은 구분할 수 없음\n구 PDF쪽\t신 PDF쪽\t변경 유형\t근거\t구 구절\t신 구절\n");
    for(guint i=0;i<c->rows->len;i++) {
        CompareRow *r=g_ptr_array_index(c->rows,i);
        if(r->old_page) g_string_append_printf(s,"%d",r->old_page);
        g_string_append_c(s,'\t');
        if(r->new_page) g_string_append_printf(s,"%d",r->new_page);
        g_string_append_printf(s,"\t%s%s\t",r->reordered?"재배열 · ":"",compare_kind(r->kind));
        field(s,r->reason);g_string_append_c(s,'\t');field(s,r->excerpt[0]);g_string_append_c(s,'\t');field(s,r->excerpt[1]);g_string_append_c(s,'\n');
    }
    return g_string_free(s,FALSE);
}
gboolean compare_save(const Comparison *c,const char *path,GError **error)
{
    char *text=compare_report(c),*tmp=g_strconcat(path,".XXXXXX",NULL);
    int fd=g_mkstemp(tmp);
    gboolean ok=fd>=0;
    if(ok) {
        size_t left=strlen(text);
        const char *p=text;
        while(left) {
            ssize_t n=write(fd,p,left);
            if(n<0 && errno==EINTR) continue;
            if(n<=0) {ok=FALSE;break;}
            p+=n;left-=n;
        }
        if(close(fd)!=0) ok=FALSE;
        if(ok) ok=link(tmp,path)==0;
    }
    if(!ok) g_set_error(error,G_FILE_ERROR,g_file_error_from_errno(errno),"보고서 저장 실패 (%s): %s",path,g_strerror(errno));
    if(fd>=0) g_unlink(tmp);
    g_free(tmp);g_free(text);return ok;
}
