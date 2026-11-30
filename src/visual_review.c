#include "work.h"
#include "visual_review.h"
#include <leptonica/allheaders.h>
#include <math.h>
#include <stdlib.h>

/* The stamp includes its background. Only preselect strokes on a quiet
   destination. Leave possible overlaps with new text for the reader. */
static const char *pen_evidence(fz_pixmap *old,fz_pixmap *target,int x,int y,int w,int h,gboolean *recommend,int *color_count,int *changed_count)
{
    *recommend=FALSE;
    if(w*h>old->w*old->h*.035 || MAX(w,h)<8) return "확인 필요 · 크기가 매우 작거나 넓은 차이";
    int changed=0,colored=0;
    for(int j=MAX(0,y-3);j<MIN(old->h,y+h+3);j++) {
        for(int i=MAX(0,x-3);i<MIN(old->w,x+w+3);i++) {
            int u=old->x+i-target->x,v=old->y+j-target->y;
            if(u<0 || u>=target->w || v<0 || v>=target->h) return "확인 필요 · 페이지 가장자리";
            const unsigned char *q=target->samples+v*target->stride+u*3;
            if(MIN(q[0],MIN(q[1],q[2]))<210) return "확인 필요 · 새 본문 또는 그림이 가까움";
            if(i<x || i>=x+w || j<y || j>=y+h) continue;
            const unsigned char *p=old->samples+j*old->stride+i*3;
            int contrast=MAX(abs(p[0]-q[0]),MAX(abs(p[1]-q[1]),abs(p[2]-q[2])));
            if(contrast<48) continue;
            int chroma=MAX(p[0],MAX(p[1],p[2]))-MIN(p[0],MIN(p[1],p[2]));
            changed++;
            if(chroma>=50) colored++;
        }
    }
    gboolean stroke=MIN(w,h)<=9 || (MAX(w,h)>=5*MIN(w,h) && MIN(w,h)<=16) || changed<.48*w*h;
    *color_count=colored;*changed_count=changed;
    /* A connected, long horizontal residual on empty paper also provides
       useful evidence for black and desaturated underlines. */
    gboolean underline=w>=24 && w>=8*h && h<=10;
    *recommend=underline || (stroke && changed>=8 && colored>=.85*changed);
    if(underline) return "추천 · 밝은 여백에 새로 나타난 긴 밑줄";
    return *recommend?"추천 · 밝은 여백에 남은 색펜 형태":"확인 필요 · 색 또는 획 모양의 근거 부족";
}

/* Unlike the glyph-based path, both sides are compared as complete images.
   Removing only the destination glyphs would turn printed source text into
   false handwriting. Small neighborhoods tolerate export antialiasing. */
void visual_candidates_aligned(fz_context *ctx,pdf_page *b,pdf_page *c,int page,int candidate,
                               fz_matrix transform,ReviewLog *log)
{
    fz_pixmap *old=NULL,*target=NULL;
    PIX *mask=NULL,*grouped=NULL;BOXA *regions=NULL;
    fz_var(old);fz_var(target);fz_var(mask);fz_var(grouped);fz_var(regions);
    fz_try(ctx) {
        work_check(ctx);
        fz_rect bounds=fz_bound_page(ctx,(fz_page *)b),to=fz_bound_page(ctx,(fz_page *)c);
        float edge=fmaxf(bounds.x1-bounds.x0,bounds.y1-bounds.y0);
        float zoom=fminf(1,1600/edge);
        old=fz_new_pixmap_from_page_contents(ctx,(fz_page *)b,fz_scale(zoom,zoom),fz_device_rgb(ctx),0);
        /* Render the target in source coordinates, at exactly the same scale. */
        fz_matrix inverse=fz_invert_matrix(transform);
        target=fz_new_pixmap_from_page_contents(ctx,(fz_page *)c,
                    fz_concat(inverse,fz_scale(zoom,zoom)),fz_device_rgb(ctx),0);
        mask=pixCreate(old->w,old->h,1);
        if(!mask) fz_throw(ctx,FZ_ERROR_GENERIC,"이미지 차이 마스크 할당 실패");
        for(int y=0;y<old->h;y++) {
            if(y%32==0) work_check(ctx);
            l_uint32 *row=pixGetData(mask)+(size_t)y*pixGetWpl(mask);
            for(int x=0;x<old->w;x++) {
                const unsigned char *p=old->samples+y*old->stride+x*3;
                /* Near-white source pixels cannot be added pen strokes. */
                if(p[0]>235 && p[1]>235 && p[2]>235) continue;
                int tx=old->x+x-target->x,ty=old->y+y-target->y,best=256;
                int low=766,high=-1;unsigned char dark[3]={0},light[3]={0};
                if(tx<0 || ty<0 || tx>=target->w || ty>=target->h) continue;
                for(int dy=-2;dy<=2;dy++) for(int dx=-2;dx<=2;dx++) {
                    int qx=tx+dx,qy=ty+dy;
                    if(qx<0 || qy<0 || qx>=target->w || qy>=target->h) continue;
                    const unsigned char *q=target->samples+qy*target->stride+qx*3;
                    int d=MAX(abs(p[0]-q[0]),MAX(abs(p[1]-q[1]),abs(p[2]-q[2])));
                    best=MIN(best,d);
                    int brightness=q[0]+q[1]+q[2];
                    if(brightness<low) {low=brightness;memcpy(dark,q,3);}
                    if(brightness>high) {high=brightness;memcpy(light,q,3);}
                }
                /* A printed edge can contain a new antialiasing shade between
                   the same two colors. Accept that RGB segment, not arbitrary
                   independent channel ranges (which would erase colored ink
                   crossing black letters). */
                float dot=0,norm=0;
                for(int k=0;k<3;k++) {int v=light[k]-dark[k];dot+=(p[k]-dark[k])*v;norm+=v*v;}
                if(norm>0) {
                    float t=fmaxf(0,fminf(1,dot/norm)),distance=0;
                    for(int k=0;k<3;k++) distance=fmaxf(distance,fabsf(p[k]-(dark[k]+t*(light[k]-dark[k]))));
                    best=MIN(best,(int)ceilf(distance));
                }
                if(best>55) SET_DATA_BIT(row,x);
            }
        }
        grouped=pixCloseBrick(NULL,mask,5,3);
        if(!grouped) fz_throw(ctx,FZ_ERROR_GENERIC,"이미지 후보 묶기 실패");
        regions=pixConnCompBB(grouped,8);
        if(!regions) fz_throw(ctx,FZ_ERROR_GENERIC,"이미지 후보 계산 실패");
        int n=boxaGetCount(regions);
        if(n>256) {
            /* Preserve the known target instead of reverting to same-page preview. */
            fz_rect area=fz_intersect_rect(fz_transform_rect(bounds,transform),to);
            review_item(log,"review",page,0,candidate,"Page",bounds,&area,
                        "image-residuals-too-many","이미지 대응 완료; 잔여 차이가 많아 영역 검수 필요");
        } else for(int i=0;i<n;i++) {
            int x,y,w,h;boxaGetBoxGeometry(regions,i,&x,&y,&w,&h);
            /* Suppress isolated resampling specks, retaining thin pen strokes. */
            if(w*h<4) continue;
            fz_rect rect=fz_make_rect((old->x+x-1)/zoom,(old->y+y-1)/zoom,
                                      (old->x+x+w+1)/zoom,(old->y+y+h+1)/zoom);
            rect=fz_intersect_rect(rect,bounds);
            fz_rect dest=fz_transform_rect(rect,transform);
            if(!fz_contains_rect(to,dest)) continue;
            gboolean recommend=FALSE;
            int colored=0,changed=0;
            const char *evidence=pen_evidence(old,target,x,y,w,h,&recommend,&colored,&changed);
            char memo[256];
            g_snprintf(memo,sizeof memo,"%s (%d×%d, 색차 %d/%d)",evidence,w,h,colored,changed);
            review_item(log,"review",page,0,candidate,"Visual",rect,&dest,"image-aligned-residual",memo);
            if(log->collect && recommend) {
                GArray *rows=log->collect->rows;
                g_array_index(rows,ReviewRow,rows->len-1).decision=RECOMMENDED;
            }
        }
    }
    fz_always(ctx) {
        boxaDestroy(&regions);pixDestroy(&grouped);pixDestroy(&mask);
        fz_drop_pixmap(ctx,target);fz_drop_pixmap(ctx,old);
    }
    fz_catch(ctx) fz_rethrow(ctx);
}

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
