// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * apencore-services - GUI front end for apencore-init's service supervisor.
 */
#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "apencore_ui.h"
#include "apencore_ipc.h"

static GtkWidget *win, *tree, *log_view, *detail_label, *message_label;
static GtkListStore *store;
static char selected[64];
static gboolean suppress_selection;

static void set_message(const char *text, gboolean error)
{
    GtkStyleContext *ctx = gtk_widget_get_style_context(message_label);
    gtk_style_context_remove_class(ctx, "error");
    gtk_style_context_remove_class(ctx, "success");
    gtk_style_context_add_class(ctx, error ? "error" : "success");
    gtk_label_set_text(GTK_LABEL(message_label), text);
}

static void refresh_logs(void)
{
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(log_view));
    if (!selected[0]) {
        gtk_text_buffer_set_text(buf, "Select a service to inspect its state and log output.", -1);
        gtk_label_set_text(GTK_LABEL(detail_label), "No service selected.");
        return;
    }
    char req[128];
    snprintf(req, sizeof(req), "LOGS %s 200", selected);
    char *resp = apencore_init_rpc(req);
    char err[256];
    if (!resp) {
        gtk_text_buffer_set_text(buf, "apencore-init is not reachable.", -1);
        return;
    }
    if (apencore_rpc_ok(resp, err, sizeof(err))) {
        const char *body = strchr(resp, '\n');
        gtk_text_buffer_set_text(buf, body ? body + 1 : "", -1);
        GtkTextIter end;
        gtk_text_buffer_get_end_iter(buf, &end);
        gtk_text_buffer_place_cursor(buf, &end);
        GtkTextMark *mark = gtk_text_buffer_get_insert(buf);
        gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(log_view), mark);
    } else {
        gtk_text_buffer_set_text(buf, err, -1);
    }
    free(resp);

    snprintf(req, sizeof(req), "STATUS %s", selected);
    resp = apencore_init_rpc(req);
    if (resp && apencore_rpc_ok(resp, err, sizeof(err))) {
        char state[64], pid[32], typ[32], restart[32], exec[512];
        apencore_kv(resp, "state", state, sizeof(state));
        apencore_kv(resp, "pid", pid, sizeof(pid));
        apencore_kv(resp, "type", typ, sizeof(typ));
        apencore_kv(resp, "restart", restart, sizeof(restart));
        apencore_kv(resp, "exec", exec, sizeof(exec));
        char text[1024];
        snprintf(text, sizeof(text), "%s   ·   state %s   ·   pid %s   ·   type %s   ·   restart %s\n%s",
                 selected, state, pid, typ, restart, exec);
        gtk_label_set_text(GTK_LABEL(detail_label), text);
    }
    free(resp);
}

static void refresh_list(void)
{
    char *resp = apencore_init_rpc("LIST");
    char err[256];
    if (!resp || !apencore_rpc_ok(resp, err, sizeof(err))) {
        gtk_label_set_text(GTK_LABEL(detail_label), resp ? err : "apencore-init is not reachable.");
        free(resp);
        return;
    }
    suppress_selection = TRUE;
    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tree));
    gtk_list_store_clear(store);
    char *line = strchr(resp, '\n');
    if (line)
        line++;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl)
            *nl = '\0';
        if (strncmp(line, "SERVICE\t", 8) == 0) {
            char *fields[6] = { NULL };
            int nf = 0;
            char *p = line;
            while (nf < 6) {
                fields[nf++] = p;
                char *tab = strchr(p, '\t');
                if (!tab)
                    break;
                *tab = '\0';
                p = tab + 1;
            }
            if (nf >= 6) {
                GtkTreeIter iter;
                gtk_list_store_append(store, &iter);
                gtk_list_store_set(store, &iter, 0, fields[1], 1, fields[2],
                                   2, fields[3], 3, fields[4], 4, fields[5], -1);
                if (selected[0] && strcmp(fields[1], selected) == 0) {
                    GtkTreePath *path = gtk_tree_model_get_path(GTK_TREE_MODEL(store), &iter);
                    gtk_tree_selection_select_iter(sel, &iter);
                    gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(tree), path, NULL, FALSE, 0, 0);
                    gtk_tree_path_free(path);
                }
            }
        }
        if (!nl)
            break;
        line = nl + 1;
    }
    gboolean have_sel = gtk_tree_selection_get_selected(sel, NULL, NULL);
    if (!have_sel)
        selected[0] = '\0';
    suppress_selection = FALSE;
    free(resp);
}

static gboolean on_tick(gpointer data)
{
    (void)data;
    refresh_list();
    refresh_logs();
    return G_SOURCE_CONTINUE;
}

static void on_selection_changed(GtkTreeSelection *sel, gpointer data)
{
    (void)sel;
    (void)data;
    if (suppress_selection)
        return;
    GtkTreeModel *model;
    GtkTreeIter iter;
    if (!gtk_tree_selection_get_selected(sel, &model, &iter)) {
        selected[0] = '\0';
    } else {
        char *name = NULL;
        gtk_tree_model_get(model, &iter, 0, &name, -1);
        if (name) {
            snprintf(selected, sizeof(selected), "%s", name);
            g_free(name);
        }
    }
    refresh_logs();
}

static void service_action(const char *action, const char *label)
{
    if (!selected[0]) {
        set_message("Select a service first.", TRUE);
        return;
    }
    char req[128];
    snprintf(req, sizeof(req), "%s %s", action, selected);
    char *resp = apencore_init_rpc(req);
    char err[256];
    if (!resp) {
        set_message("apencore-init is not reachable.", TRUE);
        return;
    }
    if (apencore_rpc_ok(resp, err, sizeof(err))) {
        char text[160];
        snprintf(text, sizeof(text), "%s: %s requested.", selected, label);
        set_message(text, FALSE);
    } else {
        set_message(err, TRUE);
    }
    free(resp);
    refresh_list();
    refresh_logs();
}

static void on_start(GtkButton *b, gpointer d) { (void)b; (void)d; service_action("START", "start"); }
static void on_stop(GtkButton *b, gpointer d) { (void)b; (void)d; service_action("STOP", "stop"); }
static void on_restart(GtkButton *b, gpointer d) { (void)b; (void)d; service_action("RESTART", "restart"); }

int main(int argc, char **argv)
{
    gtk_init(&argc, &argv);
    apencore_ui_init();

    win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    apencore_ui_window(GTK_WINDOW(win), "ApenCoreOS Services", 1000, 700);
    gtk_window_set_titlebar(GTK_WINDOW(win),
                            apencore_ui_header("Services", "Supervisor · apencore-init"));
    g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(root), 14);
    gtk_container_add(GTK_CONTAINER(win), root);

    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *start = gtk_button_new_with_label("Start");
    apencore_ui_class(start, "suggested-action");
    GtkWidget *stop = gtk_button_new_with_label("Stop");
    apencore_ui_class(stop, "destructive-action");
    GtkWidget *restart = gtk_button_new_with_label("Restart");
    GtkWidget *refresh = gtk_button_new_with_label("Refresh");
    g_signal_connect(start, "clicked", G_CALLBACK(on_start), NULL);
    g_signal_connect(stop, "clicked", G_CALLBACK(on_stop), NULL);
    g_signal_connect(restart, "clicked", G_CALLBACK(on_restart), NULL);
    g_signal_connect_swapped(refresh, "clicked", G_CALLBACK(on_tick), NULL);
    gtk_box_pack_start(GTK_BOX(bar), start, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), stop, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), restart, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), refresh, FALSE, FALSE, 0);
    message_label = gtk_label_new("Services are defined in /etc/apencore/services/*.service");
    apencore_ui_class(message_label, "dim");
    gtk_box_pack_end(GTK_BOX(bar), message_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), bar, FALSE, FALSE, 0);

    store = gtk_list_store_new(5, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                               G_TYPE_STRING, G_TYPE_STRING);
    tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store));
    g_object_unref(store);
    static const char *cols[] = { "SERVICE", "STATE", "PID", "RESTARTS", "DESCRIPTION" };
    for (int i = 0; i < 5; i++) {
        GtkCellRenderer *r = gtk_cell_renderer_text_new();
        GtkTreeViewColumn *col = gtk_tree_view_column_new_with_attributes(
            cols[i], r, "text", i, NULL);
        gtk_tree_view_column_set_resizable(col, TRUE);
        gtk_tree_view_column_set_expand(col, i == 4);
        gtk_tree_view_append_column(GTK_TREE_VIEW(tree), col);
    }
    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tree));
    g_signal_connect(sel, "changed", G_CALLBACK(on_selection_changed), NULL);
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(scroll, -1, 220);
    gtk_container_add(GTK_CONTAINER(scroll), tree);
    gtk_box_pack_start(GTK_BOX(root), scroll, FALSE, FALSE, 0);

    detail_label = gtk_label_new("No service selected.");
    gtk_label_set_xalign(GTK_LABEL(detail_label), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(detail_label), TRUE);
    gtk_label_set_line_wrap(GTK_LABEL(detail_label), TRUE);
    apencore_ui_class(detail_label, "mono");
    gtk_box_pack_start(GTK_BOX(root), detail_label, FALSE, FALSE, 0);

    GtkWidget *log_title = gtk_label_new("SERVICE LOG");
    apencore_ui_class(log_title, "section-title");
    gtk_label_set_xalign(GTK_LABEL(log_title), 0.0f);
    gtk_box_pack_start(GTK_BOX(root), log_title, FALSE, FALSE, 4);

    log_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(log_view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(log_view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(log_view), GTK_WRAP_CHAR);
    GtkWidget *log_scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(log_scroll),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(log_scroll), log_view);
    gtk_box_pack_start(GTK_BOX(root), log_scroll, TRUE, TRUE, 0);

    gtk_widget_show_all(win);
    refresh_list();
    /* auto-select the first service */
    GtkTreePath *first = gtk_tree_path_new_first();
    gtk_tree_selection_select_path(GTK_TREE_SELECTION(sel), first);
    gtk_tree_path_free(first);
    refresh_logs();
    g_timeout_add_seconds(2, on_tick, NULL);
    gtk_main();
    return 0;
}
