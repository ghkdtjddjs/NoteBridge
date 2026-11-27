#include "review_log.h"
#include <string.h>

void tsv_string(FILE *f,const char *s)
{
    for (;s && *s;++s) {
        switch (*s) {
        case '\n': fputs("\\n",f); break;
        case '\r': fputs("\\r",f); break;
        case '\t': fputs("\\t",f); break;
        case '\\': fputs("\\\\",f); break;
        default: fputc(*s,f);
        }
    }
}
void review_item(ReviewLog *log,const char *status,int page,int object,int candidate,
                 const char *kind,fz_rect rect,const fz_rect *target,const char *reason,const char *memo)
{
    if (!strcmp(status,"info")) ++log->body;
    else if (!strcmp(status,"excluded")) ++log->excluded;
    else if (!strcmp(kind,"Visual")) ++log->visual;
    else if (!strcmp(status,"placed")) ++log->placed;
    else if (!strcmp(status,"archived")) ++log->archived;
    else ++log->review;
    if(log->collect) {
        ReviewRow row={.status=g_strdup(status),.kind=g_strdup(kind),.reason=g_strdup(reason),
            .memo=g_strdup(memo),.page=page,.object=object,.candidate=candidate,.source=rect,
            .destination=target?*target:rect};
        row.chosen_page=candidate;
        row.chosen_origin=fz_make_point(row.destination.x0,row.destination.y0);
        g_array_append_val(log->collect->rows,row);
    }
    if(!log->stream) return;
    fprintf(log->stream,"%s\t%d\t%d\t%d\t%s\t%.3f %.3f %.3f %.3f\t",
            status,page,object,candidate,kind,rect.x0,rect.y0,rect.x1,rect.y1);
    if(target) fprintf(log->stream,"%.3f %.3f %.3f %.3f",target->x0,target->y0,target->x1,target->y1);
    fprintf(log->stream,"\t%s\t",reason);
    tsv_string(log->stream,memo);
    fputc('\n',log->stream);
}
