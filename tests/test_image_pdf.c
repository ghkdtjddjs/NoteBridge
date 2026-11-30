#include "compare.h"
#include "session.h"
#include "mupdf_io.h"
#include <math.h>
#include <string.h>
#include <glib/gstdio.h>

static void make_pair(fz_context *ctx,const char *old_path,const char *new_path,int duplicate)
{
    pdf_document *doc=pdf_open_document(ctx,"docs/p1/samples/B-standard.pdf");
    pdf_obj *res=pdf_keep_obj(ctx,pdf_dict_get_inheritable(ctx,pdf_lookup_page_obj(ctx,doc,0),PDF_NAME(Resources)));
    while(pdf_count_pages(ctx,doc)) pdf_delete_page(ctx,doc,0);
    const char *text[]={"Welcome to the opening lecture","An unrelated inserted page",
                        "Second inserted explanation","Clone the repository and install packages"};
    for(int k=0;k<4+duplicate;k++) {
        int i=MIN(k,3);
        fz_buffer *ops=fz_new_buffer(ctx,256);
        fz_append_printf(ctx,ops,"BT /F1 15 Tf 20 260 Td (%s) Tj ET\n",text[i]);
        for(int j=0;j<=i;j++) fz_append_printf(ctx,ops,
            "0 0 .6 rg %d %d %d %d re f\n",30+55*j,40+19*i,25+10*i,25+30*j);
        pdf_obj *page=pdf_add_page(ctx,doc,fz_make_rect(0,0,400,300),0,res,ops);
        pdf_insert_page(ctx,doc,-1,page);pdf_drop_obj(ctx,page);fz_drop_buffer(ctx,ops);
    }
    pdf_drop_obj(ctx,res);pdf_save_document(ctx,doc,new_path,&pdf_default_write_options);
    pdf_document *old=pdf_create_document(ctx);
    for(int i=0;i<2;i++) {
        pdf_page *page=pdf_load_page(ctx,doc,i?3:0);
        fz_pixmap *pix=fz_new_pixmap_from_page_contents(ctx,(fz_page *)page,fz_identity,fz_device_rgb(ctx),0);
        /* Flatten a red stroke into the source image, without PDF annotations. */
        if(i) for(int y=185;y<189;y++) for(int x=70;x<135;x++) {
            unsigned char *p=pix->samples+y*pix->stride+x*3;p[0]=220;p[1]=20;p[2]=20;
        }
        /* A second stroke on clear paper is eligible for default inclusion;
           the first overlaps the blue figure and must stay in review. */
        if(i) for(int y=230;y<233;y++) for(int x=260;x<297;x++) {
            unsigned char *p=pix->samples+y*pix->stride+x*3;p[0]=215;p[1]=20;p[2]=20;
        }
        fz_image *image=fz_new_image_from_pixmap(ctx,pix,NULL);
        pdf_obj *resources=pdf_new_dict(ctx,old,1),*images=pdf_new_dict(ctx,old,1);
        pdf_dict_puts_drop(ctx,images,"Im0",pdf_add_image(ctx,old,image));
        pdf_dict_puts_drop(ctx,resources,"XObject",images);
        fz_buffer *ops=fz_new_buffer(ctx,128);
        fz_append_string(ctx,ops,"q 800 0 0 600 50 0 cm /Im0 Do Q\n");
        pdf_obj *p=pdf_add_page(ctx,old,fz_make_rect(0,0,900,600),0,resources,ops);
        pdf_insert_page(ctx,old,-1,p);pdf_drop_obj(ctx,p);fz_drop_buffer(ctx,ops);
        pdf_drop_obj(ctx,resources);fz_drop_image(ctx,image);fz_drop_pixmap(ctx,pix);
        fz_drop_page(ctx,(fz_page *)page);
    }
    pdf_save_document(ctx,old,old_path,&pdf_default_write_options);
    pdf_drop_document(ctx,old);pdf_drop_document(ctx,doc);
}
static CompareRow *pair(Comparison *c,int old,int new)
{
    for(guint i=0;i<c->rows->len;i++) {
        CompareRow *r=g_ptr_array_index(c->rows,i);
        if(r->old_page==old && r->new_page==new && r->kind!=CANDIDATE) return r;
    }
    g_error("no confirmed image correspondence %d -> %d",old,new);
    return NULL;
}
int main(int argc,char **argv)
{
    char dir[]="build/image-pdf-XXXXXX";g_assert_nonnull(g_mkdtemp(dir));
    char *old=g_build_filename(dir,"old.pdf",NULL),*new=g_build_filename(dir,"new.pdf",NULL);
    char *out=g_build_filename(dir,"adopted.pdf",NULL);
    fz_context *ctx=fz_new_context(NULL,NULL,FZ_STORE_DEFAULT);g_assert_nonnull(ctx);
    fz_try(ctx) {make_pair(ctx,old,new,0);}
    fz_catch(ctx) g_error("%s",fz_caught_message(ctx));
    GError *error=NULL;Comparison *comparison=compare_open(old,new,&error);g_assert_no_error(error);
    pair(comparison,1,1);CompareRow *match=pair(comparison,2,4);
    g_assert_true(match->image_matched);g_assert_cmpfloat(match->image_score,>=,.92);
    g_assert_cmpfloat(fabsf(match->image_transform.a-.5f),<,.001f);
    g_assert_cmpfloat(fabsf(match->image_transform.e+25),<,1);
    compare_free(comparison);
    char *problem=NULL;ReviewPlan *plan=mu_analyze(old,new,&problem);
    g_assert_null(problem);g_assert_nonnull(plan);
    int recommended=-1,overlap=-1;fz_var(recommended);fz_var(overlap);
    for(guint i=0;i<plan->rows->len;i++) {
        ReviewRow *r=&g_array_index(plan->rows,ReviewRow,i);
        if(r->page!=2 || strcmp(r->kind,"Visual")) continue;
        if(fz_contains_rect(r->source,fz_make_rect(575,461,625,463))) recommended=i;
        if(fz_contains_rect(r->source,fz_make_rect(196,373,310,375))) overlap=i;
    }
    g_assert_cmpint(recommended,>=,0);g_assert_cmpint(overlap,>=,0);
    ReviewRow *pen=&g_array_index(plan->rows,ReviewRow,recommended);
    g_test_message("Margin stroke [%.0f %.0f %.0f %.0f] %s",pen->source.x0,pen->source.y0,pen->source.x1,pen->source.y1,pen->memo);
    g_assert_cmpint(pen->decision,==,RECOMMENDED);
    g_assert_true(review_needs_attention(&g_array_index(plan->rows,ReviewRow,overlap)));
    char *auto_pdf=g_build_filename(dir,"recommended.pdf",NULL);
    g_assert_cmpint(mu_save_plan(plan,auto_pdf),==,2);
    char *clean_pdf=g_build_filename(dir,"recommended-clean.pdf",NULL);
    plan->embed_visuals=TRUE;
    g_assert_cmpint(mu_save_plan(plan,clean_pdf),==,2);
    fz_try(ctx) {
        pdf_document *preview=pdf_open_document(ctx,new),*saved=pdf_open_document(ctx,auto_pdf);
        review_preview_page(ctx,plan,preview,4);
        pdf_page *left=pdf_load_page(ctx,preview,3),*right=pdf_load_page(ctx,saved,3);
        fz_pixmap *a=fz_new_pixmap_from_page(ctx,(fz_page *)left,fz_identity,fz_device_rgb(ctx),0);
        fz_pixmap *b=fz_new_pixmap_from_page(ctx,(fz_page *)right,fz_identity,fz_device_rgb(ctx),0);
        unsigned char expected[16],actual[16];fz_md5_pixmap(ctx,a,expected);fz_md5_pixmap(ctx,b,actual);
        g_assert_cmpmem(expected,16,actual,16);
        pdf_document *clean=pdf_open_document(ctx,clean_pdf);
        pdf_page *clean_page=pdf_load_page(ctx,clean,3);
        g_assert_null(pdf_first_annot(ctx,clean_page));
        fz_pixmap *flat=fz_new_pixmap_from_page(ctx,(fz_page *)clean_page,fz_identity,fz_device_rgb(ctx),0);
        fz_md5_pixmap(ctx,flat,actual);g_assert_cmpmem(expected,16,actual,16);
        fz_drop_pixmap(ctx,flat);fz_drop_page(ctx,(fz_page *)clean_page);pdf_drop_document(ctx,clean);
        g_assert_nonnull(pdf_first_annot(ctx,right));
        g_assert_null(pdf_next_annot(ctx,pdf_first_annot(ctx,right)));
        fz_drop_pixmap(ctx,a);fz_drop_pixmap(ctx,b);fz_drop_page(ctx,(fz_page *)left);
        fz_drop_page(ctx,(fz_page *)right);pdf_drop_document(ctx,preview);pdf_drop_document(ctx,saved);
    }
    fz_catch(ctx) g_error("%s",fz_caught_message(ctx));
    g_free(auto_pdf);g_free(clean_pdf);plan->embed_visuals=FALSE;
    review_include_page(plan,4);
    g_assert_true(review_included(&g_array_index(plan->rows,ReviewRow,overlap)));
    review_exclude_page_visuals(plan,4);
    for(guint i=0;i<plan->rows->len;i++) {
        ReviewRow *r=&g_array_index(plan->rows,ReviewRow,i);
        if(review_target(r)==4 && !strcmp(r->kind,"Visual")) g_assert_cmpint(r->decision,==,EXCLUDED);
    }
    review_include_page(plan,4);
    g_assert_true(review_set_included(plan,recommended,FALSE));
    g_assert_false(review_included(&g_array_index(plan->rows,ReviewRow,recommended)));
    gboolean found=FALSE;
    for(guint i=0;i<plan->rows->len;i++) {
        ReviewRow *r=&g_array_index(plan->rows,ReviewRow,i);
        if(strcmp(r->kind,"Visual")) continue;
        if(r->page==2) g_assert_cmpint(r->candidate,==,4);
        g_assert_cmpstr(r->reason,==,"image-aligned-residual");
        if(found || r->page!=2 || !fz_contains_rect(r->source,fz_make_rect(196,373,310,375))) {
            g_assert_true(plan_decide(plan,i,EXCLUDED,r->candidate,r->chosen_origin));continue;
        }
        g_assert_cmpfloat(fabsf((r->destination.x1-r->destination.x0)/
                             (r->source.x1-r->source.x0)-.5f),<,.001f);
        g_assert_true(plan_decide(plan,i,CONFIRMED,4,r->chosen_origin));found=TRUE;
    }
    g_assert_true(found);g_assert_cmpint(mu_save_plan(plan,out),==,0);plan_free(plan);
    fz_try(ctx) {
        pdf_document *saved=pdf_open_document(ctx,out);pdf_page *p=pdf_load_page(ctx,saved,3);
        pdf_annot *a=pdf_first_annot(ctx,p);g_assert_nonnull(a);
        g_assert_cmpint(pdf_annot_type(ctx,a),==,PDF_ANNOT_STAMP);
        fz_rect rect=pdf_bound_annot(ctx,a);
        g_assert_cmpfloat(rect.x1-rect.x0,<,80);g_assert_cmpfloat(rect.x1-rect.x0,>,55);
        g_assert_null(pdf_next_annot(ctx,a));
        fz_drop_page(ctx,(fz_page *)p);pdf_drop_document(ctx,saved);
    }
    fz_catch(ctx) g_error("%s",fz_caught_message(ctx));
    g_print("PASS: raster/vector mapping 2 -> 4, print margins, 0.5 scale, flattened stroke and resized saved Stamp; %s\n",dir);
    char *dup_old=g_build_filename(dir,"duplicate-old.pdf",NULL),*dup_new=g_build_filename(dir,"duplicate-new.pdf",NULL);
    fz_try(ctx) {make_pair(ctx,dup_old,dup_new,1);}
    fz_catch(ctx) g_error("%s",fz_caught_message(ctx));
    comparison=compare_open(dup_old,dup_new,&error);g_assert_no_error(error);int ties=0;
    for(guint i=0;i<comparison->rows->len;i++) {
        CompareRow *r=g_ptr_array_index(comparison->rows,i);
        if(r->old_page!=2) continue;
        g_assert_cmpint(r->kind,==,CANDIDATE);
        g_assert_true(r->new_page==4 || r->new_page==5);++ties;
    }
    g_assert_cmpint(ties,==,2);compare_free(comparison);g_free(dup_old);g_free(dup_new);
    g_print("PASS: duplicate image destinations remain ambiguous\n");
    if(argc==3) {
        comparison=compare_open(argv[1],argv[2],&error);g_assert_no_error(error);
        g_assert_true(pair(comparison,2,4)->image_matched);
        for(int i=1;i<=14;i++) pair(comparison,i,i==1?1:i+2);
        compare_free(comparison);plan=mu_analyze(argv[1],argv[2],&problem);
        g_assert_null(problem);g_assert_nonnull(plan);int visual=0,second_visual=0;
        for(guint i=0;i<plan->rows->len;i++) {
            ReviewRow *r=&g_array_index(plan->rows,ReviewRow,i);
            if(r->page==2) g_assert_cmpint(r->candidate,==,4);
            if(!strcmp(r->kind,"Visual")) {++visual;if(r->page==2) ++second_visual;}
        }
        int selected=0;gboolean *groups=g_new0(gboolean,plan->c_pages+1);int page_count=0;
        for(guint i=0;i<plan->rows->len;i++) {
            ReviewRow *r=&g_array_index(plan->rows,ReviewRow,i);
            int target=review_target(r);
            if(target>0 && !groups[target]) {groups[target]=TRUE;++page_count;}
            if(r->decision==RECOMMENDED) ++selected;
        }
        char *demo_out=g_build_filename(dir,"demo-recommended.pdf",NULL);
        int result=mu_save_plan(plan,demo_out);
        g_assert_true(result==0 || result==2);g_assert_true(plan->saved_pdf);
        g_assert_cmpint(plan->saved_placed,==,selected);
        gboolean *before=g_new(gboolean,plan->rows->len);
        for(guint i=0;i<plan->rows->len;i++) before[i]=review_included(&g_array_index(plan->rows,ReviewRow,i));
        review_exclude_page_visuals(plan,15);
        int excluded_on_page=0;
        for(guint i=0;i<plan->rows->len;i++) {
            ReviewRow *r=&g_array_index(plan->rows,ReviewRow,i);
            if(review_target(r)==15 && !strcmp(r->kind,"Visual")) {
                g_assert_cmpint(r->decision,==,EXCLUDED);g_assert_false(review_needs_attention(r));++excluded_on_page;
            } else g_assert_cmpint(review_included(r),==,before[i]);
        }
        g_assert_cmpint(excluded_on_page,>,0);g_free(before);
        g_print("Demo: %d page groups, %d initially included, %d pending; %s\n",page_count,selected,plan->saved_visual,demo_out);
        g_free(demo_out);g_free(groups);
        g_assert_cmpint(second_visual,>,0);plan_free(plan);
        g_print("PASS: private Demo-A/B all 14 mappings and F2 target pages; %d visual candidates\n",visual);
    }
    fz_drop_context(ctx);g_free(old);g_free(new);g_free(out);return 0;
}
