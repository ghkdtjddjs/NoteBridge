#include "gui.h"
#include "background.h"
#include "compare_gui.h"
#include "session.h"
#include "study_gui.h"
#include "page_review.h"
#include <gtk/gtk.h>
#include <mupdf/pdf.h>
#include <math.h>

typedef struct {
    Background bg;
    PageReview pages;
    GtkWidget *stack,*switcher,*detail,*detail_heading;
    GtkWidget *bar,*middle,*tools,*progress,*cancel;
    GtkWidget *window,*content,*file_b,*file_c,*tree,*page,*x,*y,*message,*save,*confirm,*hold,*choices,*counts;
    GtkListStore *list;
    Pane old,new;
    ReviewPlan *plan;
    int selected;
    gboolean updating;
} Screen;

static void message(Screen *s,const char *text) {gtk_label_set_text(GTK_LABEL(s->message),text);}
static GtkSpinButton *spin(GtkWidget *widget) {return GTK_SPIN_BUTTON(widget);}
static ReviewRow *current(Screen *s)
{
    if(!s->plan || s->selected<0) return NULL;
    return &g_array_index(s->plan->rows,ReviewRow,s->selected);
}
static void review_counts(Screen *s)
{
    int notes=0,body=0,pending=0,adopted=0,excluded=0,pages=0,recommended=0,included=0;
    if(!s->plan) {gtk_label_set_text(GTK_LABEL(s->counts),"");return;}
    for(guint i=0;i<s->plan->rows->len;i++) {
        ReviewRow *r=&g_array_index(s->plan->rows,ReviewRow,i);
        included+=review_included(r);
        if(r->object) ++notes;
        else if(!strcmp(r->kind,"Body")) ++body;
        else if(!strcmp(r->kind,"Visual")) {
            if(r->decision==RECOMMENDED) ++recommended;
            else if(r->decision==CONFIRMED) ++adopted;
            else if(r->decision==EXCLUDED) ++excluded;
            else ++pending;
        } else ++pages;
    }
    char *line=g_strdup_printf("저장에 포함 %d   ·   추천 필기 %d   ·   직접 채택 %d   ·   미확인 후보 %d   ·   제외 %d   |   기존 주석 %d · 본문 변경 %d · 페이지 검수 %d",
                               included,recommended,adopted,pending,excluded,notes,body,pages);
    gtk_label_set_text(GTK_LABEL(s->counts),line);g_free(line);
}
static const char *state(const ReviewRow *row)
{
    if(row->decision==RECOMMENDED) return "추천 · 포함";
    if(!strcmp(row->kind,"Body")) return "참고용";
    if(row->decision==EXCLUDED) return "제외";
    if(!strcmp(row->kind,"Visual") && row->decision==CONFIRMED) return "필기로 채택";
    if(row->decision==HELD) return "보류";
    if(row->decision==CONFIRMED) return "확정";
    if(!strcmp(row->status,"placed")) return "자동 이전";
    if(!strcmp(row->status,"archived")) return "대상 없음";
    return "확인 필요";
}

static gboolean draw(GtkWidget *widget,cairo_t *cr,gpointer data)
{
    Pane *p=data;
    cairo_set_source_rgb(cr,.20,.22,.24);cairo_paint(cr);
    if(!p->image) return FALSE;
    double w=p->bounds.x1-p->bounds.x0,h=p->bounds.y1-p->bounds.y0;
    double width=gtk_widget_get_allocated_width(widget),height=gtk_widget_get_allocated_height(widget);
    p->scale=MIN((width-8)/w,(height-8)/h);
    if(p->scale<=0) return FALSE;
    p->left=(width-w*p->scale)/2;p->top=(height-h*p->scale)/2;
    cairo_save(cr);cairo_translate(cr,p->left,p->top);cairo_scale(cr,p->scale,p->scale);
    cairo_save(cr);
    cairo_scale(cr,w/gdk_pixbuf_get_width(p->image),h/gdk_pixbuf_get_height(p->image));
    gdk_cairo_set_source_pixbuf(cr,p->image,0,0);cairo_paint(cr);cairo_restore(cr);
    if(!fz_is_empty_rect(p->passage)) {
        fz_rect q=p->passage;
        cairo_save(cr);cairo_set_source_rgb(cr,.05,.55,.22);
        cairo_set_line_width(cr,2/p->scale);double dash=4/p->scale;cairo_set_dash(cr,&dash,1,0);
        cairo_rectangle(cr,q.x0-p->bounds.x0,q.y0-p->bounds.y0,q.x1-q.x0,q.y1-q.y0);cairo_stroke(cr);cairo_restore(cr);
    }
    fz_rect r=p->mark;
    if(!fz_is_empty_rect(r)) {
        if(p->overlay) {
            cairo_save(cr);cairo_translate(cr,r.x0-p->bounds.x0,r.y0-p->bounds.y0);
            cairo_scale(cr,(r.x1-r.x0)/gdk_pixbuf_get_width(p->overlay),
                           (r.y1-r.y0)/gdk_pixbuf_get_height(p->overlay));
            gdk_cairo_set_source_pixbuf(cr,p->overlay,0,0);cairo_paint(cr);cairo_restore(cr);
        }
        cairo_rectangle(cr,r.x0-p->bounds.x0,r.y0-p->bounds.y0,r.x1-r.x0,r.y1-r.y0);
        cairo_set_source_rgba(cr,.07,.36,.87,.13);cairo_fill_preserve(cr);
        cairo_set_source_rgb(cr,.07,.36,.87);cairo_set_line_width(cr,2/p->scale);cairo_stroke(cr);
    }
    cairo_restore(cr);return FALSE;
}

void clear_pane(Pane *p)
{
    g_clear_object(&p->image);p->page=0;p->mark=p->passage=fz_empty_rect;p->scale=0;
    gtk_widget_queue_draw(p->area);
}

void render_page(Pane *p,fz_context *ctx,pdf_document *doc,int number)
{
    if(p->image && p->page==number) return;
    clear_pane(p);
    pdf_page *page=pdf_load_page(ctx,doc,number-1);
    fz_pixmap *pix=NULL;
    fz_var(pix);
    fz_try(ctx) {
        p->bounds=fz_bound_page(ctx,(fz_page *)page);
        float edge=fmaxf(p->bounds.x1-p->bounds.x0,p->bounds.y1-p->bounds.y0);
        if(!(edge>0)) fz_throw(ctx,FZ_ERROR_GENERIC,"빈 페이지");
        float zoom=fminf(2,1100/edge);
        pix=fz_new_pixmap_from_page(ctx,(fz_page *)page,fz_scale(zoom,zoom),fz_device_rgb(ctx),0);
        GBytes *bytes=g_bytes_new(pix->samples,(gsize)pix->stride*pix->h);
        p->image=gdk_pixbuf_new_from_bytes(bytes,GDK_COLORSPACE_RGB,FALSE,8,pix->w,pix->h,pix->stride);
        g_bytes_unref(bytes);p->page=number;
    }
    fz_always(ctx) {fz_drop_pixmap(ctx,pix);fz_drop_page(ctx,(fz_page *)page);}
    fz_catch(ctx) fz_rethrow(ctx);
}

static gboolean show_page(Pane *p,const char *path,int number,Screen *s)
{
    if(p->image && p->page==number) return TRUE;
    fz_context *ctx=fz_new_context(NULL,NULL,FZ_STORE_DEFAULT);
    if(!ctx) return FALSE;
    pdf_document *doc=NULL;fz_var(doc);
    fz_try(ctx) {
        doc=pdf_open_document(ctx,path);render_page(p,ctx,doc,number);
    }
    fz_always(ctx) pdf_drop_document(ctx,doc);
    fz_catch(ctx) message(s,fz_caught_message(ctx));
    fz_drop_context(ctx);
    return p->image!=NULL;
}

static void preview(Screen *s)
{
    ReviewRow *r=current(s);
    if(!r || s->updating) return;
    int cp=gtk_spin_button_get_value_as_int(spin(s->page));
    if(!show_page(&s->old,s->plan->b,r->page,s) || !show_page(&s->new,s->plan->c,cp,s)) {
        gtk_widget_set_sensitive(s->confirm,FALSE);return;
    }
    s->old.mark=r->source;s->new.passage=fz_empty_rect;
    int selected=gtk_combo_box_get_active(GTK_COMBO_BOX(s->choices));
    if(r->choices && selected>=0 && (guint)selected<r->choices->len) {
        LocalChoice v=g_array_index(r->choices,LocalChoice,selected);
        if(v.page==cp) s->new.passage=v.passage;
    }
    float dx=gtk_spin_button_get_value(spin(s->x))-r->source.x0;
    float dy=gtk_spin_button_get_value(spin(s->y))-r->source.y0;
    s->new.mark=!strcmp(r->kind,"Body")?r->destination:fz_translate_rect(r->source,dx,dy);
    if(!strcmp(r->kind,"Visual")) s->new.mark=fz_translate_rect(r->destination,
        gtk_spin_button_get_value(spin(s->x))-r->destination.x0,
        gtk_spin_button_get_value(spin(s->y))-r->destination.y0);
    gtk_widget_queue_draw(s->old.area);gtk_widget_queue_draw(s->new.area);
    gtk_widget_set_sensitive(s->confirm,strcmp(r->kind,"Page") && strcmp(r->kind,"Body") &&
        strcmp(r->reason,"unsupported-type-or-properties") && fz_contains_rect(s->new.bounds,s->new.mark));
}
static void changed(GtkWidget *unused,gpointer data){(void)unused;preview(data);}
static gboolean click_target(GtkWidget *w,GdkEventButton *event,gpointer data)
{
    (void)w;Screen *s=data;Pane *p=&s->new;
    if(s->bg.job || event->button!=1 || !current(s) || p->scale<=0) return FALSE;
    double x=(event->x-p->left)/p->scale+p->bounds.x0;
    double y=(event->y-p->top)/p->scale+p->bounds.y0;
    if(x<p->bounds.x0 || x>p->bounds.x1 || y<p->bounds.y0 || y>p->bounds.y1) return FALSE;
    s->updating=TRUE;gtk_spin_button_set_value(spin(s->x),x);s->updating=FALSE;
    gtk_spin_button_set_value(spin(s->y),y);preview(s);return TRUE;
}

/* Draw the selected annotation on transparent pixels so the target page
   stays visible. MuPDF stores premultiplied samples; GdkPixbuf expects
   straight RGBA. An absent appearance still has a position outline. */
static GdkPixbuf *appearance(Screen *s,ReviewRow *row)
{
    if(!row->object || !strcmp(row->reason,"possible-duplicate")) return NULL;
    fz_context *ctx=fz_new_context(NULL,NULL,FZ_STORE_DEFAULT);
    if(!ctx) return NULL;
    pdf_document *doc=NULL;pdf_page *page=NULL;fz_pixmap *pix=NULL;GdkPixbuf *image=NULL;
    fz_var(doc);fz_var(page);fz_var(pix);fz_var(image);
    fz_try(ctx) {
        doc=pdf_open_document(ctx,s->plan->b);page=pdf_load_page(ctx,doc,row->page-1);
        pdf_annot *a=pdf_first_annot(ctx,page);
        while(a && pdf_to_num(ctx,pdf_annot_obj(ctx,a))!=row->object) a=pdf_next_annot(ctx,a);
        float edge=fmaxf(row->source.x1-row->source.x0,row->source.y1-row->source.y0);
        if(a && edge>0) {
            float zoom=fminf(2,1000/edge);
            pix=pdf_new_pixmap_from_annot(ctx,a,fz_scale(zoom,zoom),fz_device_rgb(ctx),NULL,1);
            if(pix->n==4 && pix->w && pix->h) {
                for(int y=0;y<pix->h;++y) {
                    unsigned char *p=pix->samples+y*pix->stride;
                    for(int x=0;x<pix->w;++x,p+=4)
                        if(p[3] && p[3]!=255) for(int j=0;j<3;++j) p[j]=MIN(255,p[j]*255/p[3]);
                }
                GBytes *bytes=g_bytes_new(pix->samples,(gsize)pix->stride*pix->h);
                image=gdk_pixbuf_new_from_bytes(bytes,GDK_COLORSPACE_RGB,TRUE,8,pix->w,pix->h,pix->stride);
                g_bytes_unref(bytes);
            }
        }
    }
    fz_always(ctx) {fz_drop_pixmap(ctx,pix);fz_drop_page(ctx,(fz_page *)page);pdf_drop_document(ctx,doc);}
    fz_catch(ctx) message(s,fz_caught_message(ctx));
    fz_drop_context(ctx);return image;
}

static const char *reason_label(const char *reason)
{
    if(!strcmp(reason,"image-aligned-residual")) return "이미지 대응·배율 보정 후 남은 필기/본문 차이";
    if(!strcmp(reason,"image-residuals-too-many")) return "이미지 대응 완료; 잔여 차이가 많아 영역 검수 필요";
    if(!strcmp(reason,"local-translation")) return "주변 구절·문맥 및 지역 렌더의 단일 평행이동 일치";
    if(!strcmp(reason,"local-nearby-only")) return "근처 본문만 발견되어 Ink와의 관계를 확인해야 함";
    if(!strcmp(reason,"local-vendor-geometry")) return "앱 전용 획 끝 좌표의 이동 미검증";
    if(!strcmp(reason,"local-reflow")) return "줄바꿈 또는 글자 배치가 달라 획 전체를 같은 양만큼 옮길 수 없음";
    if(!strcmp(reason,"local-multiple")) return "같은 참고 구절이 여러 위치에 있음";
    if(!strcmp(reason,"local-context-uncertain")) return "참고 구절은 있으나 앞뒤 문맥 또는 고유성 근거 부족";
    if(!strcmp(reason,"local-region-changed")) return "필기 주변 모양 또는 페이지 변환이 달라짐";
    if(!strcmp(reason,"local-target-missing")) return "참고 구절이 변경되었거나 대응 위치가 없음";
    if(!strcmp(reason,"local-no-reference")) return "필기와 겹치는 참고 본문 없음";
    if(!strcmp(reason,"local-page-uncertain")) return "F1 페이지 대응이 불확실함";
    if(!strcmp(reason,"translated-identical-body")) return "동일한 본문의 평행 이동 확인";
    if(!strcmp(reason,"outside-page")) return "이동 위치가 대상 페이지 밖";
    if(!strcmp(reason,"unique-identical-page")) return "본문과 배치가 일치하는 유일한 페이지";
    if(!strcmp(reason,"no-page-match")) return "대응 페이지를 찾지 못함";
    if(!strcmp(reason,"body-changed")) return "본문 위치 또는 모양 변경";
    if(!strcmp(reason,"ambiguous-page")) return "같은 내용의 페이지가 여러 개";
    if(!strcmp(reason,"possible-duplicate")) return "대상에 같은 위치의 주석이 있음";
    if(!strcmp(reason,"unsupported-type-or-properties")) return "미지원 주석 유형 또는 속성";
    if(!strcmp(reason,"f1-text-change")) return "F1 대응 페이지의 본문 변경";
    if(!strcmp(reason,"f1-layout-change")) return "F1 대응 페이지의 배치 변경";
    if(!strcmp(reason,"unexplained-after-text-comparison")) return "별도 주석과 F1에서 설명된 글자 차이를 제외해도 남는 영역";
    if(!strcmp(reason,"body-or-note-difference")) return "본문 또는 필기 차이 후보";
    return "페이지 수동 확인 필요";
}

static void choose_location(GtkComboBox *box,gpointer data)
{
    Screen *s=data;ReviewRow *r=current(s);int i=gtk_combo_box_get_active(box);
    if(s->updating || !r || !r->choices || i<0 || (guint)i>=r->choices->len) return;
    LocalChoice v=g_array_index(r->choices,LocalChoice,i);
    s->updating=TRUE;
    gtk_spin_button_set_value(spin(s->page),v.page);
    gtk_spin_button_set_value(spin(s->x),v.origin.x);gtk_spin_button_set_value(spin(s->y),v.origin.y);
    s->updating=FALSE;preview(s);
}

static void select_row(GtkTreeSelection *sel,gpointer data)
{
    Screen *s=data;GtkTreeIter iter;GtkTreeModel *model=NULL;
    if(!gtk_tree_selection_get_selected(sel,&model,&iter)) {s->selected=-1;return;}
    gtk_tree_model_get(model,&iter,0,&s->selected,-1);
    if(gtk_stack_get_visible_child(GTK_STACK(s->stack))!=s->detail) return;
    ReviewRow *r=current(s);
    if(!r) return;
    s->updating=TRUE;
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(s->choices));
    for(guint i=0;r->choices && i<r->choices->len;i++) {
        LocalChoice v=g_array_index(r->choices,LocalChoice,i);
        char *label=g_strdup_printf("C %d쪽 (%.1f, %.1f) · 문맥 %d자 · %s",v.page,v.origin.x,v.origin.y,v.context,compare_kind(v.f1_kind));
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(s->choices),label);g_free(label);
        if(v.page==r->chosen_page && v.origin.x==r->chosen_origin.x && v.origin.y==r->chosen_origin.y)
            gtk_combo_box_set_active(GTK_COMBO_BOX(s->choices),i);
    }
    gtk_widget_set_sensitive(s->choices,r->choices && r->choices->len);
    gtk_spin_button_set_value(spin(s->page),r->chosen_page?r->chosen_page:MIN(r->page,s->plan->c_pages));
    gtk_spin_button_set_value(spin(s->x),r->chosen_origin.x);
    gtk_spin_button_set_value(spin(s->y),r->chosen_origin.y);
    s->updating=FALSE;
    char *detail=g_strdup_printf("B %d쪽 · %s · 객체 %d · C 후보 %d (0은 미지정) · %s%s%s",
                                 r->page,r->kind,r->object,r->candidate,reason_label(r->reason),
                                 r->reference?" · Ink 주변 참고 본문: ":"",r->reference?r->reference:"");
    if(!strcmp(r->kind,"Body")) {
        char *evidence=g_strdup_printf("%s · %s",detail,r->memo);g_free(detail);detail=evidence;
    } else if(!strcmp(r->kind,"Visual")) {
        char *evidence=g_strconcat(detail," · ",r->memo," · 채택하면 선택 영역을 배경과 함께 새 PDF 본문에 넣습니다.",NULL);
        g_free(detail);detail=evidence;
    }
    message(s,detail);g_free(detail);
    g_clear_object(&s->new.overlay);s->new.overlay=appearance(s,r);
    gboolean visual=!strcmp(r->kind,"Visual");
    gtk_button_set_label(GTK_BUTTON(s->confirm),visual?"필기로 채택":"위치 확정");
    gtk_button_set_label(GTK_BUTTON(s->hold),visual?"후보 제외":"보류");
    gtk_widget_set_sensitive(s->hold,strcmp(r->kind,"Body")!=0);preview(s);
}

static void decide(GtkButton *button,gpointer data)
{
    Screen *s=data;ReviewRow *r=current(s);
    if(!r) return;
    Decision decision=GTK_WIDGET(button)==s->hold?HELD:CONFIRMED;
    if(decision==HELD && !strcmp(r->kind,"Visual")) decision=EXCLUDED;
    fz_point origin=fz_make_point(gtk_spin_button_get_value(spin(s->x)),gtk_spin_button_get_value(spin(s->y)));
    if(!plan_decide(s->plan,s->selected,decision,gtk_spin_button_get_value_as_int(spin(s->page)),origin)) {
        message(s,!strcmp(r->reason,"possible-duplicate")?
            "같은 위치에 기존 주석이 있습니다. 위치를 변경하거나 보류하세요.":
            "선택한 항목의 대상 페이지와 위치를 확인하세요.");return;
    }
    GtkTreeIter iter;
    if(gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(s->tree)),NULL,&iter))
        gtk_list_store_set(s->list,&iter,3,state(r),-1);
    review_counts(s);
    message(s,r->decision==EXCLUDED?"후보를 제외했습니다. 저장하면 보고서에 기록됩니다.":r->decision==HELD?"보류했습니다. 저장 시 보고서에 남습니다.":"확정했습니다. 결과 저장을 눌러 PDF에 반영하세요.");
}

static void reset(Screen *s)
{
    page_review_bind(&s->pages,NULL,0);
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(s->choices));gtk_widget_set_sensitive(s->choices,FALSE);
    s->selected=-1;gtk_list_store_clear(s->list);
    plan_free(s->plan);s->plan=NULL;review_counts(s);
    g_clear_object(&s->new.overlay);clear_pane(&s->old);clear_pane(&s->new);
    gtk_widget_set_sensitive(s->confirm,FALSE);gtk_widget_set_sensitive(s->hold,FALSE);
    gtk_widget_set_sensitive(s->save,FALSE);
}
static void input_changed(GtkWidget *unused,gpointer data)
{
    (void)unused;Screen *s=data;
    if(s->bg.job) return;
    ++s->bg.generation;reset(s);message(s,"비교·이전은 구 자료와 새 자료를, 복습은 필기본 B를 선택하세요.");
}

static void finished(Screen *s,Job *job)
{
    if(job->out) {
        s->plan=g_steal_pointer(&job->plan);
        char *msg=job->save_result==1?g_strdup(s->plan->last_error?s->plan->last_error:"저장 실패. 새 출력 이름과 폴더 권한을 확인하세요."):
            g_strdup_printf("PDF 저장 완료 · %d개 이전 · %d개 보류 · %s",
                s->plan->saved_placed,s->plan->saved_review+s->plan->saved_visual+s->plan->saved_archived,job->out);
        message(s,msg);g_free(msg);return;
    }
    if(job->error) {message(s,job->error);return;}
    if(job->compare) {
        message(s,"자료 비교 완료");
        compare_dialog(GTK_WINDOW(s->window),job->comparison);return;
    }
    reset(s);
    s->plan=g_steal_pointer(&job->plan);s->plan->embed_visuals=TRUE;review_counts(s);
    gtk_stack_set_visible_child(GTK_STACK(s->stack),s->pages.box);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s->pages.filter),FALSE);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s->pages.visible),TRUE);
    page_review_bind(&s->pages,s->plan,0);
    message(s,"포함된 필기를 바로 저장하거나 확인 필요한 쪽을 살펴보세요.");
    gtk_spin_button_set_range(spin(s->page),1,MAX(1,s->plan->c_pages));
    gtk_widget_set_sensitive(s->save,TRUE);
    if(!s->plan->rows->len) {
        if(s->plan->b_pages) show_page(&s->old,s->plan->b,1,s);
        if(s->plan->c_pages) show_page(&s->new,s->plan->c,1,s);
        message(s,"검수 대상이 없습니다.");
    }
}
static gboolean poll_job(gpointer data)
{
    Screen *s=data;
    Job *j=s->bg.job;
    WorkStatus status=work_status(&j->work);
    if(!status.finished) {
        char *label=status.cancel_requested?g_strdup("취소 요청 처리 중"):
            status.total?g_strdup_printf("%s · %d/%d쪽",status.stage,status.done,status.total):g_strdup(status.stage);
        gtk_progress_bar_set_text(GTK_PROGRESS_BAR(s->progress),label);
        g_free(label);
        if(status.total) gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(s->progress),(double)status.done/status.total);
        else gtk_progress_bar_pulse(GTK_PROGRESS_BAR(s->progress));
        gtk_widget_set_sensitive(s->cancel,!status.cancel_requested && !status.committing);
        return G_SOURCE_CONTINUE;
    }
    s->bg.poll=0;
    j=background_finish(&s->bg);
    gtk_widget_hide(s->progress);gtk_widget_hide(s->cancel);
    gtk_widget_set_sensitive(s->bar,TRUE);
    gtk_widget_set_sensitive(s->stack,TRUE);gtk_widget_set_sensitive(s->switcher,TRUE);
    gtk_widget_set_sensitive(s->middle,TRUE);gtk_widget_set_sensitive(s->tools,TRUE);
    if(j) {finished(s,j);job_free(j);}
    else message(s,"분석을 취소했습니다.");
    return G_SOURCE_REMOVE;
}

static void cancel_job(GtkButton *button,gpointer data)
{
    Screen *s=data;
    if(!s->bg.job) return;
    background_cancel(&s->bg);
    gtk_widget_set_sensitive(GTK_WIDGET(button),FALSE);
}

static void start(Screen *s,Job *j)
{
    if(j->out) j->plan=g_steal_pointer(&s->plan);
    int rc=background_start(&s->bg,j);
    if(rc) {
        if(j->out) s->plan=g_steal_pointer(&j->plan);
        message(s,g_strerror(rc));job_free(j);return;
    }
    gtk_widget_set_sensitive(s->bar,FALSE);
    gtk_widget_set_sensitive(s->stack,FALSE);gtk_widget_set_sensitive(s->switcher,FALSE);
    gtk_widget_set_sensitive(s->middle,!j->out);gtk_widget_set_sensitive(s->tools,FALSE);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(s->progress),"작업 시작");
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(s->progress),0);
    gtk_widget_show(s->progress);gtk_widget_show(s->cancel);gtk_widget_set_sensitive(s->cancel,TRUE);
    s->bg.poll=g_timeout_add(60,poll_job,s);
}
static void analyze(GtkButton *button,gpointer data)
{
    Screen *s=data;
    if(s->bg.job) return;
    Job *j=g_new0(Job,1);
    j->compare=GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button),"compare"));
    j->b=gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(s->file_b));
    j->c=gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(s->file_c));
    if(!j->b || !j->c) {job_free(j);message(s,"B와 C를 모두 선택하세요.");return;}
    start(s,j);
}
static void save(GtkButton *button,gpointer data)
{
    (void)button;Screen *s=data;
    if(s->bg.job || !s->plan) return;
    gboolean any=FALSE;
    for(guint i=0;i<s->plan->rows->len;i++)
        if(review_included(&g_array_index(s->plan->rows,ReviewRow,i))) {any=TRUE;break;}
    if(!any) {
        GtkWidget *notice=gtk_message_dialog_new(GTK_WINDOW(s->window),GTK_DIALOG_MODAL,
            GTK_MESSAGE_QUESTION,GTK_BUTTONS_NONE,"포함된 필기가 0개입니다.");
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(notice),
            "확인 필요한 후보를 선택하거나 필기 추가 없이 새 자료를 PDF로 저장할 수 있습니다.");
        gtk_dialog_add_buttons(GTK_DIALOG(notice),"검토로 돌아가기",GTK_RESPONSE_CANCEL,
                               "필기 없이 PDF 저장",GTK_RESPONSE_ACCEPT,NULL);
        int answer=gtk_dialog_run(GTK_DIALOG(notice));gtk_widget_destroy(notice);
        if(answer!=GTK_RESPONSE_ACCEPT) return;
    }
    GtkWidget *dialog=gtk_file_chooser_dialog_new("새 결과 PDF 저장",GTK_WINDOW(s->window),
        GTK_FILE_CHOOSER_ACTION_SAVE,"취소",GTK_RESPONSE_CANCEL,"저장",GTK_RESPONSE_ACCEPT,NULL);
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dialog),"NoteBridge-result.pdf");
    if(gtk_dialog_run(GTK_DIALOG(dialog))==GTK_RESPONSE_ACCEPT) {
        Job *j=g_new0(Job,1);j->out=gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
        start(s,j);
    }
    gtk_widget_destroy(dialog);
}
static void window_destroyed(GtkWidget *window,gpointer data)
{
    (void)window;
    Screen *s=data;
    background_close(&s->bg);
    gtk_main_quit();
}
static GtkWidget *pack(GtkWidget *box,GtkWidget *w,gboolean grow)
{
    gtk_box_pack_start(GTK_BOX(box),w,grow,grow,3); return w;
}
static GtkWidget *file_choice(GtkWidget *box,const char *label)
{
    pack(box,gtk_label_new(label),FALSE);
    GtkWidget *w=pack(box,gtk_file_chooser_button_new(label,GTK_FILE_CHOOSER_ACTION_OPEN),TRUE);
    GtkFileFilter *filter=gtk_file_filter_new();gtk_file_filter_set_name(filter,"PDF");
    gtk_file_filter_add_mime_type(filter,"application/pdf");gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(w),filter);
    return w;
}
void make_pane(GtkWidget *box,const char *label,Pane *p)
{
    GtkWidget *col=pack(box,gtk_box_new(GTK_ORIENTATION_VERTICAL,2),TRUE);
    pack(col,gtk_label_new(label),FALSE);
    p->area=pack(col,gtk_drawing_area_new(),TRUE);
    gtk_widget_set_size_request(p->area,180,220);
    g_signal_connect(p->area,"draw",G_CALLBACK(draw),p);
}
static void page_decision_changed(gpointer data)
{
    Screen *s=data;review_counts(s);
}
static void mode_changed(GObject *object,GParamSpec *property,gpointer data)
{
    (void)object;(void)property;Screen *s=data;
    if(!s->plan || s->bg.job) return;
    if(gtk_stack_get_visible_child(GTK_STACK(s->stack))==s->pages.box) {
        ReviewRow *row=current(s);
        page_review_bind(&s->pages,s->plan,row?review_target(row):s->pages.key);
        message(s,"포함된 필기를 바로 저장하거나 확인 필요한 쪽을 살펴보세요.");
        return;
    }
    GtkTreeIter it,selected;
    GtkTreeSelection *selection=gtk_tree_view_get_selection(GTK_TREE_VIEW(s->tree));
    gboolean found=FALSE,found_pending=FALSE;
    int key=s->pages.key;
    gtk_list_store_clear(s->list);
    for(guint i=0;i<s->plan->rows->len;i++) {
        ReviewRow *r=&g_array_index(s->plan->rows,ReviewRow,i);
        if(review_target(r)!=key) continue;
        gtk_list_store_append(s->list,&it);
        gtk_list_store_set(s->list,&it,0,(int)i,1,r->page,2,!strcmp(r->kind,"Body")?"본문·배치":!strcmp(r->kind,"Visual")?"시각 후보":r->kind,3,state(r),4,r->object,-1);
        if(!found || (!found_pending && review_needs_attention(r))) {
            selected=it;found=TRUE;found_pending=review_needs_attention(r);
        }
    }
    char heading[160];
    if(key>0) g_snprintf(heading,sizeof heading,"새 자료 %d쪽 · 개별 조정",key);
    else if(key<0) g_snprintf(heading,sizeof heading,"구 자료 %d쪽 · 대상 미정", -key);
    else g_strlcpy(heading,"페이지별 검토에서 조정할 쪽을 선택하세요.",sizeof heading);
    gtk_label_set_text(GTK_LABEL(s->detail_heading),heading);
    if(found) {
        gtk_tree_selection_select_iter(selection,&selected);
        GtkTreePath *path=gtk_tree_model_get_path(GTK_TREE_MODEL(s->list),&selected);
        gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(s->tree),path,NULL,FALSE,0,0);gtk_tree_path_free(path);
    } else {
        clear_pane(&s->old);clear_pane(&s->new);
        gtk_widget_set_sensitive(s->confirm,FALSE);gtk_widget_set_sensitive(s->hold,FALSE);
        message(s,heading);
    }
    select_row(selection,s);
}
static void open_study(GtkButton *unused,gpointer data)
{
    (void)unused;
    Screen *s=data;
    char *b=gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(s->file_b));
    if(b) study_dialog(GTK_WINDOW(s->window),b);
    else message(s,"검색할 필기본 B를 선택하세요.");
    g_free(b);
}
int review_gui(const char *b,const char *c)
{
    if(!gtk_init_check(NULL,NULL)) {g_printerr("GTK 디스플레이 연결 실패\n");return 1;}
    Screen s={.selected=-1};
    s.window=gtk_window_new(GTK_WINDOW_TOPLEVEL);gtk_window_set_title(GTK_WINDOW(s.window),"NoteBridge 필기 검수");
    gtk_window_set_default_size(GTK_WINDOW(s.window),1180,690);
    s.content=gtk_box_new(GTK_ORIENTATION_VERTICAL,5);gtk_container_add(GTK_CONTAINER(s.window),s.content);
    GtkWidget *bar=s.bar=pack(s.content,gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4),FALSE);
    s.file_b=file_choice(bar,"구 자료 / 필기본 B");s.file_c=file_choice(bar,"새 자료 C");
    GtkWidget *go=pack(bar,gtk_button_new_with_label("필기 이전 분석"),FALSE);
    GtkWidget *compare=pack(bar,gtk_button_new_with_label("자료 비교"),FALSE);
    g_object_set_data(G_OBJECT(compare),"compare",GINT_TO_POINTER(TRUE));
    g_signal_connect(compare,"clicked",G_CALLBACK(analyze),&s);
    GtkWidget *notes=pack(bar,gtk_button_new_with_label("필기 검색·복습"),FALSE);
    g_signal_connect(notes,"clicked",G_CALLBACK(open_study),&s);
    s.save=pack(bar,gtk_button_new_with_label("추천 필기 저장"),FALSE);
    GtkWidget *activity=pack(s.content,gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4),FALSE);
    s.progress=pack(activity,gtk_progress_bar_new(),TRUE);
    gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(s.progress),TRUE);
    s.cancel=pack(activity,gtk_button_new_with_label("작업 취소"),FALSE);
    gtk_widget_set_no_show_all(s.progress,TRUE);gtk_widget_set_no_show_all(s.cancel,TRUE);
    g_signal_connect(s.cancel,"clicked",G_CALLBACK(cancel_job),&s);
    s.counts=pack(s.content,gtk_label_new(""),FALSE);
    s.switcher=pack(s.content,gtk_stack_switcher_new(),FALSE);
    s.stack=pack(s.content,gtk_stack_new(),TRUE);gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(s.switcher),GTK_STACK(s.stack));
    page_review_init(&s.pages,page_decision_changed,&s);
    gtk_stack_add_titled(GTK_STACK(s.stack),s.pages.box,"pages","페이지별 검토");
    s.detail=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);gtk_stack_add_titled(GTK_STACK(s.stack),s.detail,"items","개별 조정");
    s.detail_heading=pack(s.detail,gtk_label_new(""),FALSE);
    GtkWidget *middle=s.middle=pack(s.detail,gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4),TRUE);
    s.list=gtk_list_store_new(5,G_TYPE_INT,G_TYPE_INT,G_TYPE_STRING,G_TYPE_STRING,G_TYPE_INT);
    s.tree=gtk_tree_view_new_with_model(GTK_TREE_MODEL(s.list));
    gtk_tree_view_set_search_column(GTK_TREE_VIEW(s.tree),4);
    const char *titles[]={"B쪽","유형","상태","객체"};
    for(int i=0;i<4;++i)
        gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(s.tree),-1,titles[i],gtk_cell_renderer_text_new(),"text",i+1,NULL);
    GtkWidget *scroll=pack(middle,gtk_scrolled_window_new(NULL,NULL),FALSE);
    gtk_widget_set_size_request(scroll,230,200);gtk_container_add(GTK_CONTAINER(scroll),s.tree);
    make_pane(middle,"기존 필기본 B",&s.old);make_pane(middle,"새 자료 C · 후보 미리보기 (클릭으로 좌상단 지정)",&s.new);
    GtkWidget *tools=s.tools=pack(s.detail,gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4),FALSE);
    s.choices=pack(tools,gtk_combo_box_text_new(),FALSE);
    gtk_widget_set_sensitive(s.choices,FALSE);
    g_signal_connect(s.choices,"changed",G_CALLBACK(choose_location),&s);
    GtkWidget **inputs[]={&s.page,&s.x,&s.y};
    const char *labels[]={"대상 쪽","X (pt)","Y (pt)"};
    for(int i=0;i<3;++i) {
        pack(tools,gtk_label_new(labels[i]),FALSE);
        *inputs[i]=pack(tools,gtk_spin_button_new_with_range(i? -100000:1,i?100000:1,i?.1:1),FALSE);
        if(i) gtk_spin_button_set_digits(spin(*inputs[i]),3);
        g_signal_connect(*inputs[i],"value-changed",G_CALLBACK(changed),&s);
    }
    s.confirm=pack(tools,gtk_button_new_with_label("위치 확정"),FALSE);
    s.hold=pack(tools,gtk_button_new_with_label("보류"),FALSE);
    s.message=pack(s.content,gtk_label_new("비교·이전은 구 자료와 새 자료를, 복습은 필기본 B를 선택하세요."),FALSE);
    gtk_label_set_line_wrap(GTK_LABEL(s.message),TRUE);
    g_signal_connect(s.file_b,"file-set",G_CALLBACK(input_changed),&s);
    g_signal_connect(s.file_c,"file-set",G_CALLBACK(input_changed),&s);
    g_signal_connect(go,"clicked",G_CALLBACK(analyze),&s);g_signal_connect(s.save,"clicked",G_CALLBACK(save),&s);
    g_signal_connect(s.confirm,"clicked",G_CALLBACK(decide),&s);g_signal_connect(s.hold,"clicked",G_CALLBACK(decide),&s);
    g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(s.tree)),"changed",G_CALLBACK(select_row),&s);
    gtk_widget_add_events(s.new.area,GDK_BUTTON_PRESS_MASK);
    g_signal_connect(s.new.area,"button-press-event",G_CALLBACK(click_target),&s);
    g_signal_connect(s.window,"destroy",G_CALLBACK(window_destroyed),&s);
    g_signal_connect(s.stack,"notify::visible-child",G_CALLBACK(mode_changed),&s);
    reset(&s);gtk_widget_show_all(s.window);
    if(b && c) {
        char *bp=g_canonicalize_filename(b,NULL),*cp=g_canonicalize_filename(c,NULL);
        gtk_file_chooser_set_filename(GTK_FILE_CHOOSER(s.file_b),bp);
        gtk_file_chooser_set_filename(GTK_FILE_CHOOSER(s.file_c),cp);
        Job *j=g_new0(Job,1);j->b=bp;j->c=cp;start(&s,j);
    }
    if(b && !c) {
        char *bp=g_canonicalize_filename(b,NULL);
        gtk_file_chooser_set_filename(GTK_FILE_CHOOSER(s.file_b),bp);
        study_dialog(GTK_WINDOW(s.window),bp);g_free(bp);
    }
    gtk_main();
    page_review_drop(&s.pages);
    g_clear_object(&s.old.image);g_clear_object(&s.new.image);g_clear_object(&s.new.overlay);g_object_unref(s.list);plan_free(s.plan);
    return 0;
}
