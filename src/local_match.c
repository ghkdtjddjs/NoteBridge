#include "local_match.h"
#include "pdf_text.h"
#include <math.h>

/* Non-space codepoints remain literal, including every digit and operator.
   Keep line membership and full glyph geometry beside the search key. */
typedef struct {int code,line;gboolean gap;fz_quad quad;} Glyph;
static GArray *glyphs(fz_context *ctx,pdf_page *page)
{
    fz_stext_page *text=body_text(ctx,page);
    GArray *a=g_array_new(FALSE,FALSE,sizeof(Glyph));
    int line=0;
    for(fz_stext_block *b=text->first_block;b;b=b->next) {
        if(b->type!=FZ_STEXT_BLOCK_TEXT) continue;
        for(fz_stext_line *l=b->u.t.first_line;l;l=l->next,++line) {
            gboolean gap=TRUE;
            for(fz_stext_char *c=l->first_char;c;c=c->next) {
                if(g_unichar_isspace(c->c)) {gap=TRUE;continue;}
                Glyph g={c->c,line,gap,c->quad};g_array_append_val(a,g);gap=FALSE;
            }
        }
    }
    fz_drop_stext_page(ctx,text);return a;
}
#define AT(a,i) g_array_index(a,Glyph,i)
static gboolean phrase(GArray *a,int start,GArray *b,int j,int n)
{
    for(int k=0;k<n;k++) if(AT(a,start+k).code!=AT(b,j+k).code) return FALSE;
    return TRUE;
}
/* Bound the anchor with up to six same-line characters on each side.
   A missing boundary must also remain a boundary (e.g. 12 -> 120). */
static gboolean flank(GArray *a,int i,GArray *b,int j,int step)
{
    for(int k=0;k<6;k++,i+=step,j+=step) {
        int x=i+step,y=j+step;
        gboolean ax=x>=0 && x<(int)a->len && AT(a,x).line==AT(a,i).line;
        gboolean by=y>=0 && y<(int)b->len && AT(b,y).line==AT(b,j).line;
        if(!ax || !by) return ax==by;
        if(AT(a,x).code!=AT(b,y).code) return FALSE;
    }
    return TRUE;
}
static int context_length(GArray *a,int i,GArray *b,int j,int step)
{
    int k=0;
    for(;k<8;k++) {
        i+=step;j+=step;
        if(i<0 || j<0 || i>=(int)a->len || j>=(int)b->len || AT(a,i).code!=AT(b,j).code) break;
    }
    return k;
}
static gboolean aligned(fz_point a,fz_point b,fz_point d)
{
    return fabsf(b.x-a.x-d.x)<.03f && fabsf(b.y-a.y-d.y)<.03f;
}
static fz_pixmap *crop(fz_context *ctx,pdf_page *page,fz_matrix matrix,fz_irect box)
{
    fz_pixmap *pix=fz_new_pixmap_with_bbox(ctx,fz_device_rgb(ctx),box,NULL,0);
    fz_device *dev=NULL;fz_var(dev);
    fz_try(ctx) {
        fz_clear_pixmap_with_value(ctx,pix,255);dev=fz_new_draw_device(ctx,fz_identity,pix);
        fz_run_page_contents(ctx,(fz_page *)page,dev,matrix,NULL);fz_close_device(ctx,dev);
    }
    fz_always(ctx) fz_drop_device(ctx,dev);
    fz_catch(ctx) {fz_drop_pixmap(ctx,pix);fz_rethrow(ctx);}
    return pix;
}
static gboolean same_region(fz_context *ctx,pdf_page *a,pdf_page *b,fz_rect region,fz_point d)
{
    fz_rect box;fz_matrix am,bm;
    pdf_page_transform(ctx,a,&box,&am);pdf_page_transform(ctx,b,&box,&bm);
    if(am.a!=bm.a || am.b!=bm.b || am.c!=bm.c || am.d!=bm.d) return FALSE;
    region=fz_expand_rect(region,2);
    if(!fz_contains_rect(fz_bound_page(ctx,(fz_page *)a),region)) return FALSE;
    fz_rect target=fz_translate_rect(region,d.x,d.y);
    if(!fz_contains_rect(fz_bound_page(ctx,(fz_page *)b),target)) return FALSE;
    fz_matrix scale=fz_scale(2,2);
    fz_irect pixels=fz_round_rect(fz_transform_rect(target,scale));
    if((double)(pixels.x1-pixels.x0)*(pixels.y1-pixels.y0)>4000000) return FALSE;
    fz_pixmap *x=NULL,*y=NULL;fz_var(x);fz_var(y);
    gboolean equal=TRUE,visible=FALSE;fz_var(equal);fz_var(visible);
    fz_try(ctx) {
        x=crop(ctx,a,fz_concat(fz_translate(d.x,d.y),scale),pixels);y=crop(ctx,b,scale,pixels);
        for(int i=0;i<x->h && equal;i++) {
            unsigned char *p=x->samples+i*x->stride;
            equal=!memcmp(p,y->samples+i*y->stride,3*x->w);
            for(int k=0;!visible && k<3*x->w;k++) visible=p[k]<245;
        }
    }
    fz_always(ctx) {fz_drop_pixmap(ctx,x);fz_drop_pixmap(ctx,y);}
    fz_catch(ctx) fz_rethrow(ctx);
    return equal && visible;
}
static void search_page(fz_context *ctx,pdf_page *src,pdf_page *dest,CompareRow *row,
                        GArray *a,int first,int n,gboolean unique,gboolean nearby,fz_rect ink,LocalMatch *m)
{
    GArray *b=glyphs(ctx,dest);
    fz_try(ctx) {
        for(int j=0;j+n<=(int)b->len;j++) {
            if(!phrase(a,first,b,j,n)) continue;
            fz_point x=AT(a,first).quad.ul,y=AT(b,j).quad.ul,d={y.x-x.x,y.y-x.y};
            LocalChoice choice={.page=row->new_page,.f1_kind=row->kind,.passage=fz_empty_rect,.origin={ink.x0+d.x,ink.y0+d.y}};
            gboolean left=flank(a,first,b,j,-1);
            gboolean right=flank(a,first+n-1,b,j+n-1,1);
            int before=context_length(a,first,b,j,-1);
            int after=context_length(a,first+n-1,b,j+n-1,1);
            choice.context=before+after;
            gboolean neighbors=before>=MIN(3,first) && after>=MIN(3,(int)a->len-first-n);
            gboolean rigid=TRUE;
            fz_rect region=ink;
            for(int k=0;k<n;k++) {
                Glyph u=AT(a,first+k),v=AT(b,j+k);
                choice.passage=fz_union_rect(choice.passage,fz_rect_from_quad(v.quad));
                region=fz_union_rect(region,fz_rect_from_quad(u.quad));
                if(!aligned(u.quad.ul,v.quad.ul,d) || !aligned(u.quad.ur,v.quad.ur,d) ||
                   !aligned(u.quad.ll,v.quad.ll,d) || !aligned(u.quad.lr,v.quad.lr,d) ||
                   u.line-AT(a,first).line!=v.line-AT(b,j).line) rigid=FALSE;
            }
            g_array_append_val(m->choices,choice);
            if(row->kind==CANDIDATE) m->reason="local-page-uncertain";
            else if(nearby) m->reason="local-nearby-only";
            else if(!rigid) m->reason="local-reflow";
            else if(!unique || !left || !right || !neighbors || n<3 || choice.context<3) m->reason="local-context-uncertain";
            else if(!same_region(ctx,src,dest,region,d)) m->reason="local-region-changed";
            else {m->safe=TRUE;m->reason="local-translation";}
        }
    }
    fz_always(ctx) g_array_unref(b);
    fz_catch(ctx) fz_rethrow(ctx);
}
void local_find(fz_context *ctx,pdf_page *src,int page,pdf_document *dst,GPtrArray *rows,fz_rect ink,LocalMatch *m)
{
    GArray *a=glyphs(ctx,src);int first=-1,last=-1;
    m->choices=g_array_new(FALSE,FALSE,sizeof(LocalChoice));
    gboolean nearby=FALSE;
    for(int pass=0;pass<2 && first<0;pass++) {
        fz_rect search=pass?fz_expand_rect(ink,5):ink;
        for(guint i=0;i<a->len;i++) {
            if(fz_is_empty_rect(fz_intersect_rect(search,fz_rect_from_quad(AT(a,i).quad)))) continue;
            if(first<0) first=i;
            last=i;
        }
        nearby=pass!=0;
    }
    if(first<0) {m->reason="local-no-reference";g_array_unref(a);return;}
    GString *ref=g_string_new(NULL);
    for(int k=first;k<=last;k++) {
        if(k>first && AT(a,k).gap) g_string_append_c(ref,' ');
        g_string_append_unichar(ref,AT(a,k).code);
    }
    m->reference=g_string_free(ref,FALSE);
    int n=last-first+1,hits=0;
    for(int j=0;j+n<=(int)a->len;j++) if(phrase(a,first,a,j,n)) hits++;
    m->reason="local-target-missing";
    pdf_page *dest=NULL;fz_var(dest);
    fz_try(ctx) {
        for(guint i=0;i<rows->len;i++) {
            CompareRow *r=g_ptr_array_index(rows,i);
            if(r->old_page!=page || !r->new_page) continue;
            dest=pdf_load_page(ctx,dst,r->new_page-1);
            search_page(ctx,src,dest,r,a,first,n,hits==1,nearby,ink,m);
            fz_drop_page(ctx,(fz_page *)dest);dest=NULL;
        }
    }
    fz_always(ctx) {fz_drop_page(ctx,(fz_page *)dest);g_array_unref(a);}
    fz_catch(ctx) fz_rethrow(ctx);
    if(m->choices->len>1) {m->safe=FALSE;m->reason="local-multiple";}
}
void local_clear(LocalMatch *m)
{
    g_clear_pointer(&m->choices,g_array_unref);g_clear_pointer(&m->reference,g_free);
}
void local_evidence(ReviewLog *log,int page,int object,GArray *choices,const char *reference)
{
    if(!choices) return;
    if(log->collect) {
        ReviewRow *r=&g_array_index(log->collect->rows,ReviewRow,log->collect->rows->len-1);
        r->choices=g_array_ref(choices);r->reference=g_strdup(reference);
    }
    if(log->stream && reference) {
        fprintf(log->stream,"# local-reference\t%d\t%d\t",page,object);tsv_string(log->stream,reference);fputc('\n',log->stream);
        for(guint i=0;i<choices->len;i++) {
            LocalChoice v=g_array_index(choices,LocalChoice,i);
            fprintf(log->stream,"# local-candidate\t%d\t%d\t%d\t%.3f\t%.3f\t%d\t%s\t%.2f %.2f %.2f %.2f\n",
                    page,object,v.page,v.origin.x,v.origin.y,v.context,compare_kind(v.f1_kind),
                    v.passage.x0,v.passage.y0,v.passage.x1,v.passage.y1);
        }
    }
}
