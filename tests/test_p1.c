#define _XOPEN_SOURCE 700
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <unistd.h>

static void require(int ok,const char *message)
{
    if (!ok) { fprintf(stderr,"FAIL: %s\n",message); exit(1); }
}

static void command(int expected,char *const argv[])
{
    fflush(NULL);
    pid_t pid=fork();
    require(pid>=0,"fork");
    if (!pid) { execv(argv[0],argv); perror(argv[0]); _exit(127); }
    int status;
    while (waitpid(pid,&status,0)<0) require(errno==EINTR,"waitpid");
    require(WIFEXITED(status) && WEXITSTATUS(status)==expected,argv[1]);
}

static int lines_with(const char *path,const char *needle)
{
    FILE *stream=fopen(path,"r");
    require(stream!=NULL,path);
    char *line=NULL;
    size_t size=0;
    int count=0;
    while(getline(&line,&size,stream)>=0) if(strstr(line,needle)) ++count;
    require(!ferror(stream),"보고서 읽기");
    free(line); fclose(stream);
    return count;
}

static void digest(const char *path,unsigned char hash[32])
{
    FILE *f=fopen(path,"rb");
    require(f!=NULL,path);
    unsigned char buf[4096];
    fz_sha256 s;
    fz_sha256_init(&s);
    size_t n;
    while ((n=fread(buf,1,sizeof buf,f))) fz_sha256_update(&s,buf,n);
    require(!ferror(f),"hash read");
    fclose(f);
    fz_sha256_final(&s,hash);
}

static void verify_page(fz_context *ctx,pdf_document *doc)
{
    const char *memos[]={"Already in C","Marked phrase","Review this","Pen stroke"};
    const enum pdf_annot_type types[]={PDF_ANNOT_TEXT,PDF_ANNOT_HIGHLIGHT,PDF_ANNOT_TEXT,PDF_ANNOT_INK};
    const float colors[][3]={{0,1,0},{1,1,0},{1,0,0},{0,0,1}};
    const fz_rect rects[]={{102,70,118,86},{8,77,60,87},{88,58,104,74},{58,28,91,52}};
    require(pdf_count_pages(ctx,doc)==2,"페이지 수");
    pdf_page *page=pdf_load_page(ctx,doc,0);
    require(!pdf_first_annot(ctx,page),"삽입된 1쪽의 주석 수");
    fz_drop_page(ctx,(fz_page *)page);
    page=pdf_load_page(ctx,doc,1);
    int i=0;
    for (pdf_annot *a=pdf_first_annot(ctx,page);a;a=pdf_next_annot(ctx,a),++i) {
        require(i<4 && pdf_annot_type(ctx,a)==types[i],"유형");
        require(!strcmp(pdf_annot_contents(ctx,a),memos[i]),"내용");
        fz_rect r=pdf_dict_get_rect(ctx,pdf_annot_obj(ctx,a),PDF_NAME(Rect));
        require(r.x0==rects[i].x0 && r.y0==rects[i].y0 && r.x1==rects[i].x1 && r.y1==rects[i].y1,"원본 PDF Rect");
        int n;
        float color[4];
        pdf_annot_color(ctx,a,&n,color);
        require(n==3 && !memcmp(color,colors[i],sizeof colors[i]),"색");
        if (i==1) {
            fz_quad q=pdf_annot_quad_point(ctx,a,0);
            require(pdf_annot_quad_point_count(ctx,a)==1 && q.ul.x==8 && q.ul.y==9 &&
                q.ur.x==60 && q.ur.y==9 && q.ll.x==8 && q.ll.y==19 &&
                q.lr.x==60 && q.lr.y==19 && pdf_annot_opacity(ctx,a)==0.5f,"Highlight 모양");
        }
        if (i==3) {
            const fz_point pts[]={{60,66},{72,46},{89,62}};
            require(pdf_annot_ink_list_count(ctx,a)==1 && pdf_annot_ink_list_stroke_count(ctx,a,0)==3 &&
                pdf_annot_border_width(ctx,a)==2,"Ink 획");
            for (int k=0;k<3;++k) {
                fz_point v=pdf_annot_ink_list_stroke_vertex(ctx,a,0,k);
                require(v.x==pts[k].x && v.y==pts[k].y,"Ink 좌표");
            }
        }
    }
    require(i==4,"C 기존 1개 + 이전 3개");
    fz_pixmap *body=fz_new_pixmap_from_page_contents(ctx,(fz_page *)page,fz_identity,fz_device_rgb(ctx),0);
    fz_pixmap *marked=fz_new_pixmap_from_page(ctx,(fz_page *)page,fz_identity,fz_device_rgb(ctx),0);
    unsigned char one[16],two[16];
    fz_md5_pixmap(ctx,body,one); fz_md5_pixmap(ctx,marked,two);
    require(memcmp(one,two,16)!=0,"주석 포함 렌더와 본문 렌더 구별");
    fz_drop_pixmap(ctx,body); fz_drop_pixmap(ctx,marked);
    fz_drop_page(ctx,(fz_page *)page);
}

int main(int argc,char **argv)
{
    char *cli=realpath(argc==2?argv[1]:"build/notebridge",NULL);
    char *fixtures=realpath("build/fixtures",NULL);
    char folder[]="build/test-XXXXXX";
    require(cli && fixtures && mkdtemp(folder),"검증 폴더 생성");
    printf("검증 폴더 %s\n",folder);
    require(chdir(folder)==0,"검증 폴더 진입");
    command(0,(char *[]){fixtures,"create",".",NULL});
    command(0,(char *[]){fixtures,"legacy-roundtrip",".",NULL});
    command(1,(char *[]){fixtures,"legacy-overwrite",".",NULL});
    command(0,(char *[]){fixtures,"verify",".",NULL});
    command(2,(char *[]){cli,"flat","A.pdf","B-flat.pdf","C.pdf","candidates.pdf",NULL});
    require(access("candidates.pdf",R_OK)==0,"차이 PDF 생성");
    command(2,(char *[]){cli,"roundtrip","B-flat.pdf","C.pdf","assisted.pdf","--base","A.pdf",NULL});
    require(access("assisted.pdf.base-mask.pdf",R_OK)==0,"선택 A 보조 출력");
    command(0,(char *[]){cli,"roundtrip","B-standard.pdf","C.pdf","bad-base.pdf","--base","absent.pdf",NULL});
    require(access("bad-base.pdf",R_OK)==0,"선택 A 누락 시 B/C 결과 보존");
    /* Start the default engine in a directory with only B/C input variants.
       There is no base document, oracle mask or cached feature in its cwd. */
    require(mkdir("bc",0700)==0,"B/C 작업 폴더");
    const char *inputs[]={"B-standard.pdf","B-mixed.pdf","B-flat.pdf","C.pdf","C-clean.pdf","C-unrelated.pdf"};
    for(size_t i=0;i<sizeof inputs/sizeof inputs[0];++i) {
        char name[64];
        snprintf(name,sizeof name,"bc/%s",inputs[i]);
        require(link(inputs[i],name)==0,"B/C 파일 준비");
    }
    require(chdir("bc")==0 && access("A.pdf",F_OK)<0 && access("candidates.pdf",F_OK)<0,"정답 자료 격리");
    unsigned char before[2][32],after[32];
    digest("B-standard.pdf",before[0]); digest("C.pdf",before[1]);
    command(0,(char *[]){cli,"inspect","--chars","B-standard.pdf",NULL});
    command(0,(char *[]){cli,"roundtrip","B-standard.pdf","C.pdf","MuPDF-result.pdf",NULL});
    command(0,(char *[]){cli,"inspect","MuPDF-result.pdf",NULL});
    command(0,(char *[]){cli,"roundtrip","MuPDF-result.pdf","C-clean.pdf","compressed-source.pdf",NULL});
    command(2,(char *[]){cli,"roundtrip","B-standard.pdf","C-unrelated.pdf","unmatched.pdf",NULL});
    require(access("unmatched.pdf",F_OK)<0 && errno==ENOENT,"대응 실패 후 출력 없음");
    require(lines_with("unmatched.pdf.review.tsv","archived\t")==3,"대응 없는 필기 보관");
    unsigned char prior_report[32];
    digest("unmatched.pdf.review.tsv",prior_report);
    command(1,(char *[]){cli,"roundtrip","B-standard.pdf","C-unrelated.pdf","unmatched.pdf",NULL});
    digest("unmatched.pdf.review.tsv",after);
    require(!memcmp(after,prior_report,32),"기존 보관 보고서 보호");
    command(2,(char *[]){cli,"roundtrip","B-mixed.pdf","C.pdf","partial.pdf",NULL});
    require(lines_with("partial.pdf.review.tsv","placed\t")==3 &&
            lines_with("partial.pdf.review.tsv","possible-duplicate")==1 &&
            lines_with("partial.pdf.review.tsv","archived\t")==1,"부분 이전 항목 구분");
    command(2,(char *[]){cli,"roundtrip","B-flat.pdf","C.pdf","flat-bc.pdf",NULL});
    require(lines_with("flat-bc.pdf.review.tsv","Visual\t")==2 &&
            lines_with("flat-bc.pdf.review.tsv","64.000 68.000 82.000 76.000")==1 &&
            lines_with("flat-bc.pdf.review.tsv","103.000 42.000 106.000 44.000")==1,
            "B/C만으로 본문 차이의 획·잡음 후보 검출");
    command(0,(char *[]){cli,"place-region","B-flat.pdf","C.pdf","manual.pdf",
        "1","64","68","82","76","2","61","66",NULL});
    require(lines_with("manual.pdf.review.tsv","user-selected-body-crop")==1,"명시적 영역 배치");
    require(link("C.pdf","hard.pdf")==0 && symlink("B-standard.pdf","sym.pdf")==0,"별칭 생성");
    char *existing[]={"B-standard.pdf","C.pdf","hard.pdf","sym.pdf","MuPDF-result.pdf"};
    for (size_t i=0;i<sizeof existing/sizeof existing[0];++i)
        command(1,(char *[]){cli,"roundtrip","B-standard.pdf","C.pdf",existing[i],NULL});
    command(2,(char *[]){cli,"roundtrip","B-standard.pdf","MuPDF-result.pdf","repeat.pdf",NULL});
    require(access("repeat.pdf",F_OK)<0 && errno==ENOENT,"중복 보류 후 출력 없음");
    digest("B-standard.pdf",after); require(!memcmp(before[0],after,32),"B 해시 보존");
    digest("C.pdf",after); require(!memcmp(before[1],after,32),"C 해시 보존");
    fz_context *ctx=fz_new_context(NULL,NULL,FZ_STORE_DEFAULT);
    require(ctx!=NULL,"MuPDF 초기화");
    fz_try(ctx) {
        pdf_document *doc=pdf_open_document(ctx,"MuPDF-result.pdf");
        verify_page(ctx,doc); pdf_drop_document(ctx,doc);
        doc=pdf_open_document(ctx,"partial.pdf");
        verify_page(ctx,doc); pdf_drop_document(ctx,doc);
        doc=pdf_open_document(ctx,"manual.pdf");
        pdf_page *page=pdf_load_page(ctx,doc,1);
        pdf_annot *first=pdf_first_annot(ctx,page);
        pdf_annot *placed=first?pdf_next_annot(ctx,first):NULL;
        require(placed && pdf_annot_type(ctx,placed)==PDF_ANNOT_STAMP &&
                !pdf_next_annot(ctx,placed),"수동 배치와 기존 메모 재개방");
        fz_rect position=pdf_annot_rect(ctx,placed);
        require(position.x0==61 && position.y0==66 && position.x1==79 && position.y1==74,
                "사용자가 지정한 좌표");
        fz_pixmap *render=fz_new_pixmap_from_page(ctx,(fz_page *)page,fz_identity,fz_device_rgb(ctx),0);
        int dark=0;
        for(int y=66;y<74;++y) for(int x=61;x<79;++x) {
            int expected=y>=66+(x-61)/3 && y<69+(x-61)/3;
            unsigned char *rgb=render->samples+y*render->stride+3*x;
            if(rgb[0]<60) ++dark;
            require((rgb[0]<60)==expected,"잘라 옮긴 획의 렌더 위치");
        }
        require(dark==54,"잘라 옮긴 획 54픽셀");
        fz_drop_pixmap(ctx,render);
        fz_drop_page(ctx,(fz_page *)page); pdf_drop_document(ctx,doc);
    }
    fz_catch(ctx) { fprintf(stderr,"%s\n",fz_caught_message(ctx)); exit(1); }
    fz_drop_context(ctx); free(cli); free(fixtures);
    puts("PASS: MuPDF 주석·기하·렌더·페이지 삽입·입력 보호 및 기존 합성 검증");
    return 0;
}
