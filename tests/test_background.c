#include "background.h"
#include <errno.h>
#include <glib/gstdio.h>

/* Link-time test probes stop the real worker at a published checkpoint. */
static GMutex mutex;
static GCond cond;
static const char *stop_at;
static gboolean reached,released;

static void arm(const char *stage)
{
    g_mutex_lock(&mutex);
    stop_at=stage;
    reached=released=FALSE;
    g_mutex_unlock(&mutex);
}

static void pause_at(const char *stage)
{
    g_mutex_lock(&mutex);
    if(!g_strcmp0(stage,stop_at)) {
        reached=TRUE;
        g_cond_signal(&cond);
        while(!released) g_cond_wait(&cond,&mutex);
    }
    g_mutex_unlock(&mutex);
}

static void await_checkpoint(void)
{
    gint64 deadline=g_get_monotonic_time()+30*G_TIME_SPAN_SECOND;
    g_mutex_lock(&mutex);
    while(!reached) g_assert_true(g_cond_wait_until(&cond,&mutex,deadline));
    g_mutex_unlock(&mutex);
}

static void release(void)
{
    g_mutex_lock(&mutex);
    stop_at=NULL;
    released=TRUE;
    g_cond_signal(&cond);
    g_mutex_unlock(&mutex);
}

void __real_work_progress(fz_context *,const char *,int,int);
void __wrap_work_progress(fz_context *ctx,const char *stage,int done,int total)
{
    __real_work_progress(ctx,stage,done,total);
    pause_at(stage);
}

void __real_work_commit(fz_context *);
void __wrap_work_commit(fz_context *ctx)
{
    pause_at("before commit");
    __real_work_commit(ctx);
    pause_at("after commit");
}

/* Let the closing thread exercise the production cancel -> join sequence
   while the worker is known to be inside analysis. */
static gboolean release_on_cancel;
gboolean __real_work_cancel(Work *);
gboolean __wrap_work_cancel(Work *w)
{
    gboolean accepted=__real_work_cancel(w);
    if(release_on_cancel) release();
    return accepted;
}

static gboolean heartbeat(gpointer data)
{
    *(gboolean *)data=TRUE;
    return G_SOURCE_REMOVE;
}

static Job *analyze(Background *bg,gboolean compare,const char *b)
{
    Job *j=g_new0(Job,1);
    j->compare=compare;
    j->b=g_strdup(b);
    j->c=g_strdup("docs/f2/local/C-moved.pdf");
    g_assert_cmpint(background_start(bg,j),==,0);
    return j;
}

static void cancel_and_retry(Background *bg,gboolean compare)
{
    const char *b="docs/f2/visual/B-mixed.pdf";
    const char *stage=compare?"페이지 대응":"시각 후보 분석";
    arm(stage);
    Job *j=analyze(bg,compare,b);
    await_checkpoint();
    WorkStatus s=work_status(&j->work);
    g_assert_cmpstr(s.stage,==,stage);
    g_assert_cmpint(s.total,>,s.done);
    gboolean dispatched=FALSE;
    g_idle_add(heartbeat,&dispatched);
    while(!dispatched) g_main_context_iteration(NULL,TRUE);
    Job duplicate={0};
    g_assert_cmpint(background_start(bg,&duplicate),==,EBUSY);
    background_cancel(bg);
    g_assert_true(work_status(&j->work).cancel_requested);
    release();
    g_assert_null(background_finish(bg));

    /* Inspect the engine abort itself, independently of stale-result filtering. */
    arm(stage);
    j=analyze(bg,compare,b);
    await_checkpoint();
    g_assert_true(work_cancel(&j->work));
    release();
    j=background_finish(bg);
    g_assert_cmpstr(j->error,==,"작업을 취소했습니다.");
    g_assert_null(j->comparison);
    g_assert_null(j->plan);
    job_free(j);

    analyze(bg,compare,b);
    j=background_finish(bg);
    g_assert_nonnull(j);
    g_assert_null(j->error);
    if(compare) g_assert_cmpuint(j->comparison->rows->len,>,0);
    else g_assert_cmpuint(j->plan->rows->len,>,0);
    job_free(j);
}

static void save_race(Background *bg)
{
    char *dir=g_dir_make_tmp("notebridge-work-XXXXXX",NULL);
    g_assert_nonnull(dir);
    char *path=g_build_filename(dir,"result.pdf",NULL);
    char *report=g_strconcat(path,".review.tsv",NULL);
    char *error=NULL;
    ReviewPlan *plan=mu_analyze("docs/p1/samples/B-standard.pdf","docs/p1/samples/C.pdf",&error);
    g_assert_null(error);
    for(int after=0;after<=1;++after) {
        Job *j=g_new0(Job,1);
        j->out=g_strdup(path);
        j->plan=plan;
        arm(after?"after commit":"before commit");
        g_assert_cmpint(background_start(bg,j),==,0);
        await_checkpoint();
        background_cancel(bg);
        WorkStatus s=work_status(&j->work);
        g_assert_cmpint(s.cancel_requested,==,!after);
        release();
        j=background_finish(bg);
        g_assert_cmpint(j->save_result,==,after?0:1);
        g_assert_cmpint(g_file_test(path,G_FILE_TEST_EXISTS),==,after);
        g_assert_cmpint(g_file_test(report,G_FILE_TEST_EXISTS),==,after);
        plan=g_steal_pointer(&j->plan);
        if(after) {
            g_assert_true(plan->saved_pdf);
            g_assert_cmpint(plan->saved_placed,==,3);
            g_assert_cmpint(g_unlink(path),==,0);
            g_assert_cmpint(g_unlink(report),==,0);
        } else g_assert_cmpstr(plan->last_error,==,"작업을 취소했습니다.");
        GDir *entries=g_dir_open(dir,0,NULL);
        g_assert_nonnull(entries);
        g_assert_null(g_dir_read_name(entries));
        g_dir_close(entries);
        job_free(j);
    }
    plan_free(plan);
    g_assert_cmpint(g_rmdir(dir),==,0);
    g_free(report);g_free(path);g_free(dir);
}

static gboolean unexpected_delivery(gpointer unused)
{
    (void)unused;
    g_assert_not_reached();
    return G_SOURCE_REMOVE;
}

int main(void)
{
    Background bg={0};
    cancel_and_retry(&bg,TRUE);
    cancel_and_retry(&bg,FALSE);
    analyze(&bg,FALSE,"docs/f2/visual/B-mixed.pdf");
    ++bg.generation; /* successful old result delivered after invalidation */
    g_assert_null(background_finish(&bg));
    analyze(&bg,TRUE,"/missing/notebridge.pdf");
    Job *j=background_finish(&bg);
    g_assert_nonnull(j->error);
    g_assert_null(j->comparison);
    job_free(j);
    save_race(&bg);
    arm("시각 후보 분석");
    analyze(&bg,FALSE,"docs/f2/visual/B-mixed.pdf");
    await_checkpoint();
    release_on_cancel=TRUE;
    bg.poll=g_idle_add(unexpected_delivery,NULL);
    background_close(&bg);
    g_assert_null(bg.job);
    g_assert_cmpuint(bg.poll,==,0);
    g_main_context_iteration(NULL,FALSE);
    g_print("PASS: pthread F1/F2 cancel, retry, stale result, error, save commit race, shutdown\n");
    return 0;
}
