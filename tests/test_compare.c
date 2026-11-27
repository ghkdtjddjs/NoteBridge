#define _GNU_SOURCE
#include "compare.h"
#include <unistd.h>
#include <glib/gstdio.h>

typedef struct { const char *text;int x; gboolean shape; } Spec;
static void fixture(fz_context *ctx,const char *path,const Spec *spec,int count)
{
    pdf_document *doc=pdf_open_document(ctx,"docs/p1/samples/B-standard.pdf");
    pdf_obj *res=pdf_keep_obj(ctx,pdf_dict_get_inheritable(ctx,pdf_lookup_page_obj(ctx,doc,0),PDF_NAME(Resources)));
    while(pdf_count_pages(ctx,doc)) pdf_delete_page(ctx,doc,0);
    for(int i=0;i<count;i++) {
        fz_buffer *ops=fz_new_buffer(ctx,128);
        fz_append_printf(ctx,ops,"BT /F1 12 Tf %d 100 Td (%s) Tj ET\n",spec[i].x,spec[i].text);
        if(spec[i].shape) fz_append_string(ctx,ops,"1 0 0 RG 5 5 m 25 15 l S\n");
        pdf_obj *page=pdf_add_page(ctx,doc,fz_make_rect(0,0,400,150),0,res,ops);
        pdf_insert_page(ctx,doc,-1,page);
        pdf_drop_obj(ctx,page);fz_drop_buffer(ctx,ops);
    }
    pdf_drop_obj(ctx,res);pdf_save_document(ctx,doc,path,&pdf_default_write_options);pdf_drop_document(ctx,doc);
}
static CompareRow *expect(Comparison *c,int old,int new,CompareKind kind)
{
    for(guint i=0;i<c->rows->len;i++) {
        CompareRow *r=g_ptr_array_index(c->rows,i);
        if(r->old_page==old && r->new_page==new) {
            g_assert_cmpint(r->kind,==,kind);g_assert_nonnull(r->reason);return r;
        }
    }
    g_error("missing row %d -> %d",old,new);
}
static char *digest(const char *path)
{
    char *bytes;gsize len;g_assert_true(g_file_get_contents(path,&bytes,&len,NULL));
    char *s=g_compute_checksum_for_data(G_CHECKSUM_SHA256,(guchar *)bytes,len);g_free(bytes);return s;
}
int main(void)
{
    char dir[]="build/compare-XXXXXX";g_assert_nonnull(g_mkdtemp(dir));
    char *a=g_build_filename(dir,"old.pdf",NULL),*b=g_build_filename(dir,"new.pdf",NULL);
    char *out=g_build_filename(dir,"comparison.tsv",NULL),*alias=g_build_filename(dir,"alias",NULL);
    const Spec old[]={{"Introduction",15,0},{"Water freezes at zero degrees",15,0},{"Layout",15,0},
        {"XYZXYZ",15,0},{"Echo",15,0},{"Echo",15,0},{"Figure",15,0}};
    const Spec new[]={{"77777",15,0},{"Layout",42,0},{"Introduction",15,0},{"Water freezes at two degrees",15,0},
        {"Echo",15,0},{"Echo",15,0},{"Figure",15,1}};
    fz_context *ctx=fz_new_context(NULL,NULL,FZ_STORE_DEFAULT);g_assert_nonnull(ctx);
    fz_try(ctx) {fixture(ctx,a,old,G_N_ELEMENTS(old));fixture(ctx,b,new,G_N_ELEMENTS(new));}
    fz_catch(ctx) g_error("%s",fz_caught_message(ctx));

    char *before_a=digest(a),*before_b=digest(b);
    GError *err=NULL;Comparison *c=compare_open(a,b,&err);g_assert_no_error(err);
    g_assert_cmpint(c->annotations[0]+c->annotations[1],==,0);
    g_assert_true(expect(c,1,3,SAME)->reordered);
    CompareRow *r=expect(c,2,4,TEXT_EDIT);
    g_assert_nonnull(strstr(r->excerpt[0],"zero"));g_assert_nonnull(strstr(r->excerpt[1],"two"));
    g_assert_false(fz_is_empty_rect(r->mark[0]));g_assert_false(fz_is_empty_rect(r->mark[1]));
    r=expect(c,3,2,LAYOUT_EDIT);g_assert_true(r->reordered);g_assert_cmpfloat(r->mark[0].x0,<,r->mark[1].x0);
    expect(c,4,0,REMOVED);g_assert_nonnull(strstr(compare_kind(REMOVED),"추정"));expect(c,0,1,ADDED);
    for(int i=5;i<=6;i++) for(int j=5;j<=6;j++) expect(c,i,j,CANDIDATE);
    r=expect(c,7,7,GRAPHIC_EDIT);g_assert_null(r->excerpt[0]);g_assert_false(fz_is_empty_rect(r->mark[1]));
    g_assert_cmpuint(c->rows->len,==,10);
    g_assert_true(compare_save(c,out,&err));g_assert_no_error(err);
    g_assert_cmpint(symlink(a+strlen(dir)+1,alias),==,0);
    const char *protected[]={a,b,alias,out};
    for(guint i=0;i<G_N_ELEMENTS(protected);i++) {
        g_assert_false(compare_save(c,protected[i],&err));g_assert_nonnull(err);g_clear_error(&err);
    }
    char *after_a=digest(a),*after_b=digest(b);
    g_assert_cmpstr(before_a,==,after_a);g_assert_cmpstr(before_b,==,after_b);
    compare_free(c);
    if(access("samples/real/B-annotated.pdf",R_OK)==0 &&
       access("docs/p1/controlled/C-inserted.pdf",R_OK)==0) {
        c=compare_open("samples/real/B-annotated.pdf","docs/p1/controlled/C-inserted.pdf",&err);g_assert_no_error(err);
        g_assert_cmpint(c->annotations[0],==,811);g_assert_cmpint(c->annotations[1],==,0);
        g_assert_cmpuint(c->rows->len,==,27);expect(c,0,1,ADDED);
        for(int i=1;i<=26;i++) g_assert_false(expect(c,i,i+1,SAME)->reordered);
        compare_free(c);
    } else {
        g_print("SKIP: private B/C fixtures absent; real F1 comparison not run\n");
    }
    char *tiny_a=g_build_filename(dir,"short-old.pdf",NULL),*tiny_b=g_build_filename(dir,"short-new.pdf",NULL);
    Spec single_a={"Q",10,0},single_b={"K",10,0};
    fz_try(ctx) {fixture(ctx,tiny_a,&single_a,1);fixture(ctx,tiny_b,&single_b,1);}
    fz_catch(ctx) g_error("%s",fz_caught_message(ctx));
    c=compare_open(tiny_a,tiny_b,&err);g_assert_no_error(err);
    g_assert_nonnull(strstr(expect(c,1,1,CANDIDATE)->reason,"위치"));
    g_assert_cmpuint(c->rows->len,==,1);
    compare_free(c);fz_drop_context(ctx);g_free(tiny_a);g_free(tiny_b);
    g_print("PASS: F1 annotations excluded, insertion/deletion, reorder, text, layout, graphic, repeated candidates, protected inputs; %s\n",dir);
    g_free(a);g_free(b);g_free(out);g_free(alias);g_free(before_a);g_free(before_b);g_free(after_a);g_free(after_b);
    return 0;
}
