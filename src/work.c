#include "work.h"

static _Thread_local Work *current;

static void *worker(void *data)
{
    Work *w=data;
    current=w;
    w->run(w->data);
    pthread_mutex_lock(&w->lock);
    w->status.finished=TRUE;
    pthread_mutex_unlock(&w->lock);
    current=NULL;
    return NULL;
}

int work_start(Work *w,guint64 generation,void (*run)(void *),void *data)
{
    w->generation=generation;
    w->run=run;
    w->data=data;
    w->status=(WorkStatus){.stage="작업 시작"};
    int rc=pthread_mutex_init(&w->lock,NULL);
    if(rc) return rc;
    rc=pthread_create(&w->thread,NULL,worker,w);
    if(rc) pthread_mutex_destroy(&w->lock);
    return rc;
}

WorkStatus work_status(Work *w)
{
    pthread_mutex_lock(&w->lock);
    WorkStatus status=w->status;
    pthread_mutex_unlock(&w->lock);
    return status;
}

gboolean work_cancel(Work *w)
{
    pthread_mutex_lock(&w->lock);
    gboolean accepted=!w->status.committing;
    if(accepted) w->status.cancel_requested=TRUE;
    pthread_mutex_unlock(&w->lock);
    return accepted;
}

void work_join(Work *w)
{
    pthread_join(w->thread,NULL);
    pthread_mutex_destroy(&w->lock);
}

gboolean work_current(const Work *w,guint64 generation)
{
    return w->generation==generation;
}

static void checkpoint(fz_context *ctx,const char *stage,int done,int total,gboolean commit)
{
    Work *w=current;
    if(!w) return;
    pthread_mutex_lock(&w->lock);
    gboolean cancel=w->status.cancel_requested;
    if(stage) {
        w->status.stage=stage;
        w->status.done=done;
        w->status.total=total;
    }
    if(commit && !cancel) w->status.committing=TRUE;
    pthread_mutex_unlock(&w->lock);
    if(cancel) fz_throw(ctx,FZ_ERROR_ABORT,"작업을 취소했습니다.");
}

void work_progress(fz_context *ctx,const char *stage,int done,int total)
{
    checkpoint(ctx,stage,done,total,FALSE);
}

void work_check(fz_context *ctx)
{
    checkpoint(ctx,NULL,0,0,FALSE);
}

void work_commit(fz_context *ctx)
{
    checkpoint(ctx,"저장 확정",0,0,TRUE);
}
