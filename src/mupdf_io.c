#define _GNU_SOURCE
#include "mupdf_io.h"
#include "pdf_text.h"
#include "local_match.h"
#include "work.h"
#include "visual_review.h"
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static pdf_document *open_pdf(fz_context *ctx, const char *path)
{
    pdf_document *doc = pdf_open_document(ctx, path);
    if (pdf_needs_password(ctx, doc)) {
        pdf_drop_document(ctx, doc);
        fz_throw(ctx, FZ_ERROR_GENERIC, "비밀번호 필요: %s", path);
    }
    return doc;
}

typedef struct { size_t chars, notes; } Counts;

static void inspect_note(fz_context *ctx,pdf_annot *a,fz_stext_page *text)
{
    enum pdf_annot_type type=pdf_annot_type(ctx,a);
    fz_rect r=pdf_bound_annot(ctx,a);
    float color[4];
    int n=0;
    pdf_annot_color(ctx,a,&n,color);
    printf("annot %s obj=%d bounds=%.3f,%.3f,%.3f,%.3f opacity=%.3f color=",
           pdf_string_from_annot_type(ctx,type),pdf_to_num(ctx,pdf_annot_obj(ctx,a)),
           r.x0,r.y0,r.x1,r.y1,pdf_annot_opacity(ctx,a));
    for(int k=0;k<n;++k) printf("%s%.3f",k?",":"",color[k]);
    if(type==PDF_ANNOT_INK)
        printf(" strokes=%d width=%.3f",pdf_annot_ink_list_count(ctx,a),pdf_annot_border_width(ctx,a));
    if(type==PDF_ANNOT_HIGHLIGHT)
        printf(" quads=%d",pdf_annot_quad_point_count(ctx,a));
    fputs(" memo=",stdout);
    tsv_string(stdout,pdf_annot_contents(ctx,a));
    if(type==PDF_ANNOT_INK || type==PDF_ANNOT_HIGHLIGHT) {
        int count=type==PDF_ANNOT_HIGHLIGHT?pdf_annot_quad_point_count(ctx,a):1;
        fputs(type==PDF_ANNOT_INK?" bounds_text=":" quad_text=",stdout);
        for(int k=0;k<count;++k) {
            fz_rect box=type==PDF_ANNOT_INK?r:fz_rect_from_quad(pdf_annot_quad_point(ctx,a,k));
            char *quote=fz_copy_rectangle(ctx,text,box,0);
            if(k) putchar('|');
            tsv_string(stdout,quote);
            fz_free(ctx,quote);
        }
    }
    putchar('\n');
}

static void inspect_page(fz_context *ctx, pdf_page *page, int number, int details, Counts *total)
{
    fz_stext_page *text = body_text(ctx, page);
    printf("page %d\n", number);
    fz_try(ctx) {
        for (fz_stext_block *b = text->first_block; b; b = b->next) {
            if (b->type != FZ_STEXT_BLOCK_TEXT) continue;
            for (fz_stext_line *l = b->u.t.first_line; l; l = l->next) {
                for (fz_stext_char *ch = l->first_char; ch; ch = ch->next) {
                    ++total->chars;
                    if (details==2) continue;
                    if (details==1) {
                        fz_quad q = ch->quad;
                        printf("U+%04X quad %.3f %.3f %.3f %.3f %.3f %.3f %.3f %.3f\n",
                            ch->c,q.ul.x,q.ul.y,q.ur.x,q.ur.y,q.ll.x,q.ll.y,q.lr.x,q.lr.y);
                    } else {
                        char bytes[8];
                        int len = fz_runetochar(bytes, ch->c);
                        fwrite(bytes, 1, len, stdout);
                    }
                }
                if (!details) putchar('\n');
            }
        }
        for (pdf_annot *a=pdf_first_annot(ctx,page); a; a=pdf_next_annot(ctx,a)) {
            ++total->notes;
            inspect_note(ctx,a,text);
        }
    }
    fz_always(ctx) fz_drop_stext_page(ctx,text);
    fz_catch(ctx) fz_rethrow(ctx);
}

int mu_inspect(const char *path, int details)
{
    fz_context *ctx = fz_new_context(NULL,NULL,FZ_STORE_DEFAULT);
    if (!ctx) return 1;
    pdf_document *doc = NULL;
    pdf_page *page = NULL;
    int rc = 0;
    fz_var(doc); fz_var(page);
    fz_try(ctx) {
        doc = open_pdf(ctx,path);
        if(details==2) {
            const char *keys[]={FZ_META_INFO_CREATOR,FZ_META_INFO_PRODUCER};
            for(size_t i=0;i<2;++i) {
                char value[512];
                if(fz_lookup_metadata(ctx,(fz_document *)doc,keys[i],value,sizeof value)>0) {
                    printf("%s=",keys[i]); tsv_string(stdout,value); putchar('\n');
                }
            }
        }
        Counts total = {0};
        int pages = pdf_count_pages(ctx,doc);
        for (int i=0; i<pages; ++i) {
            page = pdf_load_page(ctx,doc,i);
            inspect_page(ctx,page,i+1,details,&total);
            fz_drop_page(ctx,(fz_page *)page);
            page = NULL;
        }
        printf("MuPDF %s pages=%d chars=%zu annotations=%zu\n",FZ_VERSION,pages,total.chars,total.notes);
    }
    fz_always(ctx) {
        fz_drop_page(ctx,(fz_page *)page);
        pdf_drop_document(ctx,doc);
    }
    fz_catch(ctx) { fprintf(stderr,"%s\n",fz_caught_message(ctx)); rc=1; }
    fz_drop_context(ctx);
    return rc;
}

typedef struct {
    unsigned char bytes[32], text[32];
    int has_text;
    fz_point anchor;
} Fingerprint;

static void fingerprint(fz_context *ctx, pdf_page *page, Fingerprint *key)
{
    memset(key,0,sizeof *key);
    fz_rect box;
    fz_matrix transform;
    pdf_page_transform(ctx,page,&box,&transform);
    fz_rect view = fz_bound_page(ctx,(fz_page *)page);
    double pixels = ceil(view.x1-view.x0)*ceil(view.y1-view.y0);
    if (!(pixels>0 && pixels<=16000000))
        fz_throw(ctx,FZ_ERROR_GENERIC,"페이지 렌더 크기 제한 (16 MP)");
    fz_pixmap *pix = fz_new_pixmap_from_page_contents(ctx,(fz_page *)page,
        fz_identity,fz_device_rgb(ctx),0);
    fz_sha256 hash;
    fz_sha256_init(&hash);
    fz_sha256_update(&hash,(unsigned char *)&box,sizeof box);
    fz_sha256_update(&hash,(unsigned char *)&transform,sizeof transform);
    for (int y=0; y<pix->h; ++y)
        fz_sha256_update(&hash,pix->samples+y*pix->stride,(size_t)pix->w*pix->n);
    fz_drop_pixmap(ctx,pix);

    fz_sha256 words;
    fz_sha256_init(&words);
    fz_stext_page *text = body_text(ctx,page);
    for (fz_stext_block *b=text->first_block; b; b=b->next) {
        if (b->type!=FZ_STEXT_BLOCK_TEXT) continue;
        for (fz_stext_line *l=b->u.t.first_line; l; l=l->next)
            for (fz_stext_char *ch=l->first_char; ch; ch=ch->next) {
                if(!key->has_text) { key->anchor=ch->origin; key->has_text=1; }
                fz_sha256_update(&words,(unsigned char *)&ch->c,sizeof ch->c);
                fz_sha256_update(&hash,(unsigned char *)&ch->c,sizeof ch->c);
                fz_sha256_update(&hash,(unsigned char *)&ch->quad,sizeof ch->quad);
            }
    }
    fz_drop_stext_page(ctx,text);
    fz_sha256_final(&hash,key->bytes);
    fz_sha256_final(&words,key->text);
}

/* These fields have no reference to a source page or another annotation.
   An appearance stream and its resources are grafted into the new document. */
static const char *const fields[] = {
    "Rect","Contents","QuadPoints","InkList","C","CA","BS","Border","F",
    "Name","T","M","CreationDate","Subj","NM","Open","AP","AS",
    "FlexcilObjectKeyV1","FlexcilType","FlexcilDrawingMode","FlexcilRotate","FlexcilSquareCapPoints","Rotate","ca",NULL
};

static int supported(fz_context *ctx,pdf_annot *annot)
{
    enum pdf_annot_type type=pdf_annot_type(ctx,annot);
    if (type!=PDF_ANNOT_HIGHLIGHT && type!=PDF_ANNOT_TEXT && type!=PDF_ANNOT_INK) return 0;
    pdf_obj *obj=pdf_annot_obj(ctx,annot);
    for (int i=0; i<pdf_dict_len(ctx,obj); ++i) {
        const char *name=pdf_to_name(ctx,pdf_dict_get_key(ctx,obj,i));
        if (!strcmp(name,"P") || !strcmp(name,"Type") || !strcmp(name,"Subtype")) continue;
        pdf_obj *v=pdf_dict_get_val(ctx,obj,i);
        if (((!strcmp(name,"FlexcilObjectKeyV1") || !strcmp(name,"FlexcilSquareCapPoints")) && !pdf_is_string(ctx,v)) ||
            ((!strcmp(name,"FlexcilType") || !strcmp(name,"FlexcilDrawingMode") || !strcmp(name,"FlexcilRotate") || !strcmp(name,"Rotate")) && !pdf_is_int(ctx,v)) ||
            (!strcmp(name,"ca") && !pdf_is_number(ctx,v))) return 0;
        int k=0;
        while (fields[k] && strcmp(name,fields[k])) ++k;
        if (!fields[k]) return 0;
    }
    return 1;
}

static int same_position(fz_context *ctx,pdf_annot *a,pdf_annot *b)
{
    pdf_obj *x=pdf_annot_obj(ctx,a), *y=pdf_annot_obj(ctx,b);
    fz_rect r=pdf_dict_get_rect(ctx,x,PDF_NAME(Rect)), s=pdf_dict_get_rect(ctx,y,PDF_NAME(Rect));
    return pdf_annot_type(ctx,a)==pdf_annot_type(ctx,b)
        && !strcmp(pdf_annot_contents(ctx,a),pdf_annot_contents(ctx,b))
        && fabsf(r.x0-s.x0)<0.001f && fabsf(r.y0-s.y0)<0.001f
        && fabsf(r.x1-s.x1)<0.001f && fabsf(r.y1-s.y1)<0.001f;
}

static pdf_annot *copy_note(fz_context *ctx,pdf_page *dest,pdf_annot *a,pdf_graft_map *map)
{
    pdf_annot *copy=pdf_create_annot_raw(ctx,dest,pdf_annot_type(ctx,a));
    pdf_obj *to=pdf_annot_obj(ctx,copy), *from=pdf_annot_obj(ctx,a);
    for (int k=0; fields[k]; ++k) {
        pdf_obj *value=pdf_dict_gets(ctx,from,fields[k]);
        if (value) pdf_dict_puts_drop(ctx,to,fields[k],pdf_graft_mapped_object(ctx,map,value));
    }
    return copy;
}

static void translate_pairs(fz_context *ctx,pdf_obj *array,float dx,float dy)
{
    for(int k=0;k+1<pdf_array_len(ctx,array);k+=2) {
        float x=pdf_array_get_real(ctx,array,k),y=pdf_array_get_real(ctx,array,k+1);
        pdf_array_put_drop(ctx,array,k,pdf_new_real(ctx,x+dx));
        pdf_array_put_drop(ctx,array,k+1,pdf_new_real(ctx,y+dy));
    }
}

/* Translate standard PDF geometry in default user space. AP is fitted to
   Rect by PDF readers. Differing page scales or orientations require reflow. */
static void move_copy(fz_context *ctx,pdf_obj *obj,float dx,float dy)
{
    fz_rect r=pdf_dict_get_rect(ctx,obj,PDF_NAME(Rect));
    pdf_dict_put_rect(ctx,obj,PDF_NAME(Rect),fz_translate_rect(r,dx,dy));
    const char *keys[]={"InkList","QuadPoints"};
    for(int k=0;k<2;++k) {
        pdf_obj *old=pdf_dict_gets(ctx,obj,keys[k]);
        if(!old) continue;
        pdf_obj *arr=pdf_deep_copy_obj(ctx,pdf_resolve_indirect(ctx,old));
        pdf_dict_puts_drop(ctx,obj,keys[k],arr);
        if(k==1) translate_pairs(ctx,arr,dx,dy);
        else for(int i=0;i<pdf_array_len(ctx,arr);++i) {
            pdf_obj *stroke=pdf_deep_copy_obj(ctx,pdf_resolve_indirect(ctx,pdf_array_get(ctx,arr,i)));
            pdf_array_put_drop(ctx,arr,i,stroke);
            translate_pairs(ctx,stroke,dx,dy);
        }
    }
    pdf_dict_dels(ctx,obj,"FlexcilSquareCapPoints");

}

/* White margins can enter or leave the page when the body moves. Compare
   all non-white content, including diagrams, in destination coordinates. */
static fz_irect content_bounds(fz_pixmap *pix)
{
    fz_irect box={pix->w,pix->h,0,0};
    for(int y=0;y<pix->h;++y) {
        const unsigned char *p=pix->samples+y*pix->stride;
        for(int x=0;x<pix->w;++x,p+=3) {
            if(p[0]==255 && p[1]==255 && p[2]==255) continue;
            if(x<box.x0) box.x0=x;
            if(y<box.y0) box.y0=y;
            if(x>=box.x1) box.x1=x+1;
            box.y1=y+1;
        }
    }
    return box;
}

static int translated_body(fz_context *ctx,pdf_page *src,pdf_page *dest,fz_point delta)
{
    fz_matrix bm,cm;fz_rect box;
    pdf_page_transform(ctx,src,&box,&bm);pdf_page_transform(ctx,dest,&box,&cm);
    if((!delta.x && !delta.y) || bm.a!=cm.a || bm.b!=cm.b || bm.c!=cm.c || bm.d!=cm.d)
        return 0;
    fz_pixmap *a=NULL,*b=NULL;
    int equal=0;
    fz_var(a);fz_var(b);fz_var(equal);
    fz_try(ctx) {
        a=fz_new_pixmap_from_page_contents(ctx,(fz_page *)src,fz_translate(delta.x,delta.y),fz_device_rgb(ctx),0);
        b=fz_new_pixmap_from_page_contents(ctx,(fz_page *)dest,fz_identity,fz_device_rgb(ctx),0);
        fz_irect x=content_bounds(a),y=content_bounds(b);
        equal=x.x1>x.x0 && x.y1>x.y0 && x.x0+a->x==y.x0+b->x && x.y0+a->y==y.y0+b->y &&
              x.x1+a->x==y.x1+b->x && x.y1+a->y==y.y1+b->y;
        for(int i=0;equal && i<x.y1-x.y0;++i)
            equal=!memcmp(a->samples+(x.y0+i)*a->stride+3*x.x0,b->samples+(y.y0+i)*b->stride+3*y.x0,
                          (size_t)(x.x1-x.x0)*3);
    }
    fz_always(ctx) {fz_drop_pixmap(ctx,a);fz_drop_pixmap(ctx,b);}
    fz_catch(ctx) fz_rethrow(ctx);
    return equal;
}

static int copy_at(fz_context *ctx,pdf_page *src,pdf_page *dest,pdf_annot *a,pdf_graft_map *map,float dx,float dy)
{
    fz_matrix bm,cm;fz_rect box;
    pdf_page_transform(ctx,src,&box,&bm);pdf_page_transform(ctx,dest,&box,&cm);
    if(bm.a!=cm.a || bm.b!=cm.b || bm.c!=cm.c || bm.d!=cm.d)
        fz_throw(ctx,FZ_ERROR_GENERIC,"페이지 회전·배율이 달라 재배치할 수 없습니다");
    fz_point raw=fz_transform_vector(fz_make_point(dx+bm.e-cm.e,dy+bm.f-cm.f),fz_invert_matrix(cm));
    pdf_annot *copy=copy_note(ctx,dest,a,map);
    if(raw.x || raw.y) move_copy(ctx,pdf_annot_obj(ctx,copy),raw.x,raw.y);
    for(pdf_annot *other=pdf_first_annot(ctx,dest);other;other=pdf_next_annot(ctx,other)) {
        if(other!=copy && same_position(ctx,other,copy)) {
            pdf_delete_annot(ctx,dest,copy);
            return 0;
        }
    }
    return 1;
}

static int transfer_local(fz_context *ctx,pdf_page *src,int page,pdf_document *dst,pdf_annot *a,
                          pdf_graft_map *map,GPtrArray *rows,int fallback,GArray *hints,ReviewLog *log)
{
    LocalMatch m={0};pdf_page *dest=NULL;fz_var(m);fz_var(dest);
    int handled=0;fz_var(handled);
    fz_try(ctx) {
        fz_rect rect=pdf_bound_annot(ctx,a),to=rect;
        local_find(ctx,src,page,dst,rows,rect,&m);
        int cp=fallback;
        for(guint i=0;i<rows->len;i++) {
            CompareRow *r=g_ptr_array_index(rows,i);
            if(r->old_page==page && r->new_page && r->kind!=CANDIDATE) cp=r->new_page;
        }
        const char *status=m.choices->len || (cp && m.reference)?"review":"archived";
        if(m.choices->len) {
            LocalChoice v=g_array_index(m.choices,LocalChoice,0);
            cp=v.page;
            float dx=v.origin.x-rect.x0,dy=v.origin.y-rect.y0;
            to=fz_translate_rect(rect,dx,dy);
            if(m.choices->len==1 && (m.safe || !strcmp(m.reason,"local-region-changed"))) {
                VisualHint h={rect,cp,{dx,dy}};g_array_append_val(hints,h);
            }
            if(m.safe && (dx || dy) && pdf_dict_gets(ctx,pdf_annot_obj(ctx,a),"FlexcilSquareCapPoints")) {
                m.safe=FALSE;m.reason="local-vendor-geometry";
            }
            if(m.safe) {
                dest=pdf_load_page(ctx,dst,cp-1);
                if(copy_at(ctx,src,dest,a,map,dx,dy)) status="placed";
                else m.reason="possible-duplicate";
            }
        }
        int object=pdf_to_num(ctx,pdf_annot_obj(ctx,a));
        review_item(log,status,page,object,cp,"Ink",rect,m.choices->len?&to:NULL,m.reason,pdf_annot_contents(ctx,a));
        local_evidence(log,page,object,m.choices,m.reference);
        handled=m.choices->len!=0 || (cp && m.reference);
    }
    fz_always(ctx) {local_clear(&m);fz_drop_page(ctx,(fz_page *)dest);}
    fz_catch(ctx) fz_rethrow(ctx);
    return handled;
}

static void transfer(fz_context *ctx,pdf_document *source,pdf_document *target,ReviewLog *log)
{
    GPtrArray *rows=NULL;fz_var(rows);
    int count=pdf_count_pages(ctx,target);
    Fingerprint *keys=fz_calloc(ctx,count,sizeof *keys);
    GArray *hints=g_array_new(FALSE,FALSE,sizeof(VisualHint));
    pdf_page *src=NULL,*dest=NULL;
    pdf_graft_map *map=NULL;
    fz_var(src); fz_var(dest); fz_var(map);
    fz_try(ctx) {
        map=pdf_new_graft_map(ctx,target);
        for (int j=0; j<count; ++j) {
            work_progress(ctx,"새 문서 페이지 대응 준비",j,count);
            dest=pdf_load_page(ctx,target,j);
            fingerprint(ctx,dest,&keys[j]);
            fz_drop_page(ctx,(fz_page *)dest); dest=NULL;
        }
        int pages=pdf_count_pages(ctx,source);
        for (int i=0; i<pages; ++i) {
            work_progress(ctx,"필기 분석",i,pages);
            src=pdf_load_page(ctx,source,i);
            Fingerprint key;
            fingerprint(ctx,src,&key);
            int exact=0, index=-1, texts=0, text_index=-1;
            for (int j=0; j<count; ++j) {
                if (!memcmp(key.bytes,keys[j].bytes,sizeof key.bytes)) { ++exact; index=j; }
                if (key.has_text && !memcmp(key.text,keys[j].text,sizeof key.text)) {
                    ++texts; text_index=j;
                }
            }
            int candidate=exact==1?index:(texts==1?text_index:-1);
            if(candidate>=0) dest=pdf_load_page(ctx,target,candidate);
            fz_point shift={0,0};
            int translated=0;
            if(!exact && candidate>=0) {
                shift=fz_make_point(keys[candidate].anchor.x-key.anchor.x,keys[candidate].anchor.y-key.anchor.y);
                translated=translated_body(ctx,src,dest,shift);
            }
            int local_hits=0;g_array_set_size(hints,0);
            for(pdf_annot *a=pdf_first_annot(ctx,src);a;a=pdf_next_annot(ctx,a)) {
                work_check(ctx);
                const char *status="review", *reason;
                fz_rect rect=pdf_bound_annot(ctx,a);
                int moved=translated && pdf_annot_type(ctx,a)==PDF_ANNOT_INK;
                fz_rect to=moved?fz_translate_rect(rect,shift.x,shift.y):rect;
                if(exact!=1 && !moved && pdf_annot_type(ctx,a)==PDF_ANNOT_INK && supported(ctx,a)) {
                    if(!rows) {
                        int annotations[2]={0};
                        rows=compare_page_rows(ctx,source,target,annotations);
                        work_progress(ctx,"필기 분석",i,pages);
                    }
                    local_hits+=transfer_local(ctx,src,i+1,target,a,map,rows,candidate+1,hints,log);
                    continue;
                }
                if (!exact && !texts) { status="archived"; reason="no-page-match"; }
                else if(exact!=1 && !moved) reason=candidate>=0?"body-changed":"ambiguous-page";
                else if(!supported(ctx,a)) reason="unsupported-type-or-properties";
                else if(moved && !fz_contains_rect(fz_bound_page(ctx,(fz_page *)dest),to)) reason="outside-page";
                else if(!copy_at(ctx,src,dest,a,map,moved?shift.x:0,moved?shift.y:0)) reason="possible-duplicate";
                else {
                    status="placed"; reason=moved?"translated-identical-body":"unique-identical-page";
                }
                review_item(log,status,i+1,pdf_to_num(ctx,pdf_annot_obj(ctx,a)),candidate+1,
                    pdf_string_from_annot_type(ctx,pdf_annot_type(ctx,a)),rect,(exact==1 || moved)?&to:NULL,
                    reason,pdf_annot_contents(ctx,a));
            }
            if(!exact) {
                if(!rows) {
                    int annotations[2]={0};
                    rows=compare_page_rows(ctx,source,target,annotations);
                    work_progress(ctx,"필기 분석",i,pages);
                }
                CompareRow *match=NULL;
                for(guint j=0;j<rows->len;j++) {
                    CompareRow *r=g_ptr_array_index(rows,j);
                    if(r->old_page==i+1 && r->new_page && r->kind!=CANDIDATE) {match=r;break;}
                }
                if(match && (!translated || match->new_page==candidate+1)) {
                    if(dest && match->new_page!=candidate+1) {fz_drop_page(ctx,(fz_page *)dest);dest=NULL;}
                    if(!dest) dest=pdf_load_page(ctx,target,match->new_page-1);
                    gboolean text_change=match->kind==TEXT_EDIT || match->kind==LAYOUT_EDIT;
                    if(text_change || translated) {
                        const char *reason=match->kind==TEXT_EDIT?"f1-text-change":"f1-layout-change";
                        fz_rect old=fz_is_empty_rect(match->mark[0])?fz_make_rect(0,0,0,0):match->mark[0];
                        fz_rect new=fz_is_empty_rect(match->mark[1])?fz_make_rect(0,0,0,0):match->mark[1];
                        review_item(log,"info",i+1,0,match->new_page,"Body",old,&new,reason,match->reason);
                    }
                    if(!translated && match->image_matched) {
                        work_progress(ctx,"이미지 정렬·필기 후보 분석",i,pages);
                        visual_candidates_aligned(ctx,src,dest,i+1,match->new_page,match->image_transform,log);
                    } else if(!translated) {
                        fz_point delta={0,0};
                        if(candidate>=0 && match->new_page==candidate+1) delta=fz_make_point(keys[candidate].anchor.x-key.anchor.x,keys[candidate].anchor.y-key.anchor.y);
                        work_progress(ctx,"시각 후보 분석",i,pages);
                        visual_candidates(ctx,src,dest,i+1,match->new_page,delta,text_change?match:NULL,hints,log);
                    }
                } else if(candidate>=0 && !translated) {
                    fz_point delta={keys[candidate].anchor.x-key.anchor.x,keys[candidate].anchor.y-key.anchor.y};
                    work_progress(ctx,"시각 후보 분석",i,pages);
                    visual_candidates(ctx,src,dest,i+1,candidate+1,delta,NULL,hints,log);
                } else if(!translated && !local_hits)
                    review_item(log,"review",i+1,0,0,"Page",fz_bound_page(ctx,(fz_page *)src),NULL,"manual-page-selection","");
            } else if(exact>1 && !pdf_first_annot(ctx,src))
                review_item(log,"review",i+1,0,0,"Page",fz_bound_page(ctx,(fz_page *)src),NULL,"manual-page-selection","");
            fz_drop_page(ctx,(fz_page *)dest); dest=NULL;
            fz_drop_page(ctx,(fz_page *)src); src=NULL;
        }
    }
    fz_always(ctx) {
        pdf_drop_graft_map(ctx,map);
        fz_drop_page(ctx,(fz_page *)dest); fz_drop_page(ctx,(fz_page *)src);
        g_array_unref(hints);if(rows) g_ptr_array_unref(rows);
        fz_free(ctx,keys);
    }
    fz_catch(ctx) fz_rethrow(ctx);
}

/* Check each page and annotation after a full close/reopen of the written file. */
static void verify_saved(fz_context *ctx,pdf_document *target,pdf_document *saved)
{
    int n=pdf_count_pages(ctx,target);
    if (pdf_count_pages(ctx,saved)!=n) fz_throw(ctx,FZ_ERROR_GENERIC,"저장 후 페이지 수 불일치");
    pdf_page *a=NULL,*b=NULL;
    fz_var(a); fz_var(b);
    fz_try(ctx) {
        for (int i=0;i<n;++i) {
            work_progress(ctx,"저장본 검증",i,n);
            a=pdf_load_page(ctx,target,i); b=pdf_load_page(ctx,saved,i);
            Fingerprint x,y;
            fingerprint(ctx,a,&x); fingerprint(ctx,b,&y);
            if (memcmp(x.bytes,y.bytes,sizeof x.bytes)) fz_throw(ctx,FZ_ERROR_GENERIC,"저장 후 본문 불일치");
            pdf_annot *p=pdf_first_annot(ctx,a),*q=pdf_first_annot(ctx,b);
            while (p && q) {
                if (!same_position(ctx,p,q)) fz_throw(ctx,FZ_ERROR_GENERIC,"저장 후 주석 불일치");
                p=pdf_next_annot(ctx,p); q=pdf_next_annot(ctx,q);
            }
            if (p || q) fz_throw(ctx,FZ_ERROR_GENERIC,"저장 후 주석 수 불일치");
            fz_drop_page(ctx,(fz_page *)b); b=NULL;
            fz_drop_page(ctx,(fz_page *)a); a=NULL;
        }
    }
    fz_always(ctx) { fz_drop_page(ctx,(fz_page *)b); fz_drop_page(ctx,(fz_page *)a); }
    fz_catch(ctx) fz_rethrow(ctx);
}

/* Write to the inode obtained from mkstemp. The PDF writer needs tell for xref. */
static void write_bytes(fz_context *ctx,void *state,const void *data,size_t size)
{
    const unsigned char *p=data;
    while (size) {
        ssize_t n=write(*(int *)state,p,size);
        if (n<0 && errno==EINTR) continue;
        if (n<=0) fz_throw(ctx,FZ_ERROR_GENERIC,"임시 PDF 쓰기 실패");
        p+=n; size-=(size_t)n;
    }
}

static int64_t tell_bytes(fz_context *ctx,void *state)
{
    off_t offset=lseek(*(int *)state,0,SEEK_CUR);
    if (offset<0) fz_throw(ctx,FZ_ERROR_GENERIC,"임시 PDF 위치 조회 실패");
    return offset;
}

static void write_pdf(fz_context *ctx,pdf_document *doc,int fd)
{
    fz_output *stream=fz_new_output(ctx,8192,&fd,write_bytes,NULL,NULL);
    stream->tell=tell_bytes;
    fz_try(ctx) {
        pdf_write_options options=pdf_default_write_options;
        options.do_compress=1;
        pdf_write_document(ctx,doc,stream,&options);
        fz_close_output(ctx,stream);
    }
    fz_always(ctx) fz_drop_output(ctx,stream);
    fz_catch(ctx) fz_rethrow(ctx);
}

/* Keep the original page's graphics state and resources local. Other pages
   may share both the resource dictionary and the array of content streams. */
static void prepare_crop_content(fz_context *ctx,pdf_document *doc,pdf_obj *page)
{
    pdf_obj *resources=pdf_dict_get_inheritable(ctx,page,PDF_NAME(Resources));
    pdf_obj *objects=pdf_dict_get(ctx,resources,PDF_NAME(XObject));
    pdf_obj *contents=pdf_dict_get(ctx,page,PDF_NAME(Contents));
    pdf_obj *streams=pdf_new_array(ctx,doc,pdf_array_len(ctx,contents)+3);
    fz_buffer *bracket=NULL;fz_var(bracket);
    fz_try(ctx) {
        pdf_dict_put_drop(ctx,page,PDF_NAME(Resources),resources?pdf_copy_dict(ctx,resources):pdf_new_dict(ctx,doc,1));
        resources=pdf_dict_get(ctx,page,PDF_NAME(Resources));
        pdf_dict_put_drop(ctx,resources,PDF_NAME(XObject),objects?pdf_copy_dict(ctx,objects):pdf_new_dict(ctx,doc,1));
        bracket=fz_new_buffer_from_copied_data(ctx,(const unsigned char *)"q\n",2);
        pdf_array_push_drop(ctx,streams,pdf_add_stream(ctx,doc,bracket,NULL,0));
        if(pdf_is_array(ctx,contents)) {
            for(int i=0;i<pdf_array_len(ctx,contents);i++) pdf_array_push(ctx,streams,pdf_array_get(ctx,contents,i));
        } else if(contents) pdf_array_push(ctx,streams,contents);
        fz_drop_buffer(ctx,bracket);bracket=NULL;
        bracket=fz_new_buffer_from_copied_data(ctx,(const unsigned char *)"\nQ\n",3);
        pdf_array_push_drop(ctx,streams,pdf_add_stream(ctx,doc,bracket,NULL,0));
        pdf_dict_put(ctx,page,PDF_NAME(Contents),streams);
    }
    fz_always(ctx) {fz_drop_buffer(ctx,bracket);pdf_drop_obj(ctx,streams);}
    fz_catch(ctx) fz_rethrow(ctx);
}
static void embed_crop(fz_context *ctx,pdf_document *doc,pdf_page *page,pdf_annot *stamp,gboolean *prepared)
{
    pdf_obj *obj=pdf_annot_obj(ctx,stamp);
    pdf_obj *form=pdf_dict_getp(ctx,obj,"AP/N");
    fz_rect to=pdf_to_rect(ctx,pdf_dict_get(ctx,obj,PDF_NAME(Rect)));
    fz_rect box=pdf_to_rect(ctx,pdf_dict_get(ctx,form,PDF_NAME(BBox)));
    pdf_obj *matrix=pdf_dict_get(ctx,form,PDF_NAME(Matrix));
    if(matrix) box=fz_transform_rect(box,pdf_to_matrix(ctx,matrix));
    if(!pdf_is_stream(ctx,form) || fz_is_empty_rect(box)) fz_throw(ctx,FZ_ERROR_GENERIC,"필기 이미지의 표시 영역이 없습니다");
    if(!*prepared) {prepare_crop_content(ctx,doc,page->obj);*prepared=TRUE;}
    pdf_obj *objects=pdf_dict_getp(ctx,page->obj,"Resources/XObject");
    char name[64];int n=pdf_to_num(ctx,form);
    do {snprintf(name,sizeof name,"NoteBridgeCrop%d",n++);} while(pdf_dict_gets(ctx,objects,name));
    pdf_dict_puts(ctx,objects,name,form);
    float sx=(to.x1-to.x0)/(box.x1-box.x0),sy=(to.y1-to.y0)/(box.y1-box.y0);
    fz_buffer *draw=fz_new_buffer(ctx,96);
    fz_try(ctx) {
        fz_append_printf(ctx,draw,"\nq %g 0 0 %g %g %g cm /%s Do Q\n",
                         sx,sy,to.x0-sx*box.x0,to.y0-sy*box.y0,name);
        pdf_array_push_drop(ctx,pdf_dict_get(ctx,page->obj,PDF_NAME(Contents)),pdf_add_stream(ctx,doc,draw,NULL,0));
        pdf_delete_annot(ctx,page,stamp);
    }
    fz_always(ctx) fz_drop_buffer(ctx,draw);
    fz_catch(ctx) fz_rethrow(ctx);
}
static void place_clip(fz_context *ctx,pdf_document *src,pdf_document *dst,const Clip *clip,const char *reason,ReviewLog *log,const fz_rect *scaled,fz_pixmap **cached,gboolean *embed)
{
    pdf_page *b=NULL,*c=NULL;
    fz_pixmap *page=NULL,*crop=NULL;
    fz_image *image=NULL;
    pdf_annot *stamp=NULL;
    fz_var(b); fz_var(c); fz_var(page); fz_var(crop); fz_var(image); fz_var(stamp);
    fz_try(ctx) {
        b=pdf_load_page(ctx,src,clip->b_page-1);
        c=pdf_load_page(ctx,dst,clip->c_page-1);
        fz_rect rect=fz_make_rect(clip->x0,clip->y0,clip->x1,clip->y1);
        fz_rect dest=fz_make_rect(clip->x,clip->y,clip->x+rect.x1-rect.x0,clip->y+rect.y1-rect.y0);
        if(scaled) dest=*scaled;
        fz_rect bounds=fz_bound_page(ctx,(fz_page *)b);
        if(fz_is_empty_rect(rect) || !fz_contains_rect(bounds,rect) ||
           !fz_contains_rect(fz_bound_page(ctx,(fz_page *)c),dest) ||
           ceil(bounds.x1-bounds.x0)*ceil(bounds.y1-bounds.y0)>16000000)
            fz_throw(ctx,FZ_ERROR_GENERIC,"잘라낼 영역 또는 목적지 좌표가 범위를 벗어납니다");
        if(cached && *cached) page=fz_keep_pixmap(ctx,*cached);
        else {
            page=fz_new_pixmap_from_page_contents(ctx,(fz_page *)b,fz_identity,fz_device_rgb(ctx),0);
            if(cached) *cached=fz_keep_pixmap(ctx,page);
        }
        fz_irect box=fz_round_rect(rect);
        /* The PDF image encoder consumes packed rows. A sub-pixmap would
           retain the stride of the full source page. */
        crop=fz_new_pixmap(ctx,fz_device_rgb(ctx),box.x1-box.x0,box.y1-box.y0,NULL,0);
        for(int y=0;y<crop->h;++y)
            memcpy(crop->samples+y*crop->stride,
                   page->samples+(box.y0-page->y+y)*page->stride+(box.x0-page->x)*page->n,
                   (size_t)crop->w*crop->n);
        image=fz_new_image_from_pixmap(ctx,crop,NULL);
        stamp=pdf_create_annot(ctx,c,PDF_ANNOT_STAMP);
        pdf_set_annot_icon_name(ctx,stamp,"NoteBridgeCrop");
        pdf_set_annot_rect(ctx,stamp,dest);
        pdf_set_annot_stamp_image(ctx,stamp,image);
        pdf_update_annot(ctx,stamp);
        if(embed) embed_crop(ctx,dst,c,stamp,embed);
        review_item(log,"placed",clip->b_page,0,clip->c_page,"Crop",rect,&dest,reason,"");
    }
    fz_always(ctx) {
        pdf_drop_annot(ctx,stamp); fz_drop_image(ctx,image);
        fz_drop_pixmap(ctx,crop); fz_drop_pixmap(ctx,page);
        fz_drop_page(ctx,(fz_page *)c); fz_drop_page(ctx,(fz_page *)b);
    }
    fz_catch(ctx) fz_rethrow(ctx);
}

static char *file_digest(const char *path)
{
    GMappedFile *map=g_mapped_file_new(path,FALSE,NULL);
    if(!map) return NULL;
    char *hash=g_compute_checksum_for_data(G_CHECKSUM_SHA256,
        (const guchar *)g_mapped_file_get_contents(map),g_mapped_file_get_length(map));
    g_mapped_file_unref(map);
    return hash;
}

void plan_free(ReviewPlan *plan)
{
    if(!plan) return;
    for(guint i=0;i<plan->rows->len;++i) {
        ReviewRow *r=&g_array_index(plan->rows,ReviewRow,i);
        g_clear_pointer(&r->choices,g_array_unref);g_free(r->reference);
        g_free(r->status);g_free(r->kind);g_free(r->reason);g_free(r->memo);
    }
    g_array_unref(plan->rows);
    g_free(plan->last_error);g_free(plan->b);g_free(plan->c);g_free(plan->b_hash);g_free(plan->c_hash);g_free(plan);
}

static int inputs_match(ReviewPlan *p)
{
    char *b=file_digest(p->b),*c=file_digest(p->c);
    int ok=b && c && !g_strcmp0(b,p->b_hash) && !g_strcmp0(c,p->c_hash);
    g_free(b);g_free(c);
    return ok;
}

ReviewPlan *mu_analyze(const char *b,const char *c,char **error)
{
    fz_context *ctx=fz_new_context(NULL,NULL,FZ_STORE_DEFAULT);
    if(!ctx) { *error=g_strdup("MuPDF 초기화 실패");return NULL; }
    ReviewPlan *p=g_new0(ReviewPlan,1);
    p->b=g_strdup(b);p->c=g_strdup(c);p->rows=g_array_new(FALSE,FALSE,sizeof(ReviewRow));

    pdf_document *src=NULL,*dst=NULL;
    fz_var(src);fz_var(dst);
    fz_try(ctx) {
        work_progress(ctx,"문서 읽기",0,0);
        p->b_hash=file_digest(b);p->c_hash=file_digest(c);
        src=open_pdf(ctx,b);dst=open_pdf(ctx,c);
        p->b_pages=pdf_count_pages(ctx,src);p->c_pages=pdf_count_pages(ctx,dst);
        ReviewLog log={.collect=p};
        transfer(ctx,src,dst,&log);
        work_progress(ctx,"결과 준비",0,0);
        if(!inputs_match(p)) fz_throw(ctx,FZ_ERROR_GENERIC,"입력이 바뀌었습니다. 다시 분석하세요.");
    }
    fz_always(ctx) {pdf_drop_document(ctx,dst);pdf_drop_document(ctx,src);}
    fz_catch(ctx) { *error=g_strdup(fz_caught_message(ctx));plan_free(p);p=NULL; }
    fz_drop_context(ctx);
    return p;
}

gboolean plan_decide(ReviewPlan *plan,guint index,Decision decision,int page,fz_point origin)
{
    if(!plan || index>=plan->rows->len) return FALSE;
    ReviewRow *r=&g_array_index(plan->rows,ReviewRow,index);
    if(!strcmp(r->kind,"Body") || (decision==EXCLUDED && strcmp(r->kind,"Visual"))) return FALSE;
    if(decision==CONFIRMED) {
        if(page<1 || page>plan->c_pages || !isfinite(origin.x) || !isfinite(origin.y) ||
           !strcmp(r->kind,"Page") || !strcmp(r->reason,"unsupported-type-or-properties")) return FALSE;
        if(!strcmp(r->reason,"possible-duplicate") && page==r->candidate &&
           fabsf(origin.x-r->destination.x0)<0.001f && fabsf(origin.y-r->destination.y0)<0.001f)
            return FALSE;
        r->chosen_page=page;r->chosen_origin=origin;
    }
    r->decision=decision;
    return TRUE;
}

int review_target(const ReviewRow *r)
{
    int page=r->chosen_page?r->chosen_page:r->candidate;
    return page?page:-r->page;
}
gboolean review_included(const ReviewRow *r)
{
    return r->decision==RECOMMENDED || r->decision==CONFIRMED ||
        (r->decision==ORIGINAL_DECISION && !strcmp(r->status,"placed"));
}
gboolean review_needs_attention(const ReviewRow *r)
{
    return !review_included(r) && r->decision==ORIGINAL_DECISION && strcmp(r->kind,"Body");
}
gboolean review_can_toggle(const ReviewRow *r)
{
    return review_target(r)>0 && (!strcmp(r->kind,"Visual") || !strcmp(r->status,"placed"));
}
gboolean review_set_included(ReviewPlan *p,guint i,gboolean include)
{
    if(i>=p->rows->len) return FALSE;
    ReviewRow *r=&g_array_index(p->rows,ReviewRow,i);
    if(!review_can_toggle(r) || (include && review_included(r))) return FALSE;
    gboolean visual=!strcmp(r->kind,"Visual");
    Decision d=include?CONFIRMED:(visual?EXCLUDED:HELD);
    return plan_decide(p,i,d,review_target(r),r->chosen_origin);
}
void review_include_page(ReviewPlan *p,int page)
{
    for(guint i=0;i<p->rows->len;i++)
        if(review_target(&g_array_index(p->rows,ReviewRow,i))==page) review_set_included(p,i,TRUE);
}
void review_exclude_page_visuals(ReviewPlan *p,int page)
{
    for(guint i=0;i<p->rows->len;i++) {
        ReviewRow *r=&g_array_index(p->rows,ReviewRow,i);
        if(review_target(r)==page && !strcmp(r->kind,"Visual"))
            plan_decide(p,i,EXCLUDED,page,r->chosen_origin);
    }
}
fz_rect review_target_rect(const ReviewRow *r)
{
    return fz_translate_rect(r->destination,r->chosen_origin.x-r->destination.x0,
                             r->chosen_origin.y-r->destination.y0);
}
static void apply_plan(fz_context *ctx,ReviewPlan *plan,pdf_document *src,pdf_document *dst,ReviewLog *log,int only_page)
{
    pdf_page *b=NULL,*c=NULL;
    pdf_graft_map *map=NULL;
    int bp=0,cp=0;
    int crop_page=0;fz_var(crop_page);
    fz_pixmap *crop_pixels=NULL;fz_var(crop_pixels);
    gboolean *prepared=plan->embed_visuals?g_new0(gboolean,plan->c_pages+1):NULL;
    fz_var(b);fz_var(c);fz_var(map);fz_var(bp);fz_var(cp);
    fz_try(ctx) {
        map=pdf_new_graft_map(ctx,dst);
        for(guint i=0;i<plan->rows->len;++i) {
            work_check(ctx);
            ReviewRow *r=&g_array_index(plan->rows,ReviewRow,i);
            if(only_page && (review_target(r)!=only_page || !review_included(r))) continue;
            const char *status=r->status,*reason=r->reason;
            int page=r->candidate;
            fz_rect dest=r->destination;
            if(r->decision==EXCLUDED) {status="excluded";reason="user-excluded-visual";}
            else if(r->decision==HELD) { status="review"; reason="user-held"; }
            else if(review_included(r)) {
                page=r->decision==CONFIRMED?r->chosen_page:r->candidate;
                fz_point origin=r->decision==CONFIRMED?r->chosen_origin:
                    fz_make_point(r->destination.x0,r->destination.y0);
                float dx=origin.x-r->source.x0;
                float dy=origin.y-r->source.y0;
                dest=fz_translate_rect(r->source,dx,dy);
                if(!strcmp(r->kind,"Visual")) {
                    dest=fz_translate_rect(r->destination,origin.x-r->destination.x0,origin.y-r->destination.y0);
                    Clip clip={r->page,page,r->source.x0,r->source.y0,r->source.x1,r->source.y1,dest.x0,dest.y0};
                    if(crop_page!=r->page) {
                        fz_drop_pixmap(ctx,crop_pixels);crop_pixels=NULL;crop_page=r->page;
                    }
                    place_clip(ctx,src,dst,&clip,r->decision==RECOMMENDED?"recommended-visual":"user-adopted-visual",log,&dest,&crop_pixels,prepared?&prepared[page]:NULL);
                    continue;
                }
                if(bp!=r->page) {
                    fz_drop_page(ctx,(fz_page *)b);b=NULL;
                    b=pdf_load_page(ctx,src,r->page-1);bp=r->page;
                }
                if(cp!=page) {
                    fz_drop_page(ctx,(fz_page *)c);c=NULL;
                    c=pdf_load_page(ctx,dst,page-1);cp=page;
                }
                pdf_annot *a=pdf_first_annot(ctx,b);
                while(a && pdf_to_num(ctx,pdf_annot_obj(ctx,a))!=r->object) a=pdf_next_annot(ctx,a);
                if(!a || !supported(ctx,a)) fz_throw(ctx,FZ_ERROR_GENERIC,"지원하지 않는 필기 결정");
                if(r->decision==CONFIRMED && !fz_contains_rect(fz_bound_page(ctx,(fz_page *)c),dest))
                    fz_throw(ctx,FZ_ERROR_GENERIC,"확정한 위치가 대상 페이지 밖입니다");
                if(copy_at(ctx,b,c,a,map,dx,dy)) {
                    status="placed";
                    if(r->decision==CONFIRMED) reason="user-confirmed";
                } else {status="review";reason="possible-duplicate";}
            }
            review_item(log,status,r->page,r->object,page,r->kind,r->source,page?&dest:NULL,reason,r->memo);
            local_evidence(log,r->page,r->object,r->choices,r->reference);
        }
    }
    fz_always(ctx) {g_free(prepared);fz_drop_pixmap(ctx,crop_pixels);pdf_drop_graft_map(ctx,map);fz_drop_page(ctx,(fz_page *)b);fz_drop_page(ctx,(fz_page *)c);}
    fz_catch(ctx) fz_rethrow(ctx);
}

void review_preview_page(fz_context *ctx,ReviewPlan *plan,pdf_document *temporary_target,int page)
{
    pdf_document *source=open_pdf(ctx,plan->b);
    ReviewLog log={0};
    fz_try(ctx) apply_plan(ctx,plan,source,temporary_target,&log,page);
    fz_always(ctx) pdf_drop_document(ctx,source);
    fz_catch(ctx) fz_rethrow(ctx);
}

static void report_source(fz_context *ctx,FILE *stream,const char *role,const char *path)
{
    char *resolved=realpath(path,NULL);
    if(!resolved) fz_throw(ctx,FZ_ERROR_GENERIC,"입력 경로 확인 실패");
    fprintf(stream,"# %s\t",role); tsv_string(stream,resolved); fputc('\n',stream);
    free(resolved);
}

static int save_result(const char *annotated,const char *target,const char *out,const Clip *clip,ReviewPlan *plan)
{
    struct stat st;
    if (lstat(out,&st)==0) { fprintf(stderr,"기존 출력 경로: %s\n",out); return 1; }
    if (errno!=ENOENT) { perror(out); return 1; }
    char *tmp=NULL,*report=NULL,*draft=NULL;
    int fd=-1, logfd=-1, rc=1;
    FILE *stream=NULL;
    if(asprintf(&tmp,"%s.tmp.XXXXXX",out)<0 || asprintf(&report,"%s.review.tsv",out)<0 ||
       asprintf(&draft,"%s.tmp.XXXXXX",report)<0) goto cleanup;
    fd=mkstemp(tmp);
    if(fd<0) { perror(tmp); goto cleanup; }
    logfd=mkstemp(draft);
    if(logfd<0 || !(stream=fdopen(logfd,"w"))) { perror(draft); goto cleanup; }

    fz_context *ctx=fz_new_context(NULL,NULL,FZ_STORE_DEFAULT);
    pdf_document *src=NULL,*dst=NULL,*check=NULL;
    fz_var(src); fz_var(dst); fz_var(check); fz_var(rc);
    if (ctx) {
        fz_try(ctx) {
            work_progress(ctx,"저장 준비",0,0);
            src=open_pdf(ctx,annotated); dst=open_pdf(ctx,target);
            if (!pdf_has_permission(ctx,src,FZ_PERMISSION_COPY) ||
                !pdf_has_permission(ctx,dst,FZ_PERMISSION_ANNOTATE))
                fz_throw(ctx,FZ_ERROR_GENERIC,"입력 PDF의 복사 또는 주석 권한이 필요합니다");
            ReviewLog log={.stream=stream};
            char *source_hash=file_digest(annotated);
            if(!source_hash) fz_throw(ctx,FZ_ERROR_GENERIC,"필기본 해시 계산 실패");
            fprintf(stream,"# B-SHA256\t%s\n",source_hash);
            g_free(source_hash);
            report_source(ctx,stream,"B",annotated);
            report_source(ctx,stream,"C",target);
            fputs("status\tb_page\tb_object\tc_page\tkind\tb_rect\tc_rect\treason\tmemo\n",stream);
            if(plan && !inputs_match(plan)) fz_throw(ctx,FZ_ERROR_GENERIC,"입력이 변경되었습니다. 다시 분석하세요.");
            if(plan) apply_plan(ctx,plan,src,dst,&log,0);
            else if(clip) place_clip(ctx,src,dst,clip,"user-selected-body-crop",&log,NULL,NULL,NULL);
            else transfer(ctx,src,dst,&log);
            int pending=log.review || log.visual || log.archived;
            int save=plan || log.placed || !pending;
            if(save) {
                write_pdf(ctx,dst,fd);
                check=open_pdf(ctx,tmp);
                verify_saved(ctx,dst,check);
                if(fsync(fd)) fz_throw(ctx,FZ_ERROR_GENERIC,"PDF 동기화 실패");
            }
            if(ferror(stream) || fflush(stream) || fsync(logfd))
                fz_throw(ctx,FZ_ERROR_GENERIC,"검수 보고서 쓰기 실패: %s",report);
            work_commit(ctx);
            if(link(draft,report))
                fz_throw(ctx,FZ_ERROR_GENERIC,"검수 보고서 저장 실패: %s",report);
            if(save && link(tmp,out)) {
                unlink(report);
                fz_throw(ctx,FZ_ERROR_GENERIC,"결과 PDF 저장 실패: %s",out);
            }
            printf("이전 %d, 검수 %d, 보관 %d, 본문·배치 %d, 미확인 시각 후보 %d, 제외 %d. 보고서 %s\n",log.placed,log.review,log.archived,log.body,log.visual,log.excluded,report);
            if(plan) {
                plan->saved_pdf=save;plan->saved_visual=log.visual;plan->saved_placed=log.placed;plan->saved_review=log.review;plan->saved_archived=log.archived;
            }
            rc=pending?2:0;
        }
        fz_always(ctx) {
            pdf_drop_document(ctx,check); pdf_drop_document(ctx,dst); pdf_drop_document(ctx,src);
        }
        fz_catch(ctx) {
            fprintf(stderr,"%s\n",fz_caught_message(ctx));
            if(plan) plan->last_error=g_strdup(fz_caught_message(ctx));
        }
        fz_drop_context(ctx);
    }
cleanup:
    if(logfd>=0) {
        if(stream) fclose(stream); else close(logfd);
        unlink(draft);
    }
    if(fd>=0) { close(fd); unlink(tmp); }
    free(draft); free(report); free(tmp);
    return rc;
}

int mu_save(const char *b,const char *c,const char *out,const Clip *clip)
{
    return save_result(b,c,out,clip,NULL);
}

int mu_save_plan(ReviewPlan *plan,const char *out)
{
    g_clear_pointer(&plan->last_error,g_free);
    return save_result(plan->b,plan->c,out,NULL,plan);
}
