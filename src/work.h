#ifndef NOTEBRIDGE_WORK_H
#define NOTEBRIDGE_WORK_H
#include <glib.h>
#include <mupdf/fitz.h>
#include <pthread.h>

typedef struct {
    const char *stage; /* static label */
    int done,total;
    gboolean finished,cancel_requested,committing;
} WorkStatus;
typedef struct {
    pthread_t thread;
    pthread_mutex_t lock;
    WorkStatus status;
    void (*run)(void *);
    void *data;
    guint64 generation;
} Work;

/* One owner starts, polls and joins each job. Data/results transfer at join. */
int work_start(Work *w,guint64 generation,void (*run)(void *),void *data);
WorkStatus work_status(Work *w);
gboolean work_cancel(Work *w);
void work_join(Work *w);
gboolean work_current(const Work *w,guint64 generation);
/* These checkpoints are inert in synchronous CLI callers. */
void work_progress(fz_context *ctx,const char *stage,int done,int total);
void work_check(fz_context *ctx);
void work_commit(fz_context *ctx);
#endif
