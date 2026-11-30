#ifndef NOTEBRIDGE_VISUAL_REVIEW_H
#define NOTEBRIDGE_VISUAL_REVIEW_H
#include "review_log.h"
#include "compare.h"
#include <mupdf/pdf.h>
typedef struct { fz_rect source; int page; fz_point shift; } VisualHint;
void visual_candidates_aligned(fz_context *ctx,pdf_page *b,pdf_page *c,int page,int candidate,
                               fz_matrix transform,ReviewLog *log);
void visual_candidates(fz_context *ctx,pdf_page *b,pdf_page *c,int page,int candidate,
                       fz_point translation,const CompareRow *change,const GArray *hints,ReviewLog *log);
#endif
