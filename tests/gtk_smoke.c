#include <gtk/gtk.h>
#include <stdio.h>
static gboolean finish(gpointer unused)
{
    (void)unused;
    gtk_main_quit();
    return G_SOURCE_REMOVE;
}

int main(int argc,char **argv)
{
    if(!gtk_init_check(&argc,&argv)) {
        fputs("GTK 3: 디스플레이에 연결할 수 없습니다.\n",stderr);
        return 1;
    }
    GtkWidget *window=gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window),"NoteBridge GTK 연결 확인");
    gtk_container_add(GTK_CONTAINER(window),gtk_label_new("NoteBridge GTK 연결 확인"));
    gtk_widget_show_all(window);
    gdk_display_sync(gtk_widget_get_display(window));
    int mapped=gtk_widget_get_mapped(window);
    g_timeout_add(1200,finish,NULL);
    gtk_main();
    gtk_widget_destroy(window);
    puts(mapped ? "GTK 3: 창 매핑 성공" : "GTK 3: 창 매핑 실패");
    return !mapped;
}
