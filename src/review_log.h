#ifndef NOTEBRIDGE_REVIEW_LOG_H
#define NOTEBRIDGE_REVIEW_LOG_H
#include <mupdf/fitz.h>
#include <stdio.h>
#include "session.h"

typedef struct {
    FILE *stream;
    ReviewPlan *collect;
    int placed, review, archived, body, visual, excluded;
} ReviewLog;

/* Page numbers are one-based; zero means no unique target. Rect is in B. */
void review_item(ReviewLog *log,const char *status,int page,int object,int candidate,
                 const char *kind,fz_rect rect,const fz_rect *target,const char *reason,const char *memo);
void tsv_string(FILE *f,const char *s);
#endif
