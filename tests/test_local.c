#define _GNU_SOURCE
#include "session.h"
#include "mupdf_io.h"
#include "pdf_text.h"
#include <glib/gstdio.h>
#include <math.h>

enum { ORIGINAL, OTHER, MOVED, WRAPPED, DOUBLE, NUMBER, SIGN, WORD, ABSENT, DRAWING, DECOY, ONLY_MOVED };
static const char *names[]={"B","paragraph","moved","wrapped","repeated","number","sign","word","absent","drawing","decoy","only-moved"};
static const fz_point vertices[]={{50,77},{104,79},{157,77}};
static void line(fz_context *ctx,fz_buffer *ops,GString *expected,int x,int y,const char *s)
{
    /* Each expected string is drawn once in black using a standard Courier PDF font. */
    fz_append_printf(ctx,ops,"BT /F1 12 Tf 0 g %d %d Td (%s) Tj ET\n",x,y,s);
    for(;*s;s++) if(*s!=' ') g_string_append_c(expected,*s);
}
static void check_body(fz_context *ctx,const char *path,const char *expected)
{
    pdf_document *doc=pdf_open_document(ctx,path);
    pdf_page *p=pdf_load_page(ctx,doc,0);
    fz_stext_page *text=body_text(ctx,p);
    fz_pixmap *pix=fz_new_pixmap_from_page_contents(ctx,(fz_page *)p,fz_identity,fz_device_gray(ctx),0);
    GString *actual=g_string_new(NULL);
    for(fz_stext_block *b=text->first_block;b;b=b->next) {
        if(b->type!=FZ_STEXT_BLOCK_TEXT) continue;
        for(fz_stext_line *l=b->u.t.first_line;l;l=l->next) for(fz_stext_char *c=l->first_char;c;c=c->next) {
            if(g_unichar_isspace(c->c)) continue;
            g_string_append_unichar(actual,c->c);
            fz_irect r=fz_round_rect(fz_rect_from_quad(c->quad));gboolean black=FALSE;
            for(int y=r.y0;y<r.y1;y++) for(int x=r.x0;x<r.x1;x++) {
                g_assert_true(x>=0 && y>=0 && x<pix->w && y<pix->h);
                if(pix->samples[y*pix->stride+x]<160) black=TRUE;
            }
            g_assert_true(black);
        }
    }
    g_assert_cmpstr(actual->str,==,expected);
    g_string_free(actual,TRUE);fz_drop_pixmap(ctx,pix);fz_drop_stext_page(ctx,text);
    fz_drop_page(ctx,(fz_page *)p);pdf_drop_document(ctx,doc);
}
static void fixture(fz_context *ctx,const char *path,int variant)
{
    pdf_document *doc=pdf_create_document(ctx);
    pdf_obj *res=pdf_new_dict(ctx,doc,1);
    pdf_obj *fonts=pdf_dict_put_dict(ctx,res,PDF_NAME(Font),1);
    pdf_obj *font=pdf_new_dict(ctx,doc,3);
    pdf_dict_put_name(ctx,font,PDF_NAME(Type),"Font");
    pdf_dict_put_name(ctx,font,PDF_NAME(Subtype),"Type1");
    pdf_dict_put_name(ctx,font,PDF_NAME(BaseFont),"Courier");
    pdf_dict_puts_drop(ctx,fonts,"F1",font);
    fz_buffer *ops=fz_new_buffer(ctx,256);GString *expected=g_string_new(NULL);
    line(ctx,ops,expected,30,210,"Worked example: signed rates and units");
    line(ctx,ops,expected,30,188,"Read the measurement in context");
    gboolean moved=variant==MOVED || variant==ONLY_MOVED;
    int x=moved?88:50,y=moved?138:160;
    if(variant==WRAPPED) {
        line(ctx,ops,expected,x,y,"Rate -12");line(ctx,ops,expected,x,y-19,"points");
    } else if(variant!=ABSENT) {
        const char *s=(variant==NUMBER || variant==DECOY)?"Rate -13 points":variant==SIGN?"Rate +12 points":
                      variant==WORD?"Rate -12 months":"Rate -12 points";
        line(ctx,ops,expected,x,y,s);
        if(variant==DOUBLE) line(ctx,ops,expected,110,120,s);
    }
    line(ctx,ops,expected,30,80,"The next section reviews these observations");
    line(ctx,ops,expected,30,44,(variant==ORIGINAL || variant==ONLY_MOVED)?"Initial example is short":"Updated example is longer");
    if(variant==DECOY) line(ctx,ops,expected,85,20,"Rate -12 points");
    if(variant==DRAWING) fz_append_string(ctx,ops,"0 g 60 162 3 3 re f\n");
    pdf_obj *page=pdf_add_page(ctx,doc,fz_make_rect(0,0,420,240),0,res,ops);
    pdf_insert_page(ctx,doc,-1,page);pdf_drop_obj(ctx,page);pdf_drop_obj(ctx,res);fz_drop_buffer(ctx,ops);
    if(variant==ORIGINAL) {
        pdf_page *p=pdf_load_page(ctx,doc,0);pdf_annot *ink=pdf_create_annot(ctx,p,PDF_ANNOT_INK);
        int n=3;float rgb[]={0.8f,0.2f,0.3f};
        pdf_set_annot_ink_list(ctx,ink,1,&n,vertices);pdf_set_annot_border_width(ctx,ink,2);
        pdf_set_annot_color(ctx,ink,3,rgb);pdf_set_annot_opacity(ctx,ink,.5f);pdf_update_annot(ctx,ink);
        pdf_drop_annot(ctx,ink);fz_drop_page(ctx,(fz_page *)p);
    }
    pdf_save_document(ctx,doc,path,&pdf_default_write_options);pdf_drop_document(ctx,doc);
    check_body(ctx,path,expected->str);g_string_free(expected,TRUE);
}
static void verify(fz_context *ctx,const char *file,float dx,float dy)
{
    pdf_document *doc=pdf_open_document(ctx,file);pdf_page *p=pdf_load_page(ctx,doc,0);
    pdf_annot *a=pdf_first_annot(ctx,p);
    g_assert_true(a && !pdf_next_annot(ctx,a) && pdf_annot_type(ctx,a)==PDF_ANNOT_INK);
    g_assert_cmpfloat(pdf_annot_opacity(ctx,a),==,.5);g_assert_cmpfloat(pdf_annot_border_width(ctx,a),==,2);
    int nc;float color[4];pdf_annot_color(ctx,a,&nc,color);
    g_assert_true(nc==3 && fabsf(color[0]-.8f)<.001 && fabsf(color[1]-.2f)<.001 && fabsf(color[2]-.3f)<.001);
    g_assert_cmpint(pdf_annot_ink_list_count(ctx,a),==,1);
    g_assert_cmpint(pdf_annot_ink_list_stroke_count(ctx,a,0),==,3);
    for(int i=0;i<3;i++) {
        fz_point p=pdf_annot_ink_list_stroke_vertex(ctx,a,0,i);
        g_assert_cmpfloat_with_epsilon(p.x,vertices[i].x+dx,.001);
        g_assert_cmpfloat_with_epsilon(p.y,vertices[i].y+dy,.001);
    }
    fz_drop_page(ctx,(fz_page *)p);pdf_drop_document(ctx,doc);
}
static void trial(fz_context *ctx,const char *dir,const char *b,int k)
{
    char *c=g_strdup_printf("%s/C-%s.pdf",dir,names[k]),*out=g_strdup_printf("%s/result-%s.pdf",dir,names[k]);
    fixture(ctx,c,k);
    char *err=NULL;ReviewPlan *plan=mu_analyze(b,c,&err);g_assert_null(err);g_assert_nonnull(plan);
    ReviewRow *r=&g_array_index(plan->rows,ReviewRow,0);g_assert_cmpstr(r->kind,==,"Ink");
    gboolean automatic=k<=MOVED || k==ONLY_MOVED;
    const char *reason=automatic?"local-translation":k==WRAPPED?"local-reflow":k==DOUBLE?"local-multiple":
                       k==DRAWING?"local-region-changed":k==DECOY?"local-context-uncertain":"local-target-missing";
    g_print("%s: %s, %s\n",names[k],r->reason,r->reference);
    g_assert_cmpstr(r->reason,==,reason);g_assert_cmpstr(r->reference,==,"Rate -12 points");
    g_assert_cmpint(mu_save(b,c,out,NULL),==,automatic?0:2);
    if(automatic) {
        g_assert_cmpstr(r->status,==,"placed");verify(ctx,out,k==OTHER?0:38,k==OTHER?0:22);
    }
    else g_assert_false(g_file_test(out,G_FILE_TEST_EXISTS));
    if(k==DOUBLE || k==WRAPPED) {
        g_assert_cmpuint(r->choices->len,==,k==DOUBLE?2:1);
        if(k==DOUBLE) {
            LocalChoice last=g_array_index(r->choices,LocalChoice,1);
            g_assert_true(plan_decide(plan,0,CONFIRMED,last.page,last.origin));
            char *manual=g_build_filename(dir,"manual.pdf",NULL);
            g_assert_cmpint(mu_save_plan(plan,manual),==,0);verify(ctx,manual,60,40);g_free(manual);
        }
    }
    plan_free(plan);g_free(c);g_free(out);
}
static void nearby(fz_context *ctx,const char *dir,const char *b)
{
    char *under=g_build_filename(dir,"B-underline.pdf",NULL);
    char *c=g_build_filename(dir,"C-paragraph.pdf",NULL);
    pdf_document *doc=pdf_open_document(ctx,b);pdf_page *page=pdf_load_page(ctx,doc,0);
    pdf_annot *ink=pdf_first_annot(ctx,page);
    fz_point points[]={{50,94},{105,94},{157,94}};int n=3;
    pdf_set_annot_ink_list(ctx,ink,1,&n,points);pdf_update_annot(ctx,ink);
    fz_drop_page(ctx,(fz_page *)page);pdf_save_document(ctx,doc,under,&pdf_default_write_options);pdf_drop_document(ctx,doc);
    char *err=NULL;ReviewPlan *plan=mu_analyze(under,c,&err);g_assert_null(err);
    ReviewRow *r=&g_array_index(plan->rows,ReviewRow,0);
    g_assert_cmpstr(r->reason,==,"local-nearby-only");g_assert_cmpstr(r->status,==,"review");
    g_assert_cmpuint(r->choices->len,==,1);plan_free(plan);g_free(under);g_free(c);
}
int main(void)
{
    char dir[]="build/local-XXXXXX";g_assert_nonnull(g_mkdtemp(dir));
    char *b=g_build_filename(dir,"B.pdf",NULL);
    fz_context *ctx=fz_new_context(NULL,NULL,FZ_STORE_DEFAULT);g_assert_nonnull(ctx);
    fz_try(ctx) {
        fixture(ctx,b,ORIGINAL);
        for(int k=OTHER;k<=ONLY_MOVED;k++) trial(ctx,dir,b,k);
        nearby(ctx,dir,b);
    }
    fz_catch(ctx) g_error("%s",fz_caught_message(ctx));
    fz_drop_context(ctx);g_free(b);g_print("PASS: local Ink cases in %s\n",dir);return 0;
}
