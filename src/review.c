#define _GNU_SOURCE
#include "probe.h"
#include <stdlib.h>
#include <unistd.h>
#include <cairo/cairo-pdf.h>

int review_pdf(const char *path,const Difference *d)
{
    char *tmp=NULL;
    if(asprintf(&tmp,"%s.tmp.XXXXXX",path)<0) return 0;
    int fd=mkstemp(tmp);
    if(fd<0) { perror(path); free(tmp); return 0; }
    cairo_surface_t *s=cairo_pdf_surface_create(tmp,W,H);
    cairo_t *cr=cairo_create(s);
    cairo_set_source_rgb(cr,1,1,1);
    cairo_rectangle(cr,0,0,W,H); cairo_fill(cr);
    cairo_set_source_rgb(cr,0.7,0.12,0.05);
    for(int y=0;y<H;++y) for(int x=0;x<W;++x)
        if(d->mask[y][x]) cairo_rectangle(cr,x,y,1,1);
    cairo_fill(cr);
    cairo_surface_finish(s);
    int ok=!cairo_status(cr) && !cairo_surface_status(s) && fsync(fd)==0;
    cairo_destroy(cr); cairo_surface_destroy(s);
    if(close(fd)<0) ok=0;
    if(ok) ok=link(tmp,path)==0;
    if(!ok) fprintf(stderr,"후보 PDF 저장 실패: %s\n",path);
    unlink(tmp); free(tmp);
    return ok;
}
