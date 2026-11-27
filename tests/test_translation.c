#define _GNU_SOURCE
#include "mupdf_io.h"
#include "session.h"
#include <mupdf/pdf.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void require(int ok,const char *message)
{
    if(!ok) {fprintf(stderr,"FAIL: %s\n",message);exit(1);}
}

/* Test coordinates use top-left page space. Only the fixture builder and
   independent oracle know the offsets. The engine receives the two PDFs. */
static const fz_point original[]={{20,30},{28,32},{40,31},{45,30},{48,32}};
static const float rgb[]={0.75f,0.25f,0.50f};

static void fixture(fz_context *ctx,const char *path,int ink,int dx,int dy,int uneven)
{
    pdf_document *doc=pdf_open_document(ctx,"docs/p1/samples/B-standard.pdf");
    pdf_page *p=pdf_load_page(ctx,doc,0);
    while(pdf_first_annot(ctx,p)) pdf_delete_annot(ctx,p,pdf_first_annot(ctx,p));
    char ops[256];
    int n=snprintf(ops,sizeof ops,
        "BT /F1 9 Tf 1 0 0 1 %d %d Tm (Lecture title) Tj "
        "1 0 0 1 %d %d Tm (Lecture body) Tj ET\n",20+dx,65-dy,20+dx+uneven,49-dy);
    fz_buffer *buf=fz_new_buffer_from_copied_data(ctx,(unsigned char *)ops,n);
    pdf_dict_put_drop(ctx,pdf_lookup_page_obj(ctx,doc,0),PDF_NAME(Contents),pdf_add_stream(ctx,doc,buf,NULL,0));
    fz_drop_buffer(ctx,buf);
    if(ink) {
        pdf_annot *a=pdf_create_annot(ctx,p,PDF_ANNOT_INK);
        int sizes[]={3,2};
        pdf_set_annot_ink_list(ctx,a,2,sizes,original);
        pdf_set_annot_color(ctx,a,3,rgb);
        pdf_set_annot_opacity(ctx,a,0.375f);
        pdf_set_annot_border_width(ctx,a,2.5f);
        pdf_update_annot(ctx,a);
        pdf_drop_annot(ctx,a);
    }
    fz_drop_page(ctx,(fz_page *)p);
    pdf_save_document(ctx,doc,path,&pdf_default_write_options);
    pdf_drop_document(ctx,doc);
}

static void verify(fz_context *ctx,const char *path,int dx,int dy)
{
    pdf_document *doc=pdf_open_document(ctx,path);
    pdf_page *page=pdf_load_page(ctx,doc,0);
    pdf_annot *a=pdf_first_annot(ctx,page);
    require(a && pdf_annot_type(ctx,a)==PDF_ANNOT_INK && !pdf_next_annot(ctx,a),"one Ink");
    float color[4];int n;
    pdf_annot_color(ctx,a,&n,color);
    require(n==3 && !memcmp(rgb,color,sizeof rgb),"RGB");
    require(pdf_annot_opacity(ctx,a)==0.375f && pdf_annot_border_width(ctx,a)==2.5f,"opacity/width");
    require(pdf_annot_ink_list_count(ctx,a)==2,"two strokes");
    int vertex=0;
    for(int s=0;s<2;++s) {
        int length=pdf_annot_ink_list_stroke_count(ctx,a,s);
        require(length==(s?2:3),"stroke lengths");
        for(int i=0;i<length;++i,++vertex) {
            fz_point point=pdf_annot_ink_list_stroke_vertex(ctx,a,s,i);
            require(point.x==original[vertex].x+dx && point.y==original[vertex].y+dy,"translated vertex");
        }
    }
    fz_drop_page(ctx,(fz_page *)page);pdf_drop_document(ctx,doc);
}

static void trial(fz_context *ctx,const char *dir,const char *b,int dx,int dy)
{
    char *c=g_strdup_printf("%s/C-%d.pdf",dir,dx),*out=g_strdup_printf("%s/CLI-%d.pdf",dir,dx);
    char *gui=g_strdup_printf("%s/plan-%d.pdf",dir,dx),*error=NULL;
    fixture(ctx,c,0,dx,dy,0);
    require(mu_save(b,c,out,NULL)==0,"CLI auto migration");
    verify(ctx,out,dx,dy);
    ReviewPlan *plan=mu_analyze(b,c,&error);
    require(plan && plan->rows->len==2,error?error:"one Ink and one layout row");
    ReviewRow *r=&g_array_index(plan->rows,ReviewRow,0);
    require(!strcmp(g_array_index(plan->rows,ReviewRow,1).kind,"Body"),"informational layout");
    require(!strcmp(r->reason,"translated-identical-body") && !strcmp(r->status,"placed") &&
        r->destination.x0-r->source.x0==dx && r->destination.y0-r->source.y0==dy,"computed candidate");
    require(mu_save_plan(plan,gui)==0,"default GUI decision");
    verify(ctx,gui,dx,dy);
    printf("PASS: B/C measured shift (%+d,%+d) pt; CLI and review plan reopened\n",dx,dy);
    plan_free(plan);g_free(error);g_free(c);g_free(out);g_free(gui);
}

int main(void)
{
    char dir[]="build/translation-XXXXXX";
    require(mkdtemp(dir)!=NULL,"directory");
    char *b=g_build_filename(dir,"B.pdf",NULL),*c=g_build_filename(dir,"uneven.pdf",NULL);
    char *out=g_build_filename(dir,"held.pdf",NULL);
    fz_context *ctx=fz_new_context(NULL,NULL,FZ_STORE_DEFAULT);
    require(ctx!=NULL,"context");
    fz_try(ctx) {
        fixture(ctx,b,1,0,0,0);
        trial(ctx,dir,b,12,7);
        trial(ctx,dir,b,-9,14);
        fixture(ctx,c,0,12,7,3);
        require(mu_save(b,c,out,NULL)==2 && access(out,F_OK)!=0,"nonuniform movement held");
        printf("PASS: unequal line shifts held; fixtures %s\n",dir);
    }
    fz_catch(ctx) require(0,fz_caught_message(ctx));
    fz_drop_context(ctx);g_free(b);g_free(c);g_free(out);
    return 0;
}
