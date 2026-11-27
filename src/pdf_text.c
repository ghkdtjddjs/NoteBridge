#include "pdf_text.h"

/* Reading only page contents keeps sticky-note appearances out of body text. */
fz_stext_page *body_text(fz_context *ctx, pdf_page *page)
{
    fz_display_list *list = fz_new_display_list_from_page_contents(ctx, (fz_page *)page);
    fz_stext_page *text;
    fz_var(text);
    fz_try(ctx)
        text = fz_new_stext_page_from_display_list(ctx, list, NULL);
    fz_always(ctx)
        fz_drop_display_list(ctx, list);
    fz_catch(ctx)
        fz_rethrow(ctx);
    return text;
}

