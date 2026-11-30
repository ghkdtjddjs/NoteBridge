#ifndef NOTEBRIDGE_COMPARE_H
#define NOTEBRIDGE_COMPARE_H
#include <glib.h>
#include <mupdf/pdf.h>
typedef enum { SAME, TEXT_EDIT, LAYOUT_EDIT, GRAPHIC_EDIT, ADDED, REMOVED, CANDIDATE } CompareKind;
typedef struct {
    int old_page,new_page; /* physical, 1-based; zero means absent */
    CompareKind kind;
    gboolean reordered;
    char *reason,*excerpt[2];
    fz_rect mark[2];
    GArray *changed_glyphs[2];
    gboolean image_matched;
    fz_matrix image_transform;
    double image_score;
} CompareRow;
typedef struct {
    fz_context *ctx;
    pdf_document *doc[2];
    char *name[2];
    int annotations[2];
    GPtrArray *rows;
} Comparison;
GPtrArray *compare_page_rows(fz_context *ctx,pdf_document *old,pdf_document *new,int annotations[2]);
Comparison *compare_open(const char *old_path,const char *new_path,GError **error);
void compare_free(Comparison *c);
const char *compare_kind(CompareKind kind);
char *compare_report(const Comparison *c);
gboolean compare_save(const Comparison *c,const char *path,GError **error);
#endif
