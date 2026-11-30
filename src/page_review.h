#ifndef NOTEBRIDGE_PAGE_REVIEW_H
#define NOTEBRIDGE_PAGE_REVIEW_H
#include "session.h"
#include "study_gui.h"

typedef struct {
    GtkWidget *box,*tree,*filter,*visible,*accept,*exclude,*hint;
    GtkListStore *list;
    Pane old,new;
    ReviewPlan *plan; /* borrowed while the GUI owns the plan */
    int key;
    gboolean updating;
    void (*changed)(gpointer);
    gpointer owner;
} PageReview;
void page_review_init(PageReview *v,void (*changed)(gpointer),gpointer owner);
void page_review_bind(PageReview *v,ReviewPlan *plan,int preferred_page);
void page_review_drop(PageReview *v);
#endif
