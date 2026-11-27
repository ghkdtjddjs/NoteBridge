#include "background.h"
#include <errno.h>

void job_free(Job *j)
{
    g_free(j->b);g_free(j->c);g_free(j->out);g_free(j->error);
    plan_free(j->plan);compare_free(j->comparison);g_free(j);
}

static void run_job(void *data)
{
    Job *j=data;
    if(j->compare) {
        GError *error=NULL;
        j->comparison=compare_open(j->b,j->c,&error);
        if(error) {j->error=g_strdup(error->message);g_error_free(error);}
    } else if(j->out) {
        j->save_result=mu_save_plan(j->plan,j->out);
    } else {
        j->plan=mu_analyze(j->b,j->c,&j->error);
    }
}

int background_start(Background *bg,Job *j)
{
    if(bg->job) return EBUSY;
    int rc=work_start(&j->work,++bg->generation,run_job,j);
    if(!rc) bg->job=j;
    return rc;
}

void background_cancel(Background *bg)
{
    Job *j=bg->job;
    if(j && work_cancel(&j->work) && !j->out) ++bg->generation;
}

Job *background_finish(Background *bg)
{
    Job *j=bg->job;
    work_join(&j->work);
    bg->job=NULL;
    if(!work_current(&j->work,bg->generation)) {
        job_free(j);
        return NULL;
    }
    return j;
}

void background_close(Background *bg)
{
    if(bg->poll) {g_source_remove(bg->poll);bg->poll=0;}
    if(bg->job) {
        background_cancel(bg);
        Job *j=background_finish(bg);
        if(j) job_free(j);
    }
}
