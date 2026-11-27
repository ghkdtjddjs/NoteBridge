#include "study.h"
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib/gstdio.h>
#include <string.h>
#include <stdio.h>

static StudyNote *lookup(Study *s,int page,int object)
{
    for(guint i=0;i<s->notes->len;++i) {
        StudyNote *n=g_ptr_array_index(s->notes,i);
        if(n->page==page && n->object==object) return n;
    }
    g_error("missing note %d:%d",page,object);
}
static guint hits(Study *s,const char *query)
{
    char *key=study_fold(query);guint count=0;
    for(guint i=0;i<s->notes->len;++i) count+=study_matches(g_ptr_array_index(s->notes,i),key);
    g_free(key);return count;
}
static void verify_image(Study *s,StudyNote *n,const char *file)
{
    GError *error=NULL;
    GdkPixbuf *png=gdk_pixbuf_new_from_file(file,&error);g_assert_no_error(error);
    fz_context *ctx=s->ctx;pdf_page *page=pdf_load_page(ctx,s->doc,n->page-1);
    fz_matrix m=fz_scale(2,2);
    fz_pixmap *full=fz_new_pixmap_from_page(ctx,(fz_page *)page,m,fz_device_rgb(ctx),0);
    fz_rect bounds=fz_bound_page(ctx,(fz_page *)page);
    fz_irect r=fz_round_rect(fz_transform_rect(fz_intersect_rect(fz_expand_rect(n->rect,12),bounds),m));
    g_assert_cmpint(gdk_pixbuf_get_width(png),==,r.x1-r.x0);
    g_assert_cmpint(gdk_pixbuf_get_height(png),==,r.y1-r.y0);
    gboolean has_ink=FALSE;
    for(int y=0;y<r.y1-r.y0;++y) {
        const guchar *row=gdk_pixbuf_read_pixels(png)+y*gdk_pixbuf_get_rowstride(png);
        const unsigned char *src=full->samples+(y+r.y0-full->y)*full->stride+(r.x0-full->x)*3;
        g_assert_cmpmem(row,(r.x1-r.x0)*3,src,(r.x1-r.x0)*3);
        for(int x=0;x<r.x1-r.x0;++x) if(row[3*x]>row[3*x+1]+40) has_ink=TRUE;
    }
    if(n->object==355) g_assert_true(has_ink);
    fz_drop_pixmap(ctx,full);fz_drop_page(ctx,(fz_page *)page);g_object_unref(png);
}
static void verify_legacy_labels(Study **fixture,const char *work)
{
    GError *error=NULL;
    StudyNote *n=g_ptr_array_index((*fixture)->notes,0);
    int page=n->page,object=n->object;
    char *name=g_strdup_printf("%d-%d.ini",page,object);
    char *dir=g_build_filename(work,"notecarry","notes",(*fixture)->hash,NULL);
    char *path=g_build_filename(dir,name,NULL);
    const char *legacy="[note]\ntitle=기존 제목\ntags=LegacyTag\n";
    g_assert_cmpint(g_mkdir_with_parents(dir,0700),==,0);
    g_assert_true(g_file_set_contents(path,legacy,-1,&error));g_assert_no_error(error);
    study_free(*fixture);
    *fixture=study_open("docs/p1/samples/B-standard.pdf",&error);g_assert_no_error(error);
    g_assert_nonnull(*fixture);n=lookup(*fixture,page,object);
    g_assert_cmpstr(n->title,==,"기존 제목");g_assert_cmpstr(n->tags,==,"LegacyTag");
    g_assert_true(study_label(*fixture,n,"새 제목","NewTag",&error));g_assert_no_error(error);
    study_free(*fixture);
    *fixture=study_open("docs/p1/samples/B-standard.pdf",&error);g_assert_no_error(error);
    g_assert_nonnull(*fixture);n=lookup(*fixture,page,object);
    g_assert_cmpstr(n->title,==,"새 제목");g_assert_cmpstr(n->tags,==,"NewTag");
    char *bytes=NULL;
    g_assert_true(g_file_get_contents(path,&bytes,NULL,&error));g_assert_no_error(error);
    g_assert_cmpstr(bytes,==,legacy);
    g_free(bytes);g_free(path);g_free(dir);g_free(name);
    puts("PASS: legacy labels readable, new labels take priority, legacy data preserved");
}
int main(void)
{
    char *work=g_canonicalize_filename("build/f3-test-XXXXXX",NULL);
    g_assert_nonnull(g_mkdtemp(work));g_setenv("XDG_DATA_HOME",work,TRUE);
    GError *error=NULL;
    const char *real="samples/real/B-annotated.pdf";
    Study *fixture=study_open("docs/p1/samples/B-standard.pdf",&error);g_assert_no_error(error);
    g_assert_cmpuint(hits(fixture,"REVIEW THIS"),==,1);
    g_assert_cmpuint(hits(fixture,"Lecture one"),==,1);
    verify_legacy_labels(&fixture,work);
    if(!g_file_test(real,G_FILE_TEST_IS_REGULAR)) {
        study_free(fixture);g_free(work);
        puts("PASS: synthetic F3 memo/body search");
        puts("SKIP: private B absent; real F3 search/export regression not run");
        return 0;
    }
    Study *s=study_open(real,&error);g_assert_no_error(error);
    char *digest=g_strdup(s->hash);
    g_assert_cmpuint(hits(s,""),==,811);
    g_assert_cmpuint(hits(s,"멀티프로세싱"),>,0);g_assert_cmpuint(hits(s,"MULTIprocessing"),>,0);
    g_assert_cmpuint(hits(s,"unlikely-검색어-8765"),==,0);
    StudyNote *blank=lookup(s,3,355);
    g_assert_cmpstr(blank->memo,==,"");g_assert_cmpstr(blank->context,==,"");
    g_assert_true(study_label(s,blank,"복습 [첫째]","ExamTag",&error));g_assert_no_error(error);
    study_free(s);s=study_open(real,&error);g_assert_no_error(error);
    char *decomposed=g_utf8_normalize("복습",-1,G_NORMALIZE_NFD);
    g_assert_cmpuint(hits(s,decomposed),==,1);g_free(decomposed);
    g_assert_cmpuint(hits(s,"examTAG"),==,1);
    blank=lookup(s,3,355);StudyNote *ref=lookup(s,3,340);
    char *dest=g_build_filename(work,"export",NULL);
    g_assert_false(study_export(s,dest,&error));g_clear_error(&error);
    blank->selected=ref->selected=TRUE;
    g_assert_true(study_export(s,dest,&error));g_assert_no_error(error);
    char *moved=g_build_filename(work,"relocated",NULL);
    g_assert_cmpint(g_rename(dest,moved),==,0);
    char *index=g_build_filename(moved,"review.md",NULL),*md=NULL;
    g_assert_true(g_file_get_contents(index,&md,NULL,&error));g_assert_no_error(error);
    const char *expected[]={"B-annotated.pdf",digest,"PDF 3쪽","복습 \\[첫째\\]","태그: ExamTag","메모: 없음",
        "주변 참고 본문: 없음","멀티프로세싱","미확인 (B 단독)",NULL};
    for(int i=0;expected[i];++i) g_assert_nonnull(strstr(md,expected[i]));
    StudyNote *exported[]={ref,blank};
    for(int i=0;i<2;++i) {
        char *name=g_strdup_printf("p3-obj%d.png",exported[i]->object);
        char *link=g_strdup_printf("](%s)",name);g_assert_nonnull(strstr(md,link));
        char *path=g_build_filename(moved,name,NULL);verify_image(s,exported[i],path);
        g_free(path);g_free(name);g_free(link);
    }
    GDir *dir=g_dir_open(moved,0,&error);g_assert_no_error(error);
    guint files=0;while(g_dir_read_name(dir)) ++files;g_dir_close(dir);
    g_assert_cmpuint(files,==,3);g_assert_false(study_export(s,moved,&error));g_clear_error(&error);
    /* Use a real F2 engine report and reject the same report for a different B. */
    char *pdf=g_build_filename(work,"result.pdf",NULL);
    char *args[]={"build/notebridge","roundtrip","docs/p1/samples/B-standard.pdf","docs/p1/samples/C.pdf",pdf,NULL};
    int status;g_assert_true(g_spawn_sync(NULL,args,NULL,0,NULL,NULL,NULL,NULL,&status,&error));g_assert_no_error(error);
    g_assert_true(g_spawn_check_wait_status(status,&error));g_assert_no_error(error);
    char *report=g_strconcat(pdf,".review.tsv",NULL);
    g_assert_true(study_report(fixture,report,&error));g_assert_no_error(error);
    g_assert_nonnull(strstr(lookup(fixture,1,7)->status,"이전됨"));
    g_assert_false(study_report(s,report,&error));g_clear_error(&error);
    g_assert_nonnull(strstr(blank->status,"B 단독"));
    study_free(s);study_free(fixture);
    char *bytes;gsize len;
    g_assert_true(g_file_get_contents(real,&bytes,&len,&error));g_assert_no_error(error);
    char *after=g_compute_checksum_for_data(G_CHECKSUM_SHA256,(guchar *)bytes,len);
    g_assert_cmpstr(after,==,digest);
    printf("F3 PASS · 811 Ink · 한영 검색, 빈 결과, 텍스트 없는 Ink, 제목·태그 복원, 선택 2개 PNG 픽셀·상대 링크, TSV, 원본 SHA-256\n");
    g_free(after);g_free(bytes);g_free(report);g_free(pdf);g_free(index);g_free(md);
    g_free(dest);g_free(moved);g_free(work);g_free(digest);return 0;
}
