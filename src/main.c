#define _GNU_SOURCE
#include "probe.h"
#include "gui.h"
#include "compare.h"
#include "study.h"
#include <locale.h>
#include "mupdf_io.h"
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <limits.h>

static int page_number(const char *s)
{
    char *end;
    long n=strtol(s,&end,10);
    return *s && !*end && n>0 && n<=INT_MAX?(int)n:0;
}
static int coordinate(const char *s,float *v)
{
    char *end;
    *v=strtof(s,&end);
    return *s && !*end && isfinite(*v);
}
static int optional_base(const char *base,const char *marked,const char *target,const char *out)
{
    Document a,b,c;
    Difference d;
    if(!load_pdf(base,&a) || !load_pdf(marked,&b) || !load_pdf(target,&c)) return -1;
    if(!flat_diff(&a,&b,&c,&d)) { fputs("페이지 대응·정렬 또는 후보 수 확인 필요\n",stderr); return -2; }
    printf("A→B 이동 (%d,%d) px, C %d쪽, 확인 필요 영역 %d개\n",d.dx,d.dy,d.target+1,d.count);
    for(int i=0;i<d.count;++i) {
        Region r=d.regions[i];
        printf("  [%d,%d .. %d,%d] %d px\n",r.x0,r.y0,r.x1,r.y1,r.area);
    }
    if(!review_pdf(out,&d)) return 1;
    return d.count ? 2 : 0;
}
int main(int argc,char **argv)
{
    setlocale(LC_CTYPE,"");
    if(argc>=2 && !strcmp(argv[1],"compare")) {
        if(argc!=4 && argc!=5) {fputs("사용법: notebridge compare OLD.pdf NEW.pdf [REPORT.tsv]\n",stderr);return 1;}
        GError *error=NULL;
        Comparison *c=compare_open(argv[2],argv[3],&error);
        if(c && argc==5) compare_save(c,argv[4],&error);
        else if(c) {char *text=compare_report(c);fputs(text,stdout);g_free(text);}
        compare_free(c);
        if(error) {fprintf(stderr,"%s\n",error->message);g_error_free(error);return 1;}
        return 0;
    }
    if(argc>=2 && !strcmp(argv[1],"notes")) return study_cli(argc-1,argv+1);
    if(argc==3 && !strcmp(argv[1],"gui")) return review_gui(argv[2],NULL);
    if(argc==1 || (argc==2 && !strcmp(argv[1],"gui"))) return review_gui(NULL,NULL);
    if(argc==4 && !strcmp(argv[1],"gui")) return review_gui(argv[2],argv[3]);
    if(argc==3 && !strcmp(argv[1],"inspect"))
        return mu_inspect(argv[2],0);
    if(argc==4 && !strcmp(argv[1],"inspect") && !strcmp(argv[2],"--chars"))
        return mu_inspect(argv[3],1);
    if(argc==4 && !strcmp(argv[1],"inspect") && !strcmp(argv[2],"--notes"))
        return mu_inspect(argv[3],2);
    if((argc==5 || (argc==7 && !strcmp(argv[5],"--base"))) && !strcmp(argv[1],"roundtrip")) {
        int rc=mu_save(argv[2],argv[3],argv[4],NULL);
        if(argc==5 || rc==1) return rc;
        char *mask=NULL;
        if(asprintf(&mask,"%s.base-mask.pdf",argv[4])<0) return 1;
        int extra=optional_base(argv[6],argv[2],argv[3],mask);
        free(mask);
        if(extra<0) { fputs("선택 A 보조 분석 생략, B/C 결과 유지\n",stderr); return rc; }
        return extra==0?rc:extra;
    }
    if(argc==13 && !strcmp(argv[1],"place-region")) {
        Clip clip={.b_page=page_number(argv[5]),.c_page=page_number(argv[10])};
        if(!clip.b_page || !clip.c_page || !coordinate(argv[6],&clip.x0) ||
           !coordinate(argv[7],&clip.y0) || !coordinate(argv[8],&clip.x1) ||
           !coordinate(argv[9],&clip.y1) || !coordinate(argv[11],&clip.x) || !coordinate(argv[12],&clip.y)) {
            fputs("페이지 번호 또는 좌표 오류\n",stderr);
            return 1;
        }
        return mu_save(argv[2],argv[3],argv[4],&clip);
    }
    if(argc==6 && !strcmp(argv[1],"flat")) {
        int rc=optional_base(argv[2],argv[3],argv[4],argv[5]);
        return rc<0?-rc:rc;
    }
    fputs("사용법: notebridge compare OLD NEW [REPORT.tsv] | gui [B [C]] | notes --help | inspect [--chars|--notes] FILE | roundtrip B C OUT [--base A] | place-region B C OUT BP X0 Y0 X1 Y1 CP X Y | flat A B C MASK.pdf\n",stderr);
    return 1;
}
