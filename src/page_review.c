#include "page_review.h"
#include "mupdf_io.h"
#include <math.h>
#include <string.h>

typedef struct { int key,first,total,included,pending,excluded; } Group;

static gboolean active(GtkWidget *toggle)
{
    return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(toggle));
}
static void update_list(PageReview *v,int preferred);

static void preview(PageReview *v,int first)
{
    clear_pane(&v->new);
    if(first<0 || !v->plan) {clear_pane(&v->old);return;}
    ReviewRow *sample=&g_array_index(v->plan->rows,ReviewRow,first);
    fz_context *ctx=fz_new_context(NULL,NULL,FZ_STORE_DEFAULT);
    if(!ctx) {gtk_label_set_text(GTK_LABEL(v->hint),"PDF 미리보기 메모리 부족");return;}
    pdf_document *doc=NULL;fz_var(doc);
    fz_try(ctx) {
        if(v->old.page!=sample->page) {
            doc=pdf_open_document(ctx,v->plan->b);
            render_page(&v->old,ctx,doc,sample->page);
            pdf_drop_document(ctx,doc);doc=NULL;
        }
        if(v->key>0) {
            doc=pdf_open_document(ctx,v->plan->c);
            if(active(v->visible)) review_preview_page(ctx,v->plan,doc,v->key);
            render_page(&v->new,ctx,doc,v->key);
        }
        const char *help="초록은 저장에 포함, 주황은 확인 필요입니다. 오른쪽 영역을 누르면 포함 여부가 바뀝니다.";
        if(v->key<0) help="대상 쪽을 찾지 못했습니다. 개별 조정에서 대상과 위치를 확인하세요.";
        else if(!active(v->visible)) help="새 자료 원본을 보는 중입니다.";
        gtk_label_set_text(GTK_LABEL(v->hint),help);
    }
    fz_always(ctx) pdf_drop_document(ctx,doc);
    fz_catch(ctx) gtk_label_set_text(GTK_LABEL(v->hint),fz_caught_message(ctx));
    fz_drop_context(ctx);
}
static void selection_changed(GtkTreeSelection *selection,gpointer data)
{
    PageReview *v=data;
    if(v->updating) return;
    GtkTreeIter it;GtkTreeModel *model;int first=-1;
    if(gtk_tree_selection_get_selected(selection,&model,&it))
        gtk_tree_model_get(model,&it,0,&v->key,1,&first,-1);
    else v->key=0;
    gboolean selectable=FALSE,can_exclude=FALSE;
    for(guint i=0;v->plan && i<v->plan->rows->len;i++) {
        ReviewRow *r=&g_array_index(v->plan->rows,ReviewRow,i);
        if(review_target(r)!=v->key) continue;
        if(review_can_toggle(r) && !review_included(r)) selectable=TRUE;
        if(!strcmp(r->kind,"Visual") && r->decision!=EXCLUDED) can_exclude=TRUE;
    }
    gtk_widget_set_sensitive(v->accept,selectable);
    gtk_widget_set_sensitive(v->exclude,can_exclude);
    preview(v,first);
}
static void update_list(PageReview *v,int preferred)
{
    v->updating=TRUE;
    gtk_list_store_clear(v->list);
    GArray *groups=g_array_new(FALSE,FALSE,sizeof(Group));
    GHashTable *indices=g_hash_table_new(g_direct_hash,g_direct_equal);
    for(guint i=0;v->plan && i<v->plan->rows->len;i++) {
        ReviewRow *r=&g_array_index(v->plan->rows,ReviewRow,i);
        int key=review_target(r);
        int index=GPOINTER_TO_INT(g_hash_table_lookup(indices,GINT_TO_POINTER(key)))-1;
        if(index<0) {
            Group group={.key=key,.first=(int)i};
            index=groups->len;g_array_append_val(groups,group);
            g_hash_table_insert(indices,GINT_TO_POINTER(key),GINT_TO_POINTER(index+1));
        }
        Group *g=&g_array_index(groups,Group,index);
        g->total++;g->included+=review_included(r);g->pending+=review_needs_attention(r);
        g->excluded+=r->decision==EXCLUDED;
    }
    GtkTreeSelection *selection=gtk_tree_view_get_selection(GTK_TREE_VIEW(v->tree));
    for(guint i=0;i<groups->len;i++) {
        Group g=g_array_index(groups,Group,i);
        if(active(v->filter) && !g.pending) continue;
        char label[96];
        if(g.key>0) g_snprintf(label,sizeof label,"새 자료 %d쪽",g.key);
        else g_snprintf(label,sizeof label,"구 %d쪽 · 대상 미정",-g.key);
        GtkTreeIter it;gtk_list_store_append(v->list,&it);
        gtk_list_store_set(v->list,&it,0,g.key,1,g.first,2,label,3,g.total,4,g.included,5,g.pending,6,g.excluded,-1);
        if(g.key==preferred || !gtk_tree_selection_count_selected_rows(selection))
            gtk_tree_selection_select_iter(selection,&it);
    }
    g_hash_table_unref(indices);g_array_unref(groups);v->updating=FALSE;
    selection_changed(selection,v);
    if(v->plan && !v->key) gtk_label_set_text(GTK_LABEL(v->hint),
        active(v->filter)?"확인할 페이지가 없습니다.":"이전할 필기가 없습니다.");
}
static void filter_changed(GtkToggleButton *button,gpointer data)
{
    (void)button;PageReview *v=data;update_list(v,v->key);
}
static void visibility_changed(GtkToggleButton *button,gpointer data)
{
    PageReview *v=data;
    gtk_button_set_label(GTK_BUTTON(button),active(v->visible)?"필기 숨기기":"필기 보이기");
    selection_changed(gtk_tree_view_get_selection(GTK_TREE_VIEW(v->tree)),v);
}
static void refresh_decisions(PageReview *v)
{
    update_list(v,v->key);
    v->changed(v->owner);
}
static void include_page(GtkButton *button,gpointer data)
{
    (void)button;PageReview *v=data;
    if(!v->plan || v->key<=0) return;
    review_include_page(v->plan,v->key);refresh_decisions(v);
}
static void exclude_page(GtkButton *button,gpointer data)
{
    (void)button;PageReview *v=data;
    if(!v->plan || !v->key) return;
    review_exclude_page_visuals(v->plan,v->key);refresh_decisions(v);
}
/* Draw after the base page in widget coordinates. The PDF pixels themselves
   come from the same placement routine as a save. */
static gboolean outlines(GtkWidget *widget,cairo_t *cr,gpointer data)
{
    (void)widget;PageReview *v=data;Pane *p=&v->new;
    if(!v->plan || !p->image || !active(v->visible) || p->scale<=0) return FALSE;
    cairo_save(cr);
    for(guint i=0;i<v->plan->rows->len;i++) {
        ReviewRow *r=&g_array_index(v->plan->rows,ReviewRow,i);
        if(review_target(r)!=v->key || !strcmp(r->kind,"Body") || !strcmp(r->kind,"Page")) continue;
        fz_rect rect=review_target_rect(r);
        if(fz_is_empty_rect(rect)) continue;
        if(review_included(r)) cairo_set_source_rgba(cr,.12,.51,.22,.7);
        else if(review_needs_attention(r)) cairo_set_source_rgba(cr,.88,.44,.02,.85);
        else cairo_set_source_rgba(cr,.4,.4,.4,.65);
        cairo_rectangle(cr,p->left+(rect.x0-p->bounds.x0)*p->scale,p->top+(rect.y0-p->bounds.y0)*p->scale,
                        MAX(3,(rect.x1-rect.x0)*p->scale),MAX(3,(rect.y1-rect.y0)*p->scale));
        cairo_set_line_width(cr,1);cairo_stroke(cr);
    }
    cairo_restore(cr);return FALSE;
}
static gboolean toggle_region(GtkWidget *widget,GdkEventButton *event,gpointer data)
{
    (void)widget;PageReview *v=data;Pane *p=&v->new;
    if(!v->plan || !p->image || !active(v->visible) || p->scale<=0 || event->button!=1) return FALSE;
    double x=(event->x-p->left)/p->scale+p->bounds.x0;
    double y=(event->y-p->top)/p->scale+p->bounds.y0;
    int best=-1;double nearest=G_MAXDOUBLE,smallest=G_MAXDOUBLE;
    for(guint i=0;i<v->plan->rows->len;i++) {
        ReviewRow *r=&g_array_index(v->plan->rows,ReviewRow,i);
        if(review_target(r)!=v->key || !review_can_toggle(r)) continue;
        fz_rect rect=review_target_rect(r);
        double dx=MAX(0.,MAX(rect.x0-x,x-rect.x1)),dy=MAX(0.,MAX(rect.y0-y,y-rect.y1));
        double distance=hypot(dx,dy),area=(rect.x1-rect.x0)*(rect.y1-rect.y0);
        if(distance*p->scale<=4 && (distance<nearest || (nearest==distance && area<smallest))) {
            best=i;nearest=distance;smallest=area;
        }
    }
    if(best<0) return FALSE;
    ReviewRow *r=&g_array_index(v->plan->rows,ReviewRow,best);
    review_set_included(v->plan,best,!review_included(r));refresh_decisions(v);return TRUE;
}
void page_review_bind(PageReview *v,ReviewPlan *plan,int preferred_page)
{
    if(v->plan!=plan) clear_pane(&v->old);
    v->plan=plan;update_list(v,preferred_page);
}
void page_review_init(PageReview *v,void (*changed)(gpointer),gpointer owner)
{
    v->owner=owner;v->changed=changed;
    v->box=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);
    GtkWidget *bar=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
    gtk_box_pack_start(GTK_BOX(v->box),bar,FALSE,FALSE,0);
    v->filter=gtk_check_button_new_with_label("확인 필요한 쪽만");
    v->visible=gtk_toggle_button_new_with_label("필기 숨기기");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(v->visible),TRUE);
    v->accept=gtk_button_new_with_label("이 페이지 모두 채택");
    v->exclude=gtk_button_new_with_label("이 페이지 후보 모두 제외");
    gtk_widget_set_tooltip_text(v->exclude,"이 페이지의 이미지 비교 후보를 저장에서 제외합니다. 개별 영역을 눌러 다시 포함할 수 있습니다.");
    gtk_box_pack_start(GTK_BOX(bar),v->filter,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(bar),v->visible,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(bar),v->accept,FALSE,FALSE,0);
    gtk_box_pack_start(GTK_BOX(bar),v->exclude,FALSE,FALSE,0);
    GtkWidget *body=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4);
    gtk_box_pack_start(GTK_BOX(v->box),body,TRUE,TRUE,0);
    v->list=gtk_list_store_new(7,G_TYPE_INT,G_TYPE_INT,G_TYPE_STRING,G_TYPE_INT,G_TYPE_INT,G_TYPE_INT,G_TYPE_INT);
    v->tree=gtk_tree_view_new_with_model(GTK_TREE_MODEL(v->list));
    const char *titles[]={"페이지","항목","포함","확인 필요","제외"};
    for(int i=0;i<5;i++) gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(v->tree),-1,
        titles[i],gtk_cell_renderer_text_new(),"text",i+2,NULL);
    GtkWidget *scroll=gtk_scrolled_window_new(NULL,NULL);
    gtk_widget_set_size_request(scroll,230,160);
    gtk_container_add(GTK_CONTAINER(scroll),v->tree);gtk_box_pack_start(GTK_BOX(body),scroll,FALSE,TRUE,0);
    make_pane(body,"기존 필기본",&v->old);make_pane(body,"새 자료 · 저장 미리보기",&v->new);
    v->hint=gtk_label_new("");gtk_label_set_line_wrap(GTK_LABEL(v->hint),TRUE);
    gtk_box_pack_start(GTK_BOX(v->box),v->hint,FALSE,FALSE,2);
    g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(v->tree)),"changed",G_CALLBACK(selection_changed),v);
    g_signal_connect(v->filter,"toggled",G_CALLBACK(filter_changed),v);
    g_signal_connect(v->visible,"toggled",G_CALLBACK(visibility_changed),v);
    g_signal_connect(v->accept,"clicked",G_CALLBACK(include_page),v);
    g_signal_connect(v->exclude,"clicked",G_CALLBACK(exclude_page),v);
    g_signal_connect_after(v->new.area,"draw",G_CALLBACK(outlines),v);
    gtk_widget_add_events(v->new.area,GDK_BUTTON_PRESS_MASK);
    g_signal_connect(v->new.area,"button-press-event",G_CALLBACK(toggle_region),v);
}
void page_review_drop(PageReview *v)
{
    g_clear_object(&v->old.image);g_clear_object(&v->new.image);g_clear_object(&v->list);
}
