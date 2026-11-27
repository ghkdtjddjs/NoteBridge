#ifndef NOTEBRIDGE_BACKGROUND_H
#define NOTEBRIDGE_BACKGROUND_H
#include "work.h"
#include "compare.h"
#include "session.h"

typedef struct {
    Work work;
    char *b,*c,*out,*error;
    ReviewPlan *plan;
    Comparison *comparison;
    gboolean compare;
    int save_result;
} Job;

typedef struct {
    guint64 generation;
    guint poll;
    Job *job;
} Background;

void job_free(Job *j);
int background_start(Background *bg,Job *j);
void background_cancel(Background *bg);
void background_close(Background *bg);
/* After observing finished, take ownership on the GTK thread. Stale analysis
   is disposed here, before its result can reach a widget. */
Job *background_finish(Background *bg);
#endif
