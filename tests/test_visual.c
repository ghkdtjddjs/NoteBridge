#include "session.h"
#include <mupdf/pdf.h>
#include <glib/gstdio.h>
#include <string.h>

/* Draw directly in the source page content, underneath a separate Ink.
   The stroke crosses glyphs in the moving passage. */
static void mixed_source(fz_context *ctx,const char *path)
{
    pdf_document *doc=pdf_open_document(ctx,"docs/f2/local/B.pdf");
    pdf_obj *page=pdf_lookup_page_obj(ctx,doc,0);
    pdf_obj *contents=pdf_dict_get(ctx,page,PDF_NAME(Contents));
    fz_buffer *ops=pdf_load_stream(ctx,contents);
    fz_append_string(ctx,ops,"\nq 0 0 1 RG 2 w 48 161 m 105 165 l 160 163 l S Q\n");
    pdf_dict_put_drop(ctx,page,PDF_NAME(Contents),pdf_add_stream(ctx,doc,ops,NULL,0));
    fz_drop_buffer(ctx,ops);pdf_save_document(ctx,doc,path,&pdf_default_write_options);pdf_drop_document(ctx,doc);
}

static ReviewPlan *analyze(const char *b,const char *c,int notes,int body,int visual)
{
    char *error=NULL;ReviewPlan *plan=mu_analyze(b,c,&error);g_assert_null(error);g_assert_nonnull(plan);
    int n=0,t=0,v=0;
    for(guint i=0;i<plan->rows->len;i++) {
        ReviewRow *r=&g_array_index(plan->rows,ReviewRow,i);
        if(r->object) ++n;
        else if(!strcmp(r->kind,"Body")) {
            g_assert_cmpstr(r->status,==,"info");
            g_assert_false(plan_decide(plan,i,CONFIRMED,1,r->chosen_origin));++t;
        } else {g_assert_cmpstr(r->kind,==,"Visual");g_assert_cmpstr(r->status,==,"review");++v;}
    }
    g_assert_cmpint(n,==,notes);g_assert_cmpint(t,==,body);g_assert_cmpint(v,==,visual);
    return plan;
}
static void check_saved(fz_context *ctx,const char *path,gboolean adopted)
{
    pdf_document *doc=pdf_open_document(ctx,path);pdf_page *p=pdf_load_page(ctx,doc,0);
    int ink=0,stamp=0;
    for(pdf_annot *a=pdf_first_annot(ctx,p);a;a=pdf_next_annot(ctx,a)) {
        if(pdf_annot_type(ctx,a)==PDF_ANNOT_INK) {++ink;continue;}
        g_assert_cmpint(pdf_annot_type(ctx,a),==,PDF_ANNOT_STAMP);++stamp;
        fz_pixmap *pix=pdf_new_pixmap_from_annot(ctx,a,fz_identity,fz_device_rgb(ctx),NULL,0);
        int blue=0;
        for(int y=0;y<pix->h;y++) for(int x=0;x<pix->w;x++) {
            const unsigned char *rgb=pix->samples+y*pix->stride+x*pix->n;
            if(rgb[2]>rgb[0]+50 && rgb[2]>rgb[1]+50) ++blue;
        }
        g_assert_cmpint(blue,>,100);fz_drop_pixmap(ctx,pix);
    }
    g_assert_cmpint(ink,==,1);g_assert_cmpint(stamp,==,adopted?1:0);
    fz_drop_page(ctx,(fz_page *)p);pdf_drop_document(ctx,doc);
    char *report=g_strconcat(path,".review.tsv",NULL),*text=NULL;
    g_assert_true(g_file_get_contents(report,&text,NULL,NULL));
    g_assert_nonnull(strstr(text,adopted?"user-adopted-visual":"user-excluded-visual"));
    g_assert_nonnull(strstr(text,"info\t1\t0\t1\tBody"));g_free(text);g_free(report);
}
int main(void)
{
    char dir[]="build/visual-XXXXXX";g_assert_nonnull(g_mkdtemp(dir));
    char *mixed=g_build_filename(dir,"B-mixed.pdf",NULL),*clean=g_build_filename(dir,"B-clean.pdf",NULL);
    const char *b="docs/f2/local/B.pdf",*moved="docs/f2/local/C-only-moved.pdf";
    fz_context *ctx=fz_new_context(NULL,NULL,FZ_STORE_DEFAULT);g_assert_nonnull(ctx);
    fz_try(ctx) {
        mixed_source(ctx,mixed);
        pdf_document *doc=pdf_open_document(ctx,b);pdf_page *page=pdf_load_page(ctx,doc,0);
        pdf_delete_annot(ctx,page,pdf_first_annot(ctx,page));fz_drop_page(ctx,(fz_page *)page);
        pdf_save_document(ctx,doc,clean,&pdf_default_write_options);pdf_drop_document(ctx,doc);
        plan_free(analyze(clean,moved,0,1,0)); /* Pure text movement. */
        plan_free(analyze(b,clean,1,0,0)); /* Only a separate Ink appearance differs. */
        plan_free(analyze(b,moved,1,1,0));
        ReviewPlan *plan=analyze(mixed,"docs/f2/local/C-moved.pdf",1,1,1);
        guint visual=0;
        for(guint i=0;i<plan->rows->len;i++) {
            ReviewRow *r=&g_array_index(plan->rows,ReviewRow,i);
            if(r->object) g_assert_true(plan_decide(plan,i,CONFIRMED,1,r->chosen_origin));
            if(strcmp(r->kind,"Visual")) continue;
            visual=i;
            g_assert_cmpfloat(r->destination.x0-r->source.x0,==,38);
            g_assert_cmpfloat(r->destination.y0-r->source.y0,==,22);
            g_assert_true(fz_contains_rect(r->source,fz_make_rect(49,75,159,79)));
            g_assert_true(fz_contains_rect(fz_make_rect(46,72,162,81),r->source));
        }
        for(int adopt=0;adopt<=1;adopt++) {
            ReviewRow *r=&g_array_index(plan->rows,ReviewRow,visual);
            g_assert_true(plan_decide(plan,visual,adopt?CONFIRMED:EXCLUDED,1,r->chosen_origin));
            char *path=g_build_filename(dir,adopt?"adopted.pdf":"excluded.pdf",NULL);
            g_assert_cmpint(mu_save_plan(plan,path),==,0);
            g_assert_cmpint(plan->saved_visual,==,0);
            g_assert_cmpint(plan->saved_placed,==,adopt+1);check_saved(ctx,path,adopt);g_free(path);
        }
        plan_free(plan);
    }
    fz_catch(ctx) g_error("%s",fz_caught_message(ctx));
    fz_drop_context(ctx);g_free(mixed);g_free(clean);
    g_print("PASS: glyph movement, annotation isolation, overlapping flattened stroke, adoption/exclusion and reopened PDFs: %s\n",dir);
    return 0;
}
