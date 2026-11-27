#ifndef NOTEBRIDGE_STUDY_H
#define NOTEBRIDGE_STUDY_H
#include <glib.h>
#include <mupdf/pdf.h>

typedef struct {
    int page,object;
    fz_rect rect;
    char *kind,*label,*memo,*context,*title,*tags,*search,*status;
    gboolean selected;
} StudyNote;

typedef struct {
    char *name,*hash,*labels_dir,*bytes;
    GPtrArray *notes;
    fz_context *ctx;
    pdf_document *doc;
} Study;

Study *study_open(const char *path,GError **error);
void study_free(Study *s);
char *study_fold(const char *s);
gboolean study_matches(const StudyNote *note,const char *folded_query);
gboolean study_label(Study *s,StudyNote *n,const char *title,const char *tags,GError **error);
gboolean study_report(Study *s,const char *path,GError **error);
gboolean study_export(Study *s,const char *new_dir,GError **error);
int study_cli(int argc,char **argv);
#endif
