#define _POSIX_C_SOURCE 200809L
#include "probe.h"
#include <stdlib.h>
#include <unistd.h>
#include <string.h>

static Note highlight={HIGHLIGHT,{8,77,60,87},{1,1,0},{8,87,60,87,8,77,60,77},"Marked phrase"};
static Note text_note={TEXT,{88,58,104,74},{1,0,0},{0},"Review this"};
static Note ink={INK,{58,28,91,52},{0,0,1},{60,30,72,50,89,34},"Pen stroke"};
static Note resident={TEXT,{102,70,118,86},{0,1,0},{0},"Already in C"};

static void base_page(Page *p,const char *title)
{
    strcpy(p->title,title);
    p->x=8; p->y=79;
    memset(p->pixels,255,sizeof p->pixels);
    for(int y=28;y<70;++y) for(int x=12;x<108;++x)
        if((y%13<3 && x<100-y/4) || (x%21<2 && y<50)) p->pixels[y][x]=95;
}
static int generate(void)
{
    Document a={.count=1}, b,c={.count=2};
    base_page(&a.pages[0],"Lecture one");
    if(!save_pdf("A.pdf",&a)) return 0;
    b=a;
    Page *p=&b.pages[0];
    p->count=3;
    p->notes[0]=highlight; p->notes[1]=text_note; p->notes[2]=ink;
    if(!save_pdf("B-standard.pdf",&b)) return 0;
    base_page(&c.pages[0],"Inserted page");
    c.pages[1]=a.pages[0]; c.pages[1].count=1; c.pages[1].notes[0]=resident;
    if(!save_pdf("C.pdf",&c)) return 0;
    Document mixed=b;
    mixed.count=2;
    memmove(mixed.pages[0].notes+1,mixed.pages[0].notes,3*sizeof(Note));
    mixed.pages[0].notes[0]=resident;
    mixed.pages[0].count=4;
    base_page(&mixed.pages[1],"Missing lecture");
    mixed.pages[1].notes[0]=ink;
    mixed.pages[1].count=1;
    if(!save_pdf("B-mixed.pdf",&mixed)) return 0;
    Document clean=c;
    clean.pages[1].count=0;
    if(!save_pdf("C-clean.pdf",&clean)) return 0;
    base_page(&clean.pages[1],"Other lecture");
    if(!save_pdf("C-unrelated.pdf",&clean)) return 0;
    /* Re-export moved the base image right 3, down 2. The note is
       a dark sloping stroke. The small grey block is export noise. */
    b=a; p=&b.pages[0]; p->x+=3; p->y-=2;
    memset(p->pixels,255,sizeof p->pixels);
    for(int y=0;y<H-2;++y) for(int x=0;x<W-3;++x)
        p->pixels[y+2][x+3]=a.pages[0].pixels[y][x];
    for(int x=61;x<=78;++x) for(int t=0;t<3;++t)
        p->pixels[2+66+(x-61)/3+t][3+x]=24;
    for(int y=40;y<42;++y) for(int x=100;x<103;++x) p->pixels[y+2][x+3]=190;
    /* A separate sticky note should not enter the flattened difference. */
    p->notes[0]=text_note; p->count=1;
    return save_pdf("B-flat.pdf",&b);
}
static int verify(void)
{
    Document out,a,b,c;
    if(!load_pdf("result.pdf",&out) || out.count!=2 || out.pages[0].count ||
       out.pages[1].count!=4 || strcmp(out.pages[0].title,"Inserted page") ||
       strcmp(out.pages[1].title,"Lecture one")) return 0;
    const Note *expected[]={&resident,&highlight,&text_note,&ink};
    for(int i=0;i<4;++i) {
        const Note *n=&out.pages[1].notes[i], *e=expected[i];
        if(n->kind!=e->kind || strcmp(n->memo,e->memo) ||
           memcmp(n->rect,e->rect,sizeof n->rect) || memcmp(n->rgb,e->rgb,sizeof n->rgb) ||
           memcmp(n->geometry,e->geometry,sizeof n->geometry)) return 0;
    }
    if(!load_pdf("A.pdf",&a) || !load_pdf("B-flat.pdf",&b) || !load_pdf("C.pdf",&c)) return 0;
    if(memcmp(out.pages[1].pixels,c.pages[1].pixels,sizeof c.pages[1].pixels)) return 0;
    Difference d;
    if(!flat_diff(&a,&b,&c,&d) || d.dx!=3 || d.dy!=2 || d.target!=1 || d.count!=2) return 0;
    for(int y=0;y<H;++y) for(int x=0;x<W;++x) {
        int stroke=x>=61 && x<=78 && y>=66+(x-61)/3 && y<=68+(x-61)/3;
        int noise=x>=100 && x<=102 && y>=40 && y<=41;
        if(d.mask[y][x]!=(stroke || noise)) return 0;
    }
    c.pages[0]=c.pages[1];
    if(flat_diff(&a,&b,&c,&d)) return 0;
    c.pages[0].title[0]='X';
    memset(b.pages[0].pixels,255,sizeof b.pages[0].pixels);
    if(flat_diff(&a,&b,&c,&d)) return 0;
    puts("PASS: 주석 속성·기존 주석·삽입 페이지, 차이 마스크 전체, 중복 페이지·정렬 실패 보류");
    return 1;
}
int main(int argc,char **argv)
{
    if(argc!=3 || chdir(argv[2])) return 1;
    if(!strcmp(argv[1],"create")) return !generate();
    if(!strcmp(argv[1],"legacy-roundtrip")) {
        Document source,target;
        return !(load_pdf("B-standard.pdf",&source) && load_pdf("C.pdf",&target) &&
            roundtrip(&source,&target) && save_pdf("result.pdf",&target));
    }
    if(!strcmp(argv[1],"legacy-overwrite")) {
        Document target;
        if(!load_pdf("C.pdf",&target)) return 1;
        return !save_pdf("C.pdf",&target);
    }
    if(!strcmp(argv[1],"verify")) return !verify();
    return 1;
}
