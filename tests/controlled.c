#define _GNU_SOURCE
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <errno.h>

/* A controlled target retains the source page content, including any marks
   already in that content. Drop only the separable Ink in this experiment. */
static void generate(fz_context *ctx,pdf_document *doc,const char *output)
{
    int removed=0;
    fz_var(removed);
    for(int i=0;i<pdf_count_pages(ctx,doc);++i) {
        pdf_page *p=pdf_load_page(ctx,doc,i);
        pdf_annot *a=pdf_first_annot(ctx,p);
        while(a) {
            pdf_annot *next=pdf_next_annot(ctx,a);
            if(pdf_annot_type(ctx,a)==PDF_ANNOT_INK) {
                if(!removed) {
                    pdf_obj *obj=pdf_annot_obj(ctx,a);
                    for(int k=0;k<pdf_dict_len(ctx,obj);++k)
                        printf("%s ",pdf_to_name(ctx,pdf_dict_get_key(ctx,obj,k)));
                    putchar('\n');
                }
                pdf_delete_annot(ctx,p,a);
                ++removed;
            }
            a=next;
        }
        fz_drop_page(ctx,(fz_page *)p);
    }
    pdf_obj *front=pdf_add_page(ctx,doc,fz_make_rect(0,0,612,792),0,NULL,NULL);
    pdf_insert_page(ctx,doc,0,front);
    pdf_drop_obj(ctx,front);
    char *tmp=NULL;
    if(asprintf(&tmp,"%s.XXXXXX",output)<0) fz_throw(ctx,FZ_ERROR_GENERIC,"경로 할당 실패");
    int fd=mkstemp(tmp);
    if(fd<0) {free(tmp); fz_throw(ctx,FZ_ERROR_GENERIC,"임시 파일 생성 실패");}
    close(fd);
    fz_try(ctx) {
        pdf_write_options opts=pdf_default_write_options;
        opts.do_garbage=1;
        pdf_save_document(ctx,doc,tmp,&opts);
        if(link(tmp,output)) fz_throw(ctx,FZ_ERROR_GENERIC,"새 C 저장 실패");
    }
    fz_always(ctx) { unlink(tmp); free(tmp); }
    fz_catch(ctx) fz_rethrow(ctx);
    printf("removed=%d inserted_blank=1\n",removed);
}

typedef struct { fz_rect rect; float rgb[4],width,opacity; int channels,parent,id,result_id; } Mark;
static int root(Mark *marks,int i)
{
    while(marks[i].parent!=i) i=marks[i].parent;
    return i;
}

static size_t compare_render(fz_context *ctx,pdf_page *a,pdf_page *b,int body_a,int body_b,int expect_equal)
{
    size_t changes=0;
    fz_var(changes);
    fz_pixmap *x=NULL,*y=NULL;
    fz_var(x); fz_var(y);
    fz_try(ctx) {
        x=(body_a?fz_new_pixmap_from_page_contents:fz_new_pixmap_from_page)(ctx,(fz_page *)a,
            fz_identity,fz_device_rgb(ctx),0);
        y=(body_b?fz_new_pixmap_from_page_contents:fz_new_pixmap_from_page)(ctx,(fz_page *)b,
            fz_identity,fz_device_rgb(ctx),0);
        if(x->w!=y->w || x->h!=y->h) fz_throw(ctx,FZ_ERROR_GENERIC,"render dimensions differ");
        for(int row=0;row<x->h;++row) {
            unsigned char *p=x->samples+row*x->stride,*q=y->samples+row*y->stride;
            if(!memcmp(p,q,(size_t)x->w*3)) continue;
            if(expect_equal) fz_throw(ctx,FZ_ERROR_GENERIC,"RGB render mismatch");
            for(int col=0;col<x->w;++col) if(memcmp(p+3*col,q+3*col,3)) ++changes;
        }
    }
    fz_always(ctx) { fz_drop_pixmap(ctx,x); fz_drop_pixmap(ctx,y); }
    fz_catch(ctx) fz_rethrow(ctx);
    return changes;
}

static int audit(fz_context *ctx,pdf_document *src,pdf_document *control,pdf_document *result)
{
    int groups=0,total=0,points=0,visible_pages=0;
    size_t visible_pixels=0;
    int n=pdf_count_pages(ctx,src);
    if(pdf_count_pages(ctx,control)!=n+1 || pdf_count_pages(ctx,result)!=n+1)
        fz_throw(ctx,FZ_ERROR_GENERIC,"page count mismatch");
    for(int i=0;i<n;++i) {
        pdf_page *b=pdf_load_page(ctx,src,i),*c=pdf_load_page(ctx,control,i+1),*r=pdf_load_page(ctx,result,i+1);
        if(pdf_first_annot(ctx,c)) fz_throw(ctx,FZ_ERROR_GENERIC,"annotation remains in control");
        compare_render(ctx,b,c,1,0,1);
        compare_render(ctx,b,r,0,0,1);
        size_t visible=compare_render(ctx,b,c,0,0,0);
        visible_pages+=visible>0;visible_pixels+=visible;
        int count=0;
        for(pdf_annot *a=pdf_first_annot(ctx,b);a;a=pdf_next_annot(ctx,a)) ++count;
        Mark *m=fz_calloc(ctx,count,sizeof *m);
        pdf_annot *t=pdf_first_annot(ctx,r);
        int j=0;
        for(pdf_annot *a=pdf_first_annot(ctx,b);a;a=pdf_next_annot(ctx,a),++j) {
            if(!t || pdf_annot_type(ctx,t)!=PDF_ANNOT_INK || pdf_annot_type(ctx,a)!=PDF_ANNOT_INK)
                fz_throw(ctx,FZ_ERROR_GENERIC,"Ink count/type mismatch");
            float colors[4], target_colors[4];
            int channels, target_channels;
            pdf_annot_color(ctx,a,&channels,colors); pdf_annot_color(ctx,t,&target_channels,target_colors);
            fz_rect ar=pdf_bound_annot(ctx,a), tr=pdf_bound_annot(ctx,t);
            if(channels!=target_channels || memcmp(colors,target_colors,channels*sizeof(float)) ||
               memcmp(&ar,&tr,sizeof ar) || pdf_annot_border_width(ctx,a)!=pdf_annot_border_width(ctx,t) ||
               pdf_annot_opacity(ctx,a)!=pdf_annot_opacity(ctx,t) ||
               pdf_annot_ink_list_count(ctx,a)!=pdf_annot_ink_list_count(ctx,t))
                fz_throw(ctx,FZ_ERROR_GENERIC,"Ink style/rect mismatch");
            for(int stroke=0;stroke<pdf_annot_ink_list_count(ctx,a);++stroke) {
                int vertices=pdf_annot_ink_list_stroke_count(ctx,a,stroke);
                if(vertices!=pdf_annot_ink_list_stroke_count(ctx,t,stroke))
                    fz_throw(ctx,FZ_ERROR_GENERIC,"stroke size mismatch");
                points+=vertices;
                for(int v=0;v<vertices;++v) {
                    fz_point x=pdf_annot_ink_list_stroke_vertex(ctx,a,stroke,v);
                    fz_point y=pdf_annot_ink_list_stroke_vertex(ctx,t,stroke,v);
                    if(x.x!=y.x || x.y!=y.y) fz_throw(ctx,FZ_ERROR_GENERIC,"vertex mismatch");
                }
            }
            m[j].rect=pdf_bound_annot(ctx,a);
            pdf_annot_color(ctx,a,&m[j].channels,m[j].rgb);
            m[j].width=pdf_annot_border_width(ctx,a); m[j].opacity=pdf_annot_opacity(ctx,a);
            m[j].result_id=pdf_to_num(ctx,pdf_annot_obj(ctx,t));
            m[j].parent=j; m[j].id=pdf_to_num(ctx,pdf_annot_obj(ctx,a));
            for(int k=0;k<j;++k) {
                fz_rect expanded=fz_expand_rect(m[j].rect,6);
                if(!fz_is_empty_rect(fz_intersect_rect(expanded,m[k].rect)) &&
                   m[k].channels==m[j].channels && !memcmp(m[j].rgb,m[k].rgb,sizeof(float)*m[j].channels) &&
                   m[k].width==m[j].width && m[k].opacity==m[j].opacity)
                    m[root(m,k)].parent=root(m,j);
            }
            t=pdf_next_annot(ctx,t);
        }
        if(t) fz_throw(ctx,FZ_ERROR_GENERIC,"extra result annotation");
        int page_groups=0;
        for(j=0;j<count;++j) {
            int head=root(m,j);
            if(head==j) ++page_groups;
            printf("group_member\t%d\t%d\t%d\t%d\t%d\n",i+1,m[j].id,m[head].id,i+2,m[j].result_id);
        }
        printf("page\t%d\t%d\t%d\t%d\t%zu\n",i+1,i+2,count,page_groups,visible);
        groups+=page_groups;total+=count;
        fz_free(ctx,m);fz_drop_page(ctx,(fz_page *)b);fz_drop_page(ctx,(fz_page *)c);fz_drop_page(ctx,(fz_page *)r);
    }
    printf("pages=%d ink=%d vertices=%d spatial_groups=%d rgb_different_pixels=0 visible_ink_pages=%d visible_ink_pixels=%zu\n",n,total,points,groups,visible_pages,visible_pixels);
    return total;
}
static int run(char *const args[])
{
    pid_t pid=fork();
    if(pid<0) return 1;
    if(pid==0) {execv(args[0],args);_exit(127);}
    int status;
    while(waitpid(pid,&status,0)<0) if(errno!=EINTR) return 1;
    return !WIFEXITED(status) || WEXITSTATUS(status)!=0;
}

static int regression(char *tool,char *source)
{
    char dir[]="build/controlled-test-XXXXXX",control[96],result[96];
    if(!mkdtemp(dir)) return 1;
    snprintf(control,sizeof control,"%s/control.pdf",dir);
    snprintf(result,sizeof result,"%s/result.pdf",dir);
    return run((char *[]){tool,"create",source,control,NULL}) ||
        run((char *[]){"build/notebridge","roundtrip",source,control,result,NULL}) ||
        run((char *[]){tool,"audit",source,control,result,NULL});
}

int main(int argc,char **argv)
{
    if(argc==3 && !strcmp(argv[1],"regression")) return regression(argv[0],argv[2]);
    if(argc==3 && !strcmp(argv[1],"optional-regression")) {
        if(access(argv[2],R_OK)==0) return regression(argv[0],argv[2]);
        if(errno!=ENOENT && errno!=EACCES) {perror(argv[2]);return 1;}
        puts("SKIP: private B PDF unavailable; real Ink audit not run.");
        return 0;
    }
    int create=argc==4 && !strcmp(argv[1],"create");
    if(!create && !(argc==5 && !strcmp(argv[1],"audit"))) return 1;
    fz_context *ctx=fz_new_context(NULL,NULL,FZ_STORE_DEFAULT);
    if(!ctx) return 1;
    int rc=0;
    pdf_document *b=NULL,*c=NULL,*r=NULL;
    fz_var(b);fz_var(c);fz_var(r);
    fz_try(ctx) {
        b=pdf_open_document(ctx,argv[2]);
        if(create) generate(ctx,b,argv[3]);
        else {c=pdf_open_document(ctx,argv[3]);r=pdf_open_document(ctx,argv[4]);audit(ctx,b,c,r);}
    }
    fz_always(ctx) { pdf_drop_document(ctx,r);pdf_drop_document(ctx,c);pdf_drop_document(ctx,b); }
    fz_catch(ctx) { fprintf(stderr,"%s\n",fz_caught_message(ctx));rc=1; }
    fz_drop_context(ctx);return rc;
}
