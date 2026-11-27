#ifndef NOTEBRIDGE_STUDY_GUI_H
#define NOTEBRIDGE_STUDY_GUI_H
#include <gtk/gtk.h>
#include <mupdf/pdf.h>

typedef struct {
    GtkWidget *area;
    GdkPixbuf *image,*overlay;
    int page;
    fz_rect bounds,mark,passage;
    double left,top,scale;
} Pane;

void make_pane(GtkWidget *box,const char *label,Pane *p);
void clear_pane(Pane *p);
void render_page(Pane *p,fz_context *ctx,pdf_document *doc,int number);
void study_dialog(GtkWindow *parent,const char *path);
#endif
