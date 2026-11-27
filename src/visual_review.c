#include "work.h"
#include "visual_review.h"
#include <leptonica/allheaders.h>
#include <math.h>
#include <stdlib.h>

/* Replay the PDF page contents with ordinary glyph painting disabled.
   Text clipping still runs; paths, images, masks and transparency keep
   their original drawing order. Never erase a rectangle around a glyph. */
static fz_pixmap *graphics_layer(fz_context *ctx,pdf_page *p)
{
    fz_irect box=fz_round_rect(fz_bound_page(ctx,(fz_page *)p));
    fz_pixmap *pix=fz_new_pixmap_with_bbox(ctx,fz_device_rgb(ctx),box,NULL,0);
    fz_device *dev=NULL;fz_var(dev);
    fz_try(ctx) {
        fz_clear_pixmap_with_value(ctx,pix,255);
        dev=fz_new_draw_device(ctx,fz_identity,pix);
        dev->fill_text=NULL;dev->stroke_text=NULL;
        fz_run_page_contents(ctx,(fz_page *)p,dev,fz_identity,NULL);
        fz_close_device(ctx,dev);
    }
    fz_always(ctx) fz_drop_device(ctx,dev);
    fz_catch(ctx) {fz_drop_pixmap(ctx,pix);fz_rethrow(ctx);}
    return pix;
}

/* A nearby existing annotation can supply a proposed destination. Its
   bounding box alone is never evidence for suppressing a residual mark. */
static gboolean nearby_shift(const GArray *hints,int page,fz_rect region,fz_point *shift)
{
    gboolean found=FALSE;
    fz_point result={0,0};
    for(guint i=0;i<hints->len;i++) {
        VisualHint h=g_array_index(hints,VisualHint,i);
        if(h.page!=page || !fz_contains_rect(h.source,region)) continue;
        if(found && (fabsf(result.x-h.shift.x)>.03f || fabsf(result.y-h.shift.y)>.03f)) return FALSE;
        result=h.shift;found=TRUE;
    }
    if(found) *shift=result;
    return found;
}

/* Candidate coordinates refer to the rendered B page at 72 dpi. Neither
   annotation appearances nor any optional base image enters this comparison. */
void visual_candidates(fz_context *ctx,pdf_page *b,pdf_page *c,int page,int candidate,
                       fz_point translation,const CompareRow *change,const GArray *hints,ReviewLog *log)
{
    fz_pixmap *old=NULL,*target=NULL,*bg=NULL,*cg=NULL;
    PIX *mask=NULL,*glyphs=NULL;
    BOXA *regions=NULL;
    fz_var(bg);fz_var(cg);fz_var(glyphs);
    fz_var(old); fz_var(target); fz_var(mask); fz_var(regions);
    fz_try(ctx) {
        work_check(ctx);
        old=fz_new_pixmap_from_page_contents(ctx,(fz_page *)b,fz_identity,fz_device_rgb(ctx),0);
        target=fz_new_pixmap_from_page_contents(ctx,(fz_page *)c,fz_identity,fz_device_rgb(ctx),0);
        int dx=(int)roundf(translation.x), dy=(int)roundf(translation.y);
        mask=pixCreate(old->w,old->h,1);
        if (!mask) fz_throw(ctx,FZ_ERROR_GENERIC,"차이 마스크 할당 실패");
        if(change) {
            glyphs=pixCreate(old->w,old->h,1);
            if(!glyphs) fz_throw(ctx,FZ_ERROR_GENERIC,"본문 글자 영역 할당 실패");
            bg=graphics_layer(ctx,b);cg=graphics_layer(ctx,c);
            for(int side=0;side<2;side++) {
                GArray *boxes=change->changed_glyphs[side];
                for(guint i=0;boxes && i<boxes->len;i++) {
                    fz_irect q=fz_round_rect(g_array_index(boxes,fz_rect,i));
                    pixRasterop(glyphs,q.x0-old->x-(side?dx:0),q.y0-old->y-(side?dy:0),
                                q.x1-q.x0,q.y1-q.y0,PIX_SET,NULL,0,0);
                }
            }
        }
        for (int y=0;y<old->h;++y) {
            if(y%32==0) work_check(ctx);
            int cy=old->y+y+dy-target->y;
            if (cy<0 || cy>=target->h) continue;
            l_uint32 *row=pixGetData(mask)+(size_t)y*pixGetWpl(mask);
            l_uint32 *glyph=glyphs?pixGetData(glyphs)+(size_t)y*pixGetWpl(glyphs):NULL;
            for (int x=0;x<old->w;++x) {
                int cx=old->x+x+dx-target->x;
                if (cx<0 || cx>=target->w) continue;
                unsigned char *p=old->samples+y*old->stride+x*3;
                unsigned char *q=target->samples+cy*target->stride+cx*3;
                if(glyph && GET_DATA_BIT(glyph,x)) {
                    p=bg->samples+y*bg->stride+x*3;q=cg->samples+cy*cg->stride+cx*3;
                }
                if (abs(p[0]-q[0])>24 || abs(p[1]-q[1])>24 || abs(p[2]-q[2])>24)
                    SET_DATA_BIT(row,x);
            }
        }
        regions=pixConnCompBB(mask,8);
        if (!regions) fz_throw(ctx,FZ_ERROR_GENERIC,"차이 영역 계산 실패");
        int n=boxaGetCount(regions);
        if ((!n && !change) || n>256 || dx || dy || old->w!=target->w || old->h!=target->h)
            review_item(log,"review",page,0,candidate,"Page",fz_bound_page(ctx,(fz_page *)b),
                        NULL,"manual-page-alignment","");
        if (n<=256) for (int i=0;i<n;++i) {
            int x,y,w,h;
            boxaGetBoxGeometry(regions,i,&x,&y,&w,&h);
            x+=old->x; y+=old->y;
            fz_rect region=fz_make_rect(x,y,x+w,y+h);
            fz_point offset=fz_make_point(dx,dy);
            gboolean nearby=nearby_shift(hints,candidate,region,&offset);
            fz_rect destination=fz_translate_rect(region,offset.x,offset.y);
            review_item(log,"review",page,0,candidate,"Visual",region,&destination,
                        change?"unexplained-after-text-comparison":"body-or-note-difference",
                        nearby?"주변 Ink의 유일한 구절 대응 위치를 제안":"페이지 정렬 좌표를 제안");

        }
    }
    fz_always(ctx) {
        boxaDestroy(&regions); pixDestroy(&mask);pixDestroy(&glyphs);
        fz_drop_pixmap(ctx,bg);fz_drop_pixmap(ctx,cg);
        fz_drop_pixmap(ctx,target); fz_drop_pixmap(ctx,old);
    }
    fz_catch(ctx) fz_rethrow(ctx);
}
