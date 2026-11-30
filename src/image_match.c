#include "image_match.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

void nb_image_drop(NBImage *image)
{
    free(image->gray);memset(image,0,sizeof *image);
}
int nb_image_init(NBImage *out,const unsigned char *pixels,int width,int height,
                  int stride,int channels,double page_width,double page_height)
{
    memset(out,0,sizeof *out);
    if(!pixels || width<2 || height<2 || channels<1 || channels==2 ||
       stride<width*channels || !(page_width>0) || !(page_height>0) ||
       !isfinite(page_width) || !isfinite(page_height)) return 0;
    double scale=fmin(1.,512./fmax(width,height));
    out->width=(int)fmax(2,ceil(width*scale));
    out->height=(int)fmax(2,ceil(height*scale));
    out->gray=malloc((size_t)out->width*out->height);
    if(!out->gray) return 0;
    out->page_width=page_width;out->page_height=page_height;
    /* Area averaging keeps fine printed text stable across PDF renderers. */
    for(int y=0;y<out->height;y++) for(int x=0;x<out->width;x++) {
        int x0=x*width/out->width,x1=(x+1)*width/out->width;
        int y0=y*height/out->height,y1=(y+1)*height/out->height;
        unsigned long sum=0;int count=0;
        for(int j=y0;j<y1;j++) for(int i=x0;i<x1;i++) {
            const unsigned char *p=pixels+(size_t)j*stride+i*channels;
            sum+=channels==1?p[0]:(77*p[0]+150*p[1]+29*p[2]+128)/256;
            ++count;
        }
        out->gray[(size_t)y*out->width+x]=(unsigned char)(sum/count);
    }
    return 1;
}
static double sample(const NBImage *im,double u,double v)
{
    double x=u*im->width-.5,y=v*im->height-.5;
    x=fmax(0,fmin(im->width-1,x));y=fmax(0,fmin(im->height-1,y));
    int ix=(int)x,iy=(int)y,jx=ix+1<im->width?ix+1:ix,jy=iy+1<im->height?iy+1:iy;
    double fx=x-ix,fy=y-iy;
    return (1-fy)*((1-fx)*im->gray[iy*im->width+ix]+fx*im->gray[iy*im->width+jx])+
        fy*((1-fx)*im->gray[jy*im->width+ix]+fx*im->gray[jy*im->width+jx]);
}
typedef struct {double x,y,w,h;} Frame;
static double evidence(const NBImage *a,const NBImage *b,Frame p,Frame q)
{
    double aa=0,bb=0,ab=0,sa=0,sb=0;int n=0;
    for(int y=0;y<96;y++) for(int x=0;x<128;x++) {
        double u=(x+.5)/128,v=(y+.5)/96;
        double ax=p.x+u*p.w,ay=p.y+v*p.h,bx=q.x+u*q.w,by=q.y+v*q.h;
        if(ax<0 || ax>1 || ay<0 || ay>1 || bx<0 || bx>1 || by<0 || by>1) continue;
        /* Four sub-samples approximate the same low-pass filter on both sides. */
        double av=0,bv=0;
        for(int j=-1;j<=1;j+=2) for(int i=-1;i<=1;i+=2) {
            av+=sample(a,ax+i*p.w/512,ay+j*p.h/384)/4;
            bv+=sample(b,bx+i*q.w/512,by+j*q.h/384)/4;
        }
        sa+=av;sb+=bv;aa+=av*av;bb+=bv*bv;ab+=av*bv;++n;
    }
    if(n<128*96*.94) return 0;
    double va=aa-sa*sa/n,vb=bb-sb*sb/n;
    /* Blank pages provide no visual identity, even when both are white. */
    if(va/n<25 || vb/n<25) return 0;
    double correlation=(ab-sa*sb/n)/sqrt(va*vb);
    double residual=1-(aa+bb-2*ab)/(va+vb);
    return fmax(0,fmin(correlation,residual));
}
static Frame crop(double aspect,double desired)
{
    Frame f={0,0,1,1};
    if(aspect>desired) {f.w=desired/aspect;f.x=(1-f.w)/2;}
    else {f.h=aspect/desired;f.y=(1-f.h)/2;}
    return f;
}
NBImageMatch nb_image_match(const NBImage *a,const NBImage *b)
{
    NBImageMatch result={0};
    if(!a->gray || !b->gray) return result;
    double ar=a->page_width/a->page_height,br=b->page_width/b->page_height;
    Frame full={0,0,1,1},pa[]={full,crop(ar,br),full},pb[]={full,full,crop(br,ar)};
    Frame best_a=full,best_b=full;
    for(int i=0;i<3;i++) {
        if(pa[i].w*pa[i].h<.75 || pb[i].w*pb[i].h<.75) continue;
        double score=evidence(a,b,pa[i],pb[i]);
        if(score>result.score) {result.score=score;best_a=pa[i];best_b=pb[i];}
    }
    /* Only promising pairs need the bounded translation refinement. */
    if(result.score>.65) for(int step=0;step<2;step++) {
        Frame center=best_b;double delta=step?.0015:.004;
        for(int y=-1;y<=1;y++) for(int x=-1;x<=1;x++) {
            Frame trial=center;trial.x+=x*delta;trial.y+=y*delta;
            double score=evidence(a,b,best_a,trial);
            if(score>result.score) {result.score=score;best_b=trial;}
        }
    }
    result.sx=best_b.w/best_a.w*b->page_width/a->page_width;
    result.sy=best_b.h/best_a.h*b->page_height/a->page_height;
    result.tx=(best_b.x-best_a.x*best_b.w/best_a.w)*b->page_width;
    result.ty=(best_b.y-best_a.y*best_b.h/best_a.h)*b->page_height;
    result.valid=result.score>=.60;
    return result;
}
