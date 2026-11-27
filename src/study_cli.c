#include "study.h"
#include <stdio.h>
#include <string.h>

int study_cli(int argc,char **argv)
{
    char *query=NULL,*chosen=NULL,*dest=NULL,*report=NULL;
    GOptionEntry opts[]={
        {"query",0,0,G_OPTION_ARG_STRING,&query,"메모·주변 참고 본문·제목·태그 검색","TEXT"},
        {"select",0,0,G_OPTION_ARG_STRING,&chosen,"모아볼 객체","PAGE:OBJECT,..."},
        {"export",0,0,G_OPTION_ARG_FILENAME,&dest,"선택 항목을 새 폴더에 저장","DIR"},
        {"report",0,0,G_OPTION_ARG_FILENAME,&report,"같은 원본의 이전·검수 TSV","FILE"},
        {0}
    };
    GOptionContext *options=g_option_context_new("B.pdf");
    g_option_context_add_main_entries(options,opts,NULL);
    GError *error=NULL;
    Study *s=NULL;
    if(!g_option_context_parse(options,&argc,&argv,&error)) goto done;
    if(argc!=2 || (dest && !chosen)) {
        g_set_error_literal(&error,G_OPTION_ERROR,G_OPTION_ERROR_BAD_VALUE,"notes B.pdf [--query TEXT] [--select PAGE:OBJECT,... [--export NEW_DIR]] [--report TSV]");
        goto done;
    }
    s=study_open(argv[1],&error);
    if(!s || (report && !study_report(s,report,&error))) goto done;
    char *folded=study_fold(query?query:"");
    GHashTable *wanted=g_hash_table_new_full(g_str_hash,g_str_equal,g_free,NULL);
    if(chosen) {
        char **ids=g_strsplit(chosen,",",-1);
        for(char **id=ids;*id;++id) g_hash_table_add(wanted,g_strdup(*id));
        g_strfreev(ids);
    }
    guint count=0;
    for(guint i=0;i<s->notes->len;++i) {
        StudyNote *n=g_ptr_array_index(s->notes,i);
        if(!study_matches(n,folded)) continue;
        char *id=g_strdup_printf("%d:%d",n->page,n->object);
        n->selected=g_hash_table_remove(wanted,id);
        if(!chosen || n->selected) {
            printf("%s  %s  [%.1f %.1f %.1f %.1f]  %s\n  제목: %s  태그: %s\n  메모: %s\n  주변 참고 본문: %s\n",
                id,n->kind,n->rect.x0,n->rect.y0,n->rect.x1,n->rect.y1,n->status,
                n->title,n->tags,n->memo,*n->context?n->context:"없음");
            ++count;
        }
        g_free(id);
    }
    printf("%u개 항목\n",count);
    if(g_hash_table_size(wanted) || (chosen && !count))
        g_set_error_literal(&error,G_OPTION_ERROR,G_OPTION_ERROR_BAD_VALUE,"선택 ID가 검색 결과에 없습니다.");
    else if(dest && study_export(s,dest,&error)) printf("%s/review.md\n",dest);
    g_hash_table_unref(wanted);g_free(folded);
done:
    study_free(s);g_option_context_free(options);
    g_free(query);g_free(chosen);g_free(dest);g_free(report);
    if(error) {fprintf(stderr,"%s\n",error->message);g_error_free(error);return 1;}
    return 0;
}
