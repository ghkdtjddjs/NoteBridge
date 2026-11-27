#ifndef NOTEBRIDGE_PDF_TEXT_H
#define NOTEBRIDGE_PDF_TEXT_H
#include <mupdf/pdf.h>
fz_stext_page *body_text(fz_context *ctx,pdf_page *page);
#endif
