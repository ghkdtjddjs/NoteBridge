#ifndef NOTEBRIDGE_LOCAL_MATCH_H
#define NOTEBRIDGE_LOCAL_MATCH_H
#include "compare.h"
#include "review_log.h"

typedef struct {
    GArray *choices;
    char *reference;
    const char *reason;
    gboolean safe;
} LocalMatch;
void local_find(fz_context *ctx,pdf_page *src,int page,pdf_document *dst,GPtrArray *rows,fz_rect ink,LocalMatch *m);
void local_evidence(ReviewLog *log,int page,int object,GArray *choices,const char *reference);
void local_clear(LocalMatch *m);
#endif
