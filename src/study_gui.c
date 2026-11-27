#include "study_gui.h"
#include "study.h"

typedef struct {
    Study *study;
    StudyNote *focus;
    GtkWidget *dialog,*tree,*query,*only,*count,*detail,*title,*tags,*apply;
    GtkListStore *list;
    Pane pane;
} Browser;

static void alert(GtkWindow *parent,const char *text)
{
    GtkWidget *d=gtk_message_dialog_new(parent,GTK_DIALOG_MODAL,GTK_MESSAGE_INFO,GTK_BUTTONS_CLOSE,"%s",text);
    gtk_dialog_run(GTK_DIALOG(d));gtk_widget_destroy(d);
}

typedef struct {
    const char *path;
    Study *source,*opened;
    GtkWidget *dialog;
    GError *error;
    gboolean done,success;
} FileJob;

static void work(GTask *task,gpointer unused,gpointer data,GCancellable *cancel)
{
    (void)unused;(void)cancel;
    FileJob *j=data;
    if(j->source) study_export(j->source,j->path,&j->error);
    else j->opened=study_open(j->path,&j->error);
    g_task_return_boolean(task,j->error==NULL);
}
static void complete(GObject *unused,GAsyncResult *result,gpointer data)
{
    (void)unused;
    FileJob *j=data;
    j->success=g_task_propagate_boolean(G_TASK(result),NULL);
    j->done=TRUE;gtk_dialog_response(GTK_DIALOG(j->dialog),GTK_RESPONSE_OK);
}
static void run_job(GtkWindow *parent,FileJob *j)
{
    j->dialog=gtk_message_dialog_new(parent,GTK_DIALOG_MODAL,GTK_MESSAGE_INFO,GTK_BUTTONS_NONE,"%s",
        j->source?"복습 자료를 저장하고 있습니다.":"필기 목록을 읽고 있습니다.");
    gtk_window_set_deletable(GTK_WINDOW(j->dialog),FALSE);
    GTask *task=g_task_new(NULL,NULL,complete,j);
    g_task_set_task_data(task,j,NULL);g_task_run_in_thread(task,work);g_object_unref(task);
    while(!j->done) gtk_dialog_run(GTK_DIALOG(j->dialog));
    gtk_widget_destroy(j->dialog);
    if(j->error) {alert(parent,j->error->message);g_clear_error(&j->error);}
}
static GtkWidget *add(GtkWidget *box,GtkWidget *child,gboolean expand)
{
    gtk_box_pack_start(GTK_BOX(box),child,expand,expand,3);return child;
}
static const char *entry(GtkWidget *widget) {return gtk_entry_get_text(GTK_ENTRY(widget));}
static void focus_note(GtkTreeSelection *selection,gpointer data)
{
    Browser *b=data;GtkTreeModel *model;GtkTreeIter iter;
    StudyNote *n=NULL;
    if(gtk_tree_selection_get_selected(selection,&model,&iter)) gtk_tree_model_get(model,&iter,0,&n,-1);
    b->focus=n;
    gtk_entry_set_text(GTK_ENTRY(b->title),n?n->title:"");gtk_entry_set_text(GTK_ENTRY(b->tags),n?n->tags:"");
    gtk_widget_set_sensitive(b->apply,n!=NULL);
    if(!n) {clear_pane(&b->pane);gtk_label_set_text(GTK_LABEL(b->detail),"");return;}
    char *msg=g_strdup_printf("%s · PDF %d쪽 · 객체 %d · %s\n메모: %s\n주변 참고 본문: %s",
        b->study->name,n->page,n->object,n->status,*n->memo?n->memo:"없음",*n->context?n->context:"없음");
    gtk_label_set_text(GTK_LABEL(b->detail),msg);g_free(msg);
    fz_context *ctx=b->study->ctx;
    fz_try(ctx) {render_page(&b->pane,ctx,b->study->doc,n->page);b->pane.mark=n->rect;}
    fz_catch(ctx) gtk_label_set_text(GTK_LABEL(b->detail),fz_caught_message(ctx));
    gtk_widget_queue_draw(b->pane.area);
}
static void refresh(GtkWidget *unused,gpointer data)
{
    (void)unused;Browser *b=data;
    char *query=study_fold(entry(b->query));
    gboolean only=gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b->only));
    gtk_widget_set_sensitive(b->query,!only);
    StudyNote *old=b->focus;
    GtkTreeSelection *selection=gtk_tree_view_get_selection(GTK_TREE_VIEW(b->tree));
    gtk_list_store_clear(b->list);
    guint visible=0,chosen=0;
    for(guint i=0;i<b->study->notes->len;++i) {
        StudyNote *n=g_ptr_array_index(b->study->notes,i);
        chosen+=n->selected;
        if(only ? !n->selected : !study_matches(n,query)) continue;
        GtkTreeIter it;gtk_list_store_append(b->list,&it);
        char *label=g_strdup_printf("%d:%d  %s  %s",n->page,n->object,n->kind,
            *n->title?n->title:*n->memo?n->memo:n->context);
        g_strdelimit(label,"\r\n",' ');
        gtk_list_store_set(b->list,&it,0,n,1,n->selected,2,label,-1);g_free(label);++visible;
        if(n==old) gtk_tree_selection_select_iter(selection,&it);
    }
    char *msg=g_strdup_printf("검색 결과 %u개 · 선택 %u개",visible,chosen);
    gtk_label_set_text(GTK_LABEL(b->count),msg);g_free(msg);g_free(query);
}
static void toggle(GtkCellRendererToggle *renderer,char *path,gpointer data)
{
    (void)renderer;Browser *b=data;GtkTreeIter it;
    if(!gtk_tree_model_get_iter_from_string(GTK_TREE_MODEL(b->list),&it,path)) return;
    StudyNote *n;gtk_tree_model_get(GTK_TREE_MODEL(b->list),&it,0,&n,-1);
    n->selected=!n->selected;b->focus=n;refresh(NULL,b);
}
static void save_label(GtkButton *unused,gpointer data)
{
    (void)unused;Browser *b=data;GError *error=NULL;
    if(!b->focus) return;
    if(study_label(b->study,b->focus,entry(b->title),entry(b->tags),&error)) refresh(NULL,b);
    else {alert(GTK_WINDOW(b->dialog),error->message);g_error_free(error);}
}
static void choose_file(GtkButton *button,gpointer data)
{
    Browser *b=data;
    gboolean save=GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button),"export"));
    GtkWidget *d=gtk_file_chooser_dialog_new(save?"복습 자료를 저장할 새 폴더":"이전·검수 보고서",
        GTK_WINDOW(b->dialog),save?GTK_FILE_CHOOSER_ACTION_SAVE:GTK_FILE_CHOOSER_ACTION_OPEN,
        "취소",GTK_RESPONSE_CANCEL,save?"내보내기":"열기",GTK_RESPONSE_ACCEPT,NULL);
    if(save) gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(d),"복습자료");
    char *path=NULL;
    if(gtk_dialog_run(GTK_DIALOG(d))==GTK_RESPONSE_ACCEPT) path=gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d));
    gtk_widget_destroy(d);
    if(!path) return;
    if(save) {
        FileJob job={.path=path,.source=b->study};
        run_job(GTK_WINDOW(b->dialog),&job);
        if(job.success) {
            char *index=g_build_filename(path,"review.md",NULL);
            alert(GTK_WINDOW(b->dialog),index);g_free(index);
        }
    } else {
        GError *error=NULL;
        if(study_report(b->study,path,&error)) refresh(NULL,b);
        else {alert(GTK_WINDOW(b->dialog),error->message);g_error_free(error);}
    }
    g_free(path);
}

void study_dialog(GtkWindow *parent,const char *path)
{
    FileJob job={.path=path};run_job(parent,&job);
    if(!job.opened) return;
    Browser b={.study=job.opened};
    b.dialog=gtk_dialog_new_with_buttons("필기 검색·복습",parent,GTK_DIALOG_MODAL,"닫기",GTK_RESPONSE_CLOSE,NULL);
    gtk_window_set_default_size(GTK_WINDOW(b.dialog),950,680);
    GtkWidget *box=gtk_dialog_get_content_area(GTK_DIALOG(b.dialog));
    GtkWidget *bar=add(box,gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4),FALSE);
    b.query=add(bar,gtk_search_entry_new(),TRUE);
    gtk_entry_set_placeholder_text(GTK_ENTRY(b.query),"메모 · 주변 참고 본문 · 제목 · 태그");
    b.only=add(bar,gtk_check_button_new_with_label("선택만 보기"),FALSE);
    b.count=add(bar,gtk_label_new(NULL),FALSE);
    GtkWidget *middle=add(box,gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4),TRUE);
    GtkWidget *scroll=add(middle,gtk_scrolled_window_new(NULL,NULL),TRUE);
    gtk_widget_set_size_request(scroll,290,180);
    b.list=gtk_list_store_new(3,G_TYPE_POINTER,G_TYPE_BOOLEAN,G_TYPE_STRING);
    b.tree=gtk_tree_view_new_with_model(GTK_TREE_MODEL(b.list));gtk_container_add(GTK_CONTAINER(scroll),b.tree);
    GtkCellRenderer *check=gtk_cell_renderer_toggle_new(),*cell=gtk_cell_renderer_text_new();
    g_object_set(cell,"ellipsize",PANGO_ELLIPSIZE_END,"width-chars",30,NULL);
    gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(b.tree),-1,"모으기",check,"active",1,NULL);
    gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(b.tree),-1,"PDF쪽:객체 · 필기",cell,"text",2,NULL);
    make_pane(middle,"원본 페이지 · 필기 위치",&b.pane);
    b.detail=add(box,gtk_label_new(NULL),FALSE);
    gtk_label_set_line_wrap(GTK_LABEL(b.detail),TRUE);gtk_label_set_selectable(GTK_LABEL(b.detail),TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(b.detail),90);
    GtkWidget *edit=add(box,gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4),FALSE);
    add(edit,gtk_label_new("제목"),FALSE);b.title=add(edit,gtk_entry_new(),TRUE);
    add(edit,gtk_label_new("태그"),FALSE);b.tags=add(edit,gtk_entry_new(),TRUE);
    b.apply=add(edit,gtk_button_new_with_label("제목·태그 저장"),FALSE);gtk_widget_set_sensitive(b.apply,FALSE);
    GtkWidget *actions=add(box,gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4),FALSE);
    GtkWidget *report=add(actions,gtk_button_new_with_label("이전·검수 TSV 열기"),FALSE);
    GtkWidget *export=add(actions,gtk_button_new_with_label("선택 항목 내보내기"),FALSE);
    g_object_set_data(G_OBJECT(export),"export",GINT_TO_POINTER(TRUE));
    g_signal_connect(report,"clicked",G_CALLBACK(choose_file),&b);g_signal_connect(export,"clicked",G_CALLBACK(choose_file),&b);
    g_signal_connect(b.apply,"clicked",G_CALLBACK(save_label),&b);g_signal_connect(check,"toggled",G_CALLBACK(toggle),&b);
    g_signal_connect(b.only,"toggled",G_CALLBACK(refresh),&b);g_signal_connect(b.query,"changed",G_CALLBACK(refresh),&b);
    g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(b.tree)),"changed",G_CALLBACK(focus_note),&b);
    refresh(NULL,&b);gtk_widget_show_all(b.dialog);gtk_dialog_run(GTK_DIALOG(b.dialog));
    g_signal_handlers_disconnect_by_data(gtk_tree_view_get_selection(GTK_TREE_VIEW(b.tree)),&b);
    gtk_widget_destroy(b.dialog);g_clear_object(&b.pane.image);g_object_unref(b.list);study_free(b.study);
}
