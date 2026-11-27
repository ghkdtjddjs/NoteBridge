#include "compare_gui.h"
#include "study_gui.h"

typedef struct {
    Comparison *comparison;
    Pane panes[2];
    GtkWidget *phrase[2],*reason;
} View;
static void selected(GtkTreeSelection *selection,gpointer data)
{
    GtkTreeIter it;GtkTreeModel *model;
    if(!gtk_tree_selection_get_selected(selection,&model,&it)) return;
    CompareRow *r=NULL;gtk_tree_model_get(model,&it,0,&r,-1);
    View *v=data;
    gtk_label_set_text(GTK_LABEL(v->reason),r->reason);
    for(int side=0;side<2;side++) {
        int page=side?r->new_page:r->old_page;
        Pane *p=&v->panes[side];
        gtk_label_set_text(GTK_LABEL(v->phrase[side]),r->excerpt[side]?r->excerpt[side]:"");
        if(!page) {clear_pane(p);continue;}
        fz_context *ctx=v->comparison->ctx;
        fz_try(ctx) {
            render_page(p,ctx,v->comparison->doc[side],page);
            p->mark=r->mark[side];gtk_widget_queue_draw(p->area);
        }
        fz_catch(ctx) gtk_label_set_text(GTK_LABEL(v->reason),fz_caught_message(ctx));
    }
}
void compare_dialog(GtkWindow *parent,Comparison *c)
{
    View v={.comparison=c};
    GtkWidget *d=gtk_dialog_new_with_buttons("자료 비교",parent,GTK_DIALOG_MODAL,"보고서 저장",1,"닫기",GTK_RESPONSE_CLOSE,NULL);
    gtk_window_set_default_size(GTK_WINDOW(d),1100,700);
    GtkWidget *box=gtk_dialog_get_content_area(GTK_DIALOG(d));
    GtkWidget *body=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,5);
    gtk_box_pack_start(GTK_BOX(box),body,TRUE,TRUE,3);
    GtkListStore *list=gtk_list_store_new(4,G_TYPE_POINTER,G_TYPE_STRING,G_TYPE_STRING,G_TYPE_STRING);
    GtkWidget *tree=gtk_tree_view_new_with_model(GTK_TREE_MODEL(list));
    const char *titles[]={"구 쪽","신 쪽","유형"};
    for(int i=0;i<3;i++) gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(tree),-1,titles[i],gtk_cell_renderer_text_new(),"text",i+1,NULL);
    GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);gtk_widget_set_size_request(scroll,215,200);
    gtk_container_add(GTK_CONTAINER(scroll),tree);gtk_box_pack_start(GTK_BOX(body),scroll,FALSE,TRUE,0);
    for(int i=0;i<2;i++) {
        GtkWidget *col=gtk_box_new(GTK_ORIENTATION_VERTICAL,3);gtk_box_pack_start(GTK_BOX(body),col,TRUE,TRUE,0);
        make_pane(col,c->name[i],&v.panes[i]);
        v.phrase[i]=gtk_label_new("");gtk_label_set_line_wrap(GTK_LABEL(v.phrase[i]),TRUE);
        gtk_label_set_max_width_chars(GTK_LABEL(v.phrase[i]),45);gtk_label_set_selectable(GTK_LABEL(v.phrase[i]),TRUE);
        gtk_box_pack_start(GTK_BOX(col),v.phrase[i],FALSE,TRUE,0);
    }
    v.reason=gtk_label_new("");gtk_box_pack_start(GTK_BOX(box),v.reason,FALSE,TRUE,2);
    GtkWidget *notice=gtk_label_new("별도 주석은 비교에서 제외합니다. 본문에 합쳐진 필기와 자료 수정은 구분할 수 없습니다.");
    gtk_box_pack_start(GTK_BOX(box),notice,FALSE,TRUE,2);
    GtkTreeSelection *sel=gtk_tree_view_get_selection(GTK_TREE_VIEW(tree));
    g_signal_connect(sel,"changed",G_CALLBACK(selected),&v);
    GtkTreeIter first;gboolean chosen=FALSE;
    for(guint i=0;i<c->rows->len;i++) {
        CompareRow *r=g_ptr_array_index(c->rows,i);
        char old[24]="—",new[24]="—";
        if(r->old_page) g_snprintf(old,sizeof old,"%d",r->old_page);
        if(r->new_page) g_snprintf(new,sizeof new,"%d",r->new_page);
        char *kind=g_strdup_printf("%s%s",r->reordered?"재배열 · ":"",compare_kind(r->kind));
        GtkTreeIter it;gtk_list_store_append(list,&it);gtk_list_store_set(list,&it,0,r,1,old,2,new,3,kind,-1);g_free(kind);
        if(!i || (!chosen && (r->kind!=SAME || r->reordered))) {first=it;chosen=r->kind!=SAME || r->reordered;}
    }
    if(c->rows->len) gtk_tree_selection_select_iter(sel,&first);
    gtk_widget_show_all(d);
    while(gtk_dialog_run(GTK_DIALOG(d))==1) {
        GtkWidget *file=gtk_file_chooser_dialog_new("비교 보고서 새 이름",GTK_WINDOW(d),GTK_FILE_CHOOSER_ACTION_SAVE,
            "취소",GTK_RESPONSE_CANCEL,"저장",GTK_RESPONSE_ACCEPT,NULL);
        gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(file),"comparison.tsv");
        if(gtk_dialog_run(GTK_DIALOG(file))==GTK_RESPONSE_ACCEPT) {
            char *path=gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(file));GError *error=NULL;
            gtk_label_set_text(GTK_LABEL(v.reason),compare_save(c,path,&error)?path:error->message);
            g_clear_error(&error);g_free(path);
        }
        gtk_widget_destroy(file);
    }
    g_signal_handlers_disconnect_by_data(sel,&v);gtk_widget_destroy(d);g_object_unref(list);
    for(int i=0;i<2;i++) g_clear_object(&v.panes[i].image);
}
