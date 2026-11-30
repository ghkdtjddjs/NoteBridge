#ifndef NOTEBRIDGE_SESSION_H
#define NOTEBRIDGE_SESSION_H
#include <glib.h>
#include <mupdf/fitz.h>

typedef enum { ORIGINAL_DECISION, CONFIRMED, HELD, EXCLUDED, RECOMMENDED } Decision;
typedef struct { int page,context,f1_kind; fz_point origin; fz_rect passage; } LocalChoice;
typedef struct {
    char *reference;
    GArray *choices;
    char *status,*kind,*reason,*memo;
    int page,object,candidate;
    fz_rect source, destination;
    Decision decision;
    int chosen_page;
    fz_point chosen_origin;
} ReviewRow;
typedef struct {
    char *b,*c,*b_hash,*c_hash,*last_error;
    int b_pages,c_pages;
    gboolean saved_pdf,embed_visuals;
    int saved_visual,saved_placed,saved_review,saved_archived;
    GArray *rows;
} ReviewPlan;
ReviewPlan *mu_analyze(const char *b,const char *c,char **error);
void plan_free(ReviewPlan *plan);
gboolean plan_decide(ReviewPlan *plan,guint index,Decision decision,int page,fz_point origin);
int mu_save_plan(ReviewPlan *plan,const char *output);
int review_target(const ReviewRow *row);
gboolean review_included(const ReviewRow *row);
gboolean review_needs_attention(const ReviewRow *row);
gboolean review_can_toggle(const ReviewRow *row);
gboolean review_set_included(ReviewPlan *plan,guint index,gboolean include);
void review_include_page(ReviewPlan *plan,int target);
void review_exclude_page_visuals(ReviewPlan *plan,int target);
fz_rect review_target_rect(const ReviewRow *row);
#endif
