#include "probe.h"
#include <stdlib.h>
#include <string.h>

int match_page(const Page *base,const Document *target)
{
    int match=-1;
    for(int i=0;i<target->count;++i) {
        const Page *p=&target->pages[i];
        if(strcmp(base->title,p->title) || base->x!=p->x || base->y!=p->y ||
           memcmp(base->pixels,p->pixels,sizeof p->pixels)) continue;
        if(match>=0) return -1;
        match=i;
    }
    return match;
}
static int same_note(const Note *a,const Note *b)
{
    return a->kind==b->kind && !strcmp(a->memo,b->memo) &&
        !memcmp(a->rect,b->rect,sizeof a->rect) &&
        !memcmp(a->rgb,b->rgb,sizeof a->rgb) &&
        !memcmp(a->geometry,b->geometry,sizeof a->geometry);
}
int roundtrip(const Document *old,Document *target)
{
    for(int i=0;i<old->count;++i) {
        const Page *p=&old->pages[i];
        if(!p->count) continue;
        int dest=match_page(p,target);
        if(dest<0 || target->pages[dest].count+p->count>MAX_NOTES) return 0;
        Page *to=&target->pages[dest];
        for(int j=0;j<p->count;++j) for(int k=0;k<to->count;++k)
            if(same_note(&p->notes[j],&to->notes[k])) return 0;
        memcpy(to->notes+to->count,p->notes,p->count*sizeof(Note));
        to->count+=p->count;
        printf("기하·본문 동일 페이지 %d -> %d, 주석 %d개\n",i+1,dest+1,p->count);
    }
    return 1;
}
enum { SHIFT=4, THRESHOLD=24 };
static int changed(const Page *a,const Page *b,int x,int y,int dx,int dy)
{
    return abs(a->pixels[y][x]-b->pixels[y+dy][x+dx])>THRESHOLD;
}
static int align(const Page *a,const Page *b,Difference *d)
{
    int best=W*H,second=W*H;
    for(int dy=-SHIFT;dy<=SHIFT;++dy) for(int dx=-SHIFT;dx<=SHIFT;++dx) {
        int cost=0;
        for(int y=SHIFT;y<H-SHIFT;++y) for(int x=SHIFT;x<W-SHIFT;++x)
            cost+=changed(a,b,x,y,dx,dy);
        if(cost<best) {
            second=best; best=cost; d->dx=dx; d->dy=dy;
        } else if(cost<second) second=cost;
    }
    return second-best>=16 && best<(W-2*SHIFT)*(H-2*SHIFT)/20 &&
        !strcmp(a->title,b->title) && a->x+d->dx==b->x && a->y-d->dy==b->y;
}
static int components(Difference *d)
{
    unsigned char seen[H][W]={0};
    const int sx[]={0,0,-1,1}, sy[]={-1,1,0,0};
    int queue[W*H];
    for(int y=0;y<H;++y) for(int x=0;x<W;++x) {
        if(!d->mask[y][x] || seen[y][x]) continue;
        if(d->count==64) return 0;
        Region r={x,y,x,y,0};
        int head=0,tail=1;
        queue[0]=y*W+x; seen[y][x]=1;
        while(head<tail) {
            int pos=queue[head++], px=pos%W, py=pos/W;
            ++r.area;
            if(px<r.x0) r.x0=px;
            if(px>r.x1) r.x1=px;
            if(py<r.y0) r.y0=py;
            if(py>r.y1) r.y1=py;
            for(int k=0;k<4;++k) {
                int nx=px+sx[k],ny=py+sy[k];
                if(nx<0 || ny<0 || nx>=W || ny>=H || seen[ny][nx] || !d->mask[ny][nx]) continue;
                seen[ny][nx]=1; queue[tail++]=ny*W+nx;
            }
        }
        d->regions[d->count++]=r;
    }
    return 1;
}
int flat_diff(const Document *a,const Document *b,const Document *c,Difference *d)
{
    memset(d,0,sizeof *d);
    if(a->count!=1 || b->count!=1) return 0;
    const Page *base=&a->pages[0], *marked=&b->pages[0];
    d->target=match_page(base,c);
    if(d->target<0 || !align(base,marked,d)) return 0;
    for(int y=0;y<H;++y) for(int x=0;x<W;++x) {
        int bx=x+d->dx,by=y+d->dy;
        if(bx>=0 && by>=0 && bx<W && by<H)
            d->mask[y][x]=changed(base,marked,x,y,d->dx,d->dy);
    }
    return components(d);
}
