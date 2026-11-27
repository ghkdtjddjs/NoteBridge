#define _GNU_SOURCE
#include "session.h"
#include <mupdf/pdf.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void check(int yes,const char *msg)
{
    if(!yes) {fprintf(stderr,"FAIL %s\n",msg);exit(1);}
}
static const char *vendor_key(fz_context *ctx,pdf_annot *annot)
{
    return pdf_to_text_string(ctx,pdf_dict_gets(ctx,pdf_annot_obj(ctx,annot),"FlexcilObjectKeyV1"));
}

static void real_edit(const char *dir)
{
    const char *b="samples/real/B-annotated.pdf",*c="docs/p1/controlled/C-inserted.pdf";
    char *error=NULL,*out=g_build_filename(dir,"real-edit.pdf",NULL);
    ReviewPlan *plan=mu_analyze(b,c,&error);
    check(plan && plan->rows->len==811,"real GUI review rows");
    int decisions=0;
    for(guint i=0;i<plan->rows->len;++i) {
        ReviewRow *r=&g_array_index(plan->rows,ReviewRow,i);
        if(r->object==582 || r->object==590) {
            fz_point pos={r->source.x0+12,r->source.y0+8};
            check(plan_decide(plan,i,r->object==582?HELD:CONFIRMED,5,pos),"real GUI decision");
            ++decisions;
        }
    }
    check(decisions==2 && mu_save_plan(plan,out)==2 && plan->saved_placed==810 &&
          plan->saved_review==1 && !plan->saved_archived,"real GUI save counts");
    fz_context *ctx=fz_new_context(NULL,NULL,FZ_STORE_DEFAULT);
    check(ctx!=NULL,"context");
    fz_try(ctx) {
        pdf_document *src=pdf_open_document(ctx,b),*result=pdf_open_document(ctx,out);
        pdf_page *old=pdf_load_page(ctx,src,3),*newpage=pdf_load_page(ctx,result,4);
        pdf_annot *pink=NULL,*blue=NULL,*moved=NULL;
        for(pdf_annot *a=pdf_first_annot(ctx,old);a;a=pdf_next_annot(ctx,a)) {
            int id=pdf_to_num(ctx,pdf_annot_obj(ctx,a));
            if(id==590) pink=a;
            if(id==582) blue=a;
        }
        check(pink && blue,"source items");
        int count=0;
        for(pdf_annot *a=pdf_first_annot(ctx,newpage);a;a=pdf_next_annot(ctx,a)) {
            ++count;
            check(strcmp(vendor_key(ctx,a),vendor_key(ctx,blue))!=0,"held real object absent");
            if(!strcmp(vendor_key(ctx,a),vendor_key(ctx,pink))) moved=a;
        }
        check(count==13 && moved,"real page 5 retained items");
        for(int v=0;v<pdf_annot_ink_list_stroke_count(ctx,pink,0);++v) {
            fz_point x=pdf_annot_ink_list_stroke_vertex(ctx,pink,0,v);
            fz_point y=pdf_annot_ink_list_stroke_vertex(ctx,moved,0,v);
            check(fabsf(y.x-x.x-12)<0.001f && fabsf(y.y-x.y-8)<0.001f,"real moved vertices");
        }
        fz_pixmap *x=pdf_new_pixmap_from_annot(ctx,pink,fz_identity,fz_device_rgb(ctx),NULL,1);
        fz_pixmap *y=pdf_new_pixmap_from_annot(ctx,moved,fz_identity,fz_device_rgb(ctx),NULL,1);
        check(y->x==x->x+12 && y->y==x->y+8 && x->w==y->w && x->h==y->h,"moved appearance bounds");
        for(int k=0;k<x->h;++k) check(!memcmp(x->samples+k*x->stride,y->samples+k*y->stride,
            (size_t)x->w*x->n),"moved translucent appearance");
        fz_drop_pixmap(ctx,x);fz_drop_pixmap(ctx,y);
        fz_drop_page(ctx,(fz_page *)old);fz_drop_page(ctx,(fz_page *)newpage);
        pdf_drop_document(ctx,src);pdf_drop_document(ctx,result);
    }
    fz_catch(ctx) check(0,fz_caught_message(ctx));
    fz_drop_context(ctx);plan_free(plan);g_free(out);g_free(error);
    puts("PASS: real Ink 590 moved (+12,+8), appearance preserved, Ink 582 held");
}

int main(void)
{
    char dir[]="build/review-test-XXXXXX";
    check(mkdtemp(dir)!=NULL,"test dir");
    char *c=g_build_filename(dir,"C.pdf",NULL),*out=g_build_filename(dir,"reviewed.pdf",NULL);
    char *contents=NULL,*error=NULL;
    gsize length;
    check(g_file_get_contents("docs/p1/samples/C.pdf",&contents,&length,NULL),"C fixture");
    check(g_file_set_contents(c,contents,length,NULL),"temporary C");
    g_free(contents);
    ReviewPlan *p=mu_analyze("docs/p1/samples/B-standard.pdf",c,&error);
    check(p && p->rows->len==3 && p->c_pages==2,"GUI analysis");
    for(guint i=0;i<p->rows->len;++i) {
        ReviewRow *r=&g_array_index(p->rows,ReviewRow,i);
        check(r->candidate==2 && !strcmp(r->status,"placed"),"exact page candidate");
        if(!strcmp(r->kind,"Text")) check(plan_decide(p,i,HELD,0,r->chosen_origin),"hold");
        if(!strcmp(r->kind,"Ink")) {
            fz_point position={r->source.x0+4,r->source.y0+2};
            check(!plan_decide(p,i,CONFIRMED,3,position),"invalid destination refused");
            check(plan_decide(p,i,CONFIRMED,1,position),"confirm manual move");
        }
    }
    check(mu_save_plan(p,out)==2,"partial save");
    char *log=g_strconcat(out,".review.tsv",NULL);
    check(g_file_get_contents(log,&contents,&length,NULL) &&
          strstr(contents,"user-held") && strstr(contents,"user-confirmed"),"saved decisions");
    g_free(contents);g_free(log);

    fz_context *ctx=fz_new_context(NULL,NULL,FZ_STORE_DEFAULT);
    check(ctx!=NULL,"MuPDF");
    fz_try(ctx) {
        pdf_document *doc=pdf_open_document(ctx,out);
        pdf_page *first=pdf_load_page(ctx,doc,0),*second=pdf_load_page(ctx,doc,1);
        pdf_annot *a=pdf_first_annot(ctx,first);
        check(a && pdf_annot_type(ctx,a)==PDF_ANNOT_INK && !pdf_next_annot(ctx,a),"manual page");
        fz_point pt=pdf_annot_ink_list_stroke_vertex(ctx,a,0,0);
        check(pt.x==64 && pt.y==68,"translated Ink geometry");
        a=pdf_first_annot(ctx,second);
        check(a && !strcmp(pdf_annot_contents(ctx,a),"Already in C"),"existing note");
        a=pdf_next_annot(ctx,a);
        check(a && pdf_annot_type(ctx,a)==PDF_ANNOT_HIGHLIGHT && !pdf_next_annot(ctx,a),"held note omitted");
        fz_drop_page(ctx,(fz_page *)first);fz_drop_page(ctx,(fz_page *)second);pdf_drop_document(ctx,doc);
    }
    fz_catch(ctx) check(0,fz_caught_message(ctx));
    fz_drop_context(ctx);
    check(mu_save_plan(p,out)==1,"no overwrite");
    char *other=g_build_filename(dir,"stale.pdf",NULL);
    check(g_file_get_contents("docs/p1/samples/A.pdf",&contents,&length,NULL) &&
          g_file_set_contents(c,contents,length,NULL),"replace test input");
    check(mu_save_plan(p,other)==1 && access(other,F_OK)!=0,"stale selection refused");
    g_free(contents);g_free(other);plan_free(p);g_free(c);g_free(out);
    if(access("samples/real/B-annotated.pdf",R_OK)==0 &&
       access("docs/p1/controlled/C-inserted.pdf",R_OK)==0)
        real_edit(dir);
    else
        puts("SKIP: private B/C fixtures absent; real Ink review regression not run");
    puts("PASS: GUI review model, candidate, hold, confirmed translation, safe save and reopen");
    return 0;
}
