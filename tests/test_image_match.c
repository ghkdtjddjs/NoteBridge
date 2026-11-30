#include "image_match.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void unit_cases(void)
{
    unsigned char a[160*120],b[180*120],blank[160*120];
    memset(a,255,sizeof a);memset(b,255,sizeof b);memset(blank,255,sizeof blank);
    for(int y=10;y<110;y++) for(int x=10;x<150;x++)
        if((y/7+x/11)%3==0) a[y*160+x]=(unsigned char)((x*17+y*31)%130);
    for(int y=0;y<120;y++) memcpy(b+y*180+10,a+y*160,160);
    NBImage old={0},new={0},white={0};
    assert(nb_image_init(&old,a,160,120,160,1,160,120));
    assert(nb_image_init(&new,b,180,120,180,1,180,120));
    assert(nb_image_init(&white,blank,160,120,160,1,160,120));
    NBImageMatch m=nb_image_match(&old,&new);
    assert(m.valid && m.score>.99 && fabs(m.sx-1)<.001 && fabs(m.tx-10)<.001);
    m=nb_image_match(&new,&old);
    assert(m.valid && m.score>.99 && fabs(m.tx+10)<.001);
    assert(!nb_image_match(&white,&white).valid);
    nb_image_drop(&old);nb_image_drop(&new);nb_image_drop(&white);
    puts("PASS: centered print margins in both directions; blank images rejected");
}
/* Optional local-only PGM inputs exercise exactly the C matcher used by F1/F2. */
static NBImage read_pgm(const char *dir,char prefix,int page)
{
    char path[2048],magic[3];int w,h,maxval;
    snprintf(path,sizeof path,"%s/%c-%02d.pgm",dir,prefix,page);
    FILE *f=fopen(path,"rb");assert(f);
    assert(fscanf(f,"%2s %d %d %d",magic,&w,&h,&maxval)==4);
    assert(!strcmp(magic,"P5") && maxval==255 && w>0 && h>0);
    assert(fgetc(f)=='\n');
    unsigned char *p=malloc((size_t)w*h);assert(p);
    assert(fread(p,1,(size_t)w*h,f)==(size_t)w*h);fclose(f);
    NBImage image={0};assert(nb_image_init(&image,p,w,h,w,1,w,h));free(p);
    return image;
}
int main(int argc,char **argv)
{
    unit_cases();
    if(argc!=4) return 0;
    int na=atoi(argv[2]),nb=atoi(argv[3]);assert(na>0 && nb>0);
    NBImage *a=calloc(na,sizeof *a),*b=calloc(nb,sizeof *b);assert(a && b);
    double *scores=calloc((size_t)na*nb,sizeof *scores);assert(scores);
    for(int i=0;i<na;i++) a[i]=read_pgm(argv[1],'A',i+1);
    for(int j=0;j<nb;j++) b[j]=read_pgm(argv[1],'B',j+1);
    for(int i=0;i<na;i++) for(int j=0;j<nb;j++) scores[i*nb+j]=nb_image_match(a+i,b+j).score;
    puts("source\ttarget\tscore\tsource_margin\ttarget_margin\tsx\tsy\ttx\tty\tconfirmed");
    for(int i=0;i<na;i++) {
        int best=0;double runner=0,reverse=0;
        for(int j=1;j<nb;j++) if(scores[i*nb+j]>scores[i*nb+best]) best=j;
        for(int j=0;j<nb;j++) if(j!=best && scores[i*nb+j]>runner) runner=scores[i*nb+j];
        for(int k=0;k<na;k++) if(k!=i && scores[k*nb+best]>reverse) reverse=scores[k*nb+best];
        NBImageMatch m=nb_image_match(a+i,b+best);
        printf("%d\t%d\t%.6f\t%.6f\t%.6f\t%.6f\t%.6f\t%.6f\t%.6f\t%d\n",
            i+1,best+1,m.score,m.score-runner,m.score-reverse,m.sx,m.sy,m.tx,m.ty,
            m.score>=.92 && m.score-runner>=.08 && m.score-reverse>=.08);
    }
    for(int i=0;i<na;i++) nb_image_drop(a+i);
    for(int j=0;j<nb;j++) nb_image_drop(b+j);
    free(a);free(b);free(scores);return 0;
}
