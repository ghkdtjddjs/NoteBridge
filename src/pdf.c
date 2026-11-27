#define _GNU_SOURCE
#include "probe.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>

const char *const kind_name[] = {"Highlight", "Text", "Ink"};
/* This bounded PDF 1.4 profile belongs to the experiment. Every accepted
   byte must agree with the reconstructed document, including xref offsets. */
enum { PER_PAGE = 3 + MAX_NOTES, LIMIT = 128 * 1024 };
static int page_id(const Document *doc,int p)
{
    int id=4;
    for(int i=0;i<p;++i) id+=3+doc->pages[i].count;
    return id;
}
static void object(FILE *f, long *xref, int id)
{
    xref[id] = ftell(f);
    fprintf(f, "%d 0 obj\n", id);
}
static void numbers(FILE *f, const int *v, int n)
{
    for (int i = 0; i < n; ++i) fprintf(f, "%s%d", i ? " " : "", v[i]);
}
static void encode(FILE *f, const Document *doc)
{
    long offsets[4 + MAX_PAGES * PER_PAGE] = {0};
    /* Legacy wire signature: preserve canonical bytes of existing P1 fixtures. */
    fputs("%PDF-1.4\n%NoteCarry P1 fixture v1\n", f);
    object(f, offsets, 1);
    fputs("<< /Type /Catalog /Pages 2 0 R >>\nendobj\n", f);
    object(f, offsets, 2);
    fprintf(f, "<< /Type /Pages /Count %d /Kids [", doc->count);
    for (int i = 0; i < doc->count; ++i) fprintf(f, "%d 0 R ", page_id(doc,i));
    fputs("] >>\nendobj\n", f);
    object(f, offsets, 3);
    fputs("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>\nendobj\n", f);
    for (int i = 0; i < doc->count; ++i) {
        const Page *p = &doc->pages[i];
        int id = page_id(doc,i);
        object(f, offsets, id);
        fprintf(f, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Resources << /Font << /F1 3 0 R >> /XObject << /Im %d 0 R >> >> /Contents %d 0 R /Annots [", W,H,id+2,id+1);
        for (int j = 0; j < p->count; ++j) fprintf(f,"%d 0 R ",id+3+j);
        fputs("] >>\nendobj\n",f);
        char ops[256];
        int len = snprintf(ops,sizeof ops,"q %d 0 0 %d 0 0 cm /Im Do Q\nBT /F1 8 Tf %d %d Td (%s) Tj ET\n",W,H,p->x,p->y,p->title);
        object(f,offsets,id+1);
        fprintf(f,"<< /Length %d >>\nstream\n%sendstream\nendobj\n",len,ops);
        object(f,offsets,id+2);
        fprintf(f,"<< /Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceGray /BitsPerComponent 8 /Filter /ASCIIHexDecode /Length %d >>\nstream\n",W,H,2*W*H+1);
        for (int y=0;y<H;++y) for (int x=0;x<W;++x) fprintf(f,"%02X",p->pixels[y][x]);
        fputs(">\nendstream\nendobj\n",f);
        for (int j=0;j<p->count;++j) {
            const Note *n=&p->notes[j];
            object(f,offsets,id+3+j);
            fprintf(f,"<< /Type /Annot /Subtype /%s /Rect [",kind_name[n->kind]);
            numbers(f,n->rect,4);
            fputs("] /C [",f); numbers(f,n->rgb,3);
            fprintf(f,"] /Contents (%s) /F 4",n->memo);
            if (n->kind==INK) {
                fputs(" /BS << /W 2 >> /InkList [[",f);
                numbers(f,n->geometry,6); fputs("]]",f);
            } else if (n->kind==HIGHLIGHT) {
                fputs(" /CA 0.5 /QuadPoints [",f);
                numbers(f,n->geometry,8); fputc(']',f);
            }
            fputs(" >>\nendobj\n",f);
        }
    }
    long start=ftell(f);
    int size = page_id(doc,doc->count-1)+3+doc->pages[doc->count-1].count;
    fprintf(f,"xref\n0 %d\n0000000000 65535 f \n",size);
    for(int i=1;i<size;++i) fprintf(f,"%010ld 00000 n \n",offsets[i]);
    fprintf(f,"trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%ld\n%%%%EOF\n",size,start);
}
static int literal(const char *s,char *out,size_t cap)
{
    if (!s) return 0;
    const char *end=strchr(s,')');
    if (!end || end==s || (size_t)(end-s)>=cap) return 0;
    for (const char *p=s;p<end;++p)
        if ((unsigned char)*p<32 || (unsigned char)*p>126 || *p=='(' || *p=='\\') return 0;
    memcpy(out,s,end-s); out[end-s]=0;
    return 1;
}
static char *after(char *s,const char *key)
{
    char *p=strstr(s,key);
    return p ? p+strlen(key) : NULL;
}
static int ints(char *s,int *v,int n)
{
    if (!s) return 0;
    for(int i=0;i<n;++i) {
        char *end;
        long k=strtol(s,&end,10);
        if(s==end || k < -4096 || k > 4096) return 0;
        v[i]=(int)k; s=end;
    }
    return 1;
}
static int note_read(char *s,Note *n)
{
    for (int k=0;k<3;++k) if (!strncmp(s,kind_name[k],strlen(kind_name[k]))) {
        n->kind=k;
        return ints(after(s,"/Rect ["),n->rect,4) && ints(after(s,"/C ["),n->rgb,3)
            && literal(after(s,"/Contents ("),n->memo,sizeof n->memo)
            && (k==TEXT || ints(after(s,k==INK?"/InkList [[":"/QuadPoints ["),n->geometry,k==INK?6:8));
    }
    return 0;
}
static int decode(char *s,Document *doc)
{
    char *count=after(s,"/Type /Pages /Count ");
    if (!ints(count,&doc->count,1) || doc->count<1 || doc->count>MAX_PAGES) return 0;
    for(int i=0;i<doc->count;++i) {
        Page *p=&doc->pages[i];
        char *start=after(s,"/Type /Page ");
        char *next=start ? strstr(start,"/Type /Page ") : NULL;
        if(!start) return 0;
        if(next) *next=0;
        char *ops=after(start,"BT /F1 8 Tf ");
        int xy[2];
        if (!ops || !ints(ops,xy,2) || !literal(after(ops," Td ("),p->title,sizeof p->title)) return 0;
        p->x=xy[0]; p->y=xy[1];
        char *img=after(ops,"/ASCIIHexDecode ");
        char *pix=img ? after(img,"stream\n") : NULL;
        if (!pix || strspn(pix,"0123456789ABCDEF") != 2*W*H) return 0;
        const char *digits="0123456789ABCDEF";
        for(int y=0;y<H;++y) for(int x=0;x<W;++x,pix+=2)
            p->pixels[y][x]=16*(strchr(digits,pix[0])-digits)+(strchr(digits,pix[1])-digits);
        p->count=0;
        while((pix=after(pix,"/Type /Annot /Subtype /"))) {
            if(p->count==MAX_NOTES || !note_read(pix,&p->notes[p->count++])) return 0;
        }
        if(next) *next='/';
        s=next ? next : start+strlen(start);
    }
    return 1;
}
int load_pdf(const char *path, Document *doc)
{
    FILE *f=fopen(path,"rb");
    if(!f) { perror(path); return 0; }
    char *buf=malloc(LIMIT+1), *canonical=NULL;
    size_t n=buf?fread(buf,1,LIMIT,f):0, size=0;
    int ok=buf && n<LIMIT && !ferror(f);
    fclose(f);
    if(ok) {
        buf[n]=0;
        memset(doc,0,sizeof *doc);
        ok=decode(buf,doc);
    }
    if(ok) {
        FILE *out=open_memstream(&canonical,&size);
        if(out) { encode(out,doc); ok=fclose(out)==0 && size==n && !memcmp(buf,canonical,n); }
        else ok=0;
    }
    free(canonical); free(buf);
    if(!ok) fprintf(stderr,"%s: P1 합성 PDF 형식과 일치하지 않습니다.\n",path);
    return ok;
}
int save_pdf(const char *path,const Document *doc)
{
    char *tmp=NULL;
    if(asprintf(&tmp,"%s.tmp.XXXXXX",path)<0) return 0;
    int fd=mkstemp(tmp);
    if(fd<0) { perror(path); free(tmp); return 0; }
    FILE *f=fdopen(fd,"wb");
    int ok=0;
    if(f) {
        encode(f,doc);
        ok=!ferror(f) && fflush(f)==0 && fsync(fd)==0;
        if(fclose(f)!=0) ok=0;
    } else close(fd);
    Document check;
    if(ok) ok=load_pdf(tmp,&check);
    if(ok) ok=link(tmp,path)==0; /* atomic create, including alias protection */
    if(!ok) perror(path);
    unlink(tmp); free(tmp);
    return ok;
}
