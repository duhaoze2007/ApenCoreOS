// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * apencore-files - ApenCoreOS file manager.
 *
 * A compact Explorer-style browser built on GIO.  It supports navigation
 * (history, up, places), folder creation, rename, delete, and opening
 * files with ApenCore utilities.
 */
#include <gtk/gtk.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "apencore_ui.h"

#define MAX_HISTORY 128

static GtkWidget *win, *tree, *path_entry, *status_label;
static GtkListStore *store;
static char current_dir[2048] = "/";
static char history[MAX_HISTORY][2048];
static int history_count, history_pos;

static void show_error(const char *primary, const char *secondary)
{
    GtkWidget *dlg = gtk_message_dialog_new(GTK_WINDOW(win), GTK_DIALOG_MODAL,
                                            GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
                                            "%s", primary);
    if (secondary)
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg), "%s", secondary);
    gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
}

static void join_path(char *out, size_t outsz, const char *dir, const char *name)
{
    if (strcmp(dir, "/") == 0)
        snprintf(out, outsz, "/%s", name);
    else
        snprintf(out, outsz, "%s/%s", dir, name);
}

static char *format_time(guint64 sec, char *buf, size_t bufsz)
{
    time_t t = (time_t)sec;
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(buf, bufsz, "%Y-%m-%d %H:%M", &tm);
    return buf;
}

static int cmp_file(gconstpointer a, gconstpointer b)
{
    GFileInfo *fa = *(GFileInfo *const *)a;
    GFileInfo *fb = *(GFileInfo *const *)b;
    gboolean da = g_file_info_get_file_type(fa) == G_FILE_TYPE_DIRECTORY;
    gboolean db = g_file_info_get_file_type(fb) == G_FILE_TYPE_DIRECTORY;
    if (da != db)
        return da ? -1 : 1;
    const char *na = g_file_info_get_display_name(fa);
    const char *nb = g_file_info_get_display_name(fb);
    return g_utf8_collate(na ? na : "", nb ? nb : "");
}

static void load_directory(const char *path)
{
    GFile *dir = g_file_new_for_path(path);
    GError *error = NULL;
    GFileEnumerator *en = g_file_enumerate_children(
        dir,
        G_FILE_ATTRIBUTE_STANDARD_NAME ","
        G_FILE_ATTRIBUTE_STANDARD_DISPLAY_NAME ","
        G_FILE_ATTRIBUTE_STANDARD_ICON ","
        G_FILE_ATTRIBUTE_STANDARD_TYPE ","
        G_FILE_ATTRIBUTE_STANDARD_SIZE ","
        G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE ","
        G_FILE_ATTRIBUTE_TIME_MODIFIED,
        G_FILE_QUERY_INFO_NONE, NULL, &error);
    if (!en) {
        show_error("Cannot open folder", error ? error->message : path);
        g_clear_error(&error);
        g_object_unref(dir);
        return;
    }

    GPtrArray *items = g_ptr_array_new_with_free_func(g_object_unref);
    GFileInfo *info;
    while ((info = g_file_enumerator_next_file(en, NULL, &error)) != NULL)
        g_ptr_array_add(items, info);
    if (error) {
        show_error("Error while reading folder", error->message);
        g_clear_error(&error);
    }
    g_object_unref(en);
    g_ptr_array_sort(items, cmp_file);

    gtk_list_store_clear(store);
    for (guint i = 0; i < items->len; i++) {
        info = g_ptr_array_index(items, i);
        GFileType type = g_file_info_get_file_type(info);
        const char *name = g_file_info_get_display_name(info);
        const char *ctype = g_file_info_get_content_type(info);
        GIcon *icon = g_file_info_get_icon(info);
        char size[64];
        char type_s[64];
        if (type == G_FILE_TYPE_DIRECTORY) {
            snprintf(size, sizeof(size), "—");
            snprintf(type_s, sizeof(type_s), "Folder");
        } else if (type == G_FILE_TYPE_SYMBOLIC_LINK) {
            snprintf(size, sizeof(size), "—");
            snprintf(type_s, sizeof(type_s), "Link");
        } else {
            guint64 bytes = g_file_info_get_size(info);
            char *fmt = g_format_size(bytes);
            snprintf(size, sizeof(size), "%s", fmt);
            g_free(fmt);
            if (ctype) {
                snprintf(type_s, sizeof(type_s), "%s", ctype);
                for (char *p = type_s; *p; p++)
                    if (*p == '/')
                        *p = ' ';
            } else {
                snprintf(type_s, sizeof(type_s), "File");
            }
        }
        char modified[32] = "—";
        guint64 mtime = g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_TIME_MODIFIED);
        if (mtime)
            format_time(mtime, modified, sizeof(modified));
        GtkTreeIter iter;
        gtk_list_store_append(store, &iter);
        gtk_list_store_set(store, &iter, 0, icon, 1, name, 2, size, 3,
                           type_s, 4, modified, -1);
    }
    g_ptr_array_free(items, TRUE);
    g_object_unref(dir);

    snprintf(current_dir, sizeof(current_dir), "%s", path);
    gtk_entry_set_text(GTK_ENTRY(path_entry), current_dir);
    char status[2300];
    snprintf(status, sizeof(status), "%u items   ·   %s", gtk_tree_model_iter_n_children(GTK_TREE_MODEL(store), NULL), current_dir);
    gtk_label_set_text(GTK_LABEL(status_label), status);
    gtk_window_set_title(GTK_WINDOW(win), current_dir);
}

static void navigate(const char *path, gboolean record)
{
    char resolved[PATH_MAX];
    if (!path || !path[0])
        path = "/";
    if (!g_file_test(path, G_FILE_TEST_IS_DIR)) {
        show_error("Not a folder", path);
        return;
    }
    if (record) {
        if (history_count == 0) {
            history_pos = 0;
            snprintf(history[0], sizeof(history[0]), "%s", path);
            history_count = 1;
        } else if (history_pos + 1 < MAX_HISTORY) {
            history_pos++;
            snprintf(history[history_pos], sizeof(history[0]), "%s", path);
            history_count = history_pos + 1;
        } else {
            memmove(history[0], history[1], sizeof(history[0]) * (MAX_HISTORY - 1));
            snprintf(history[MAX_HISTORY - 1], sizeof(history[0]), "%s", path);
            history_pos = MAX_HISTORY - 1;
            history_count = MAX_HISTORY;
        }
    }
    (void)resolved;
    load_directory(path);
}

static void on_go(GtkWidget *w, gpointer d)
{
    (void)w;
    (void)d;
    navigate(gtk_entry_get_text(GTK_ENTRY(path_entry)), TRUE);
}

static void go_parent(void)
{
    char parent[2048];
    snprintf(parent, sizeof(parent), "%s", current_dir);
    if (strcmp(parent, "/") == 0)
        return;
    char *slash = strrchr(parent, '/');
    if (!slash)
        return;
    if (slash == parent)
        parent[1] = '\0';
    else
        *slash = '\0';
    navigate(parent, TRUE);
}

static void on_up(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    go_parent();
}

static void on_home(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    const char *home = g_getenv("HOME");
    navigate(home && home[0] ? home : "/root", TRUE);
}

static void on_back(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    if (history_pos > 0) {
        history_pos--;
        load_directory(history[history_pos]);
    }
}

static void on_forward(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    if (history_pos + 1 < history_count) {
        history_pos++;
        load_directory(history[history_pos]);
    }
}

static void on_place(GtkButton *b, gpointer d)
{
    (void)b;
    navigate((const char *)d, TRUE);
}

static void open_selected(void)
{
    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tree));
    GtkTreeModel *model;
    GtkTreeIter iter;
    if (!gtk_tree_selection_get_selected(sel, &model, &iter)) {
        show_error("No item selected", "Select a file or folder first.");
        return;
    }
    char *name = NULL;
    gtk_tree_model_get(model, &iter, 1, &name, -1);
    char path[2048];
    join_path(path, sizeof(path), current_dir, name);
    g_free(name);

    if (g_file_test(path, G_FILE_TEST_IS_DIR)) {
        navigate(path, TRUE);
        return;
    }
    GError *error = NULL;
    if (g_file_test(path, G_FILE_TEST_IS_EXECUTABLE)) {
        gchar **argv = NULL;
        if (!g_shell_parse_argv(path, NULL, &argv, &error) ||
            !g_spawn_async(NULL, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, &error)) {
            show_error("Cannot execute file", error ? error->message : path);
            g_clear_error(&error);
        }
        if (argv)
            g_strfreev(argv);
        return;
    }
    char *quoted = g_shell_quote(path);
    char *cmd = g_strdup_printf("apencore-editor %s", quoted);
    if (!g_spawn_command_line_async(cmd, &error)) {
        show_error("Cannot open file", error ? error->message : path);
        g_clear_error(&error);
    }
    g_free(cmd);
    g_free(quoted);
}

static void on_open(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    open_selected();
}

static void on_row_activated(GtkTreeView *tv, GtkTreePath *tp, GtkTreeViewColumn *col, gpointer d)
{
    (void)tv;
    (void)tp;
    (void)col;
    (void)d;
    open_selected();
}

static void on_new_folder(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    GtkWidget *dlg = gtk_dialog_new_with_buttons("New Folder", GTK_WINDOW(win),
                                                 GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                                 "Cancel", GTK_RESPONSE_CANCEL,
                                                 "Create", GTK_RESPONSE_OK, NULL);
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "Folder name");
    gtk_container_set_border_width(GTK_CONTAINER(dlg), 12);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    gtk_box_pack_start(GTK_BOX(area), entry, FALSE, FALSE, 6);
    gtk_widget_show_all(dlg);
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_OK);
    char newpath[2048] = "";
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK) {
        const char *name = gtk_entry_get_text(GTK_ENTRY(entry));
        if (name && name[0] && !strchr(name, '/')) {
            join_path(newpath, sizeof(newpath), current_dir, name);
            GFile *f = g_file_new_for_path(newpath);
            GError *error = NULL;
            if (!g_file_make_directory(f, NULL, &error)) {
                show_error("Cannot create folder", error ? error->message : newpath);
                g_clear_error(&error);
            }
            g_object_unref(f);
        }
    }
    gtk_widget_destroy(dlg);
    load_directory(current_dir);
}

static char *selected_path(void)
{
    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(tree));
    GtkTreeModel *model;
    GtkTreeIter iter;
    if (!gtk_tree_selection_get_selected(sel, &model, &iter))
        return NULL;
    char *name = NULL;
    gtk_tree_model_get(model, &iter, 1, &name, -1);
    if (!name)
        return NULL;
    char *path = g_new0(char, 2048);
    join_path(path, 2048, current_dir, name);
    g_free(name);
    return path;
}

static void on_rename(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    char *path = selected_path();
    if (!path) {
        show_error("No item selected", "Select a file or folder to rename.");
        return;
    }
    GFile *f = g_file_new_for_path(path);
    char *base = g_file_get_basename(f);
    GtkWidget *dlg = gtk_dialog_new_with_buttons("Rename", GTK_WINDOW(win),
                                                 GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                                 "Cancel", GTK_RESPONSE_CANCEL,
                                                 "Rename", GTK_RESPONSE_OK, NULL);
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(entry), base ? base : "");
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(dlg), GTK_RESPONSE_OK);
    gtk_container_set_border_width(GTK_CONTAINER(dlg), 12);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), entry, FALSE, FALSE, 6);
    gtk_widget_show_all(dlg);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_OK) {
        const char *new_name = gtk_entry_get_text(GTK_ENTRY(entry));
        if (new_name && new_name[0] && !strchr(new_name, '/')) {
            GFile *nf = g_file_set_display_name(f, new_name, NULL, NULL);
            if (!nf)
                show_error("Rename failed", "The item could not be renamed.");
            else
                g_object_unref(nf);
        }
    }
    gtk_widget_destroy(dlg);
    g_free(base);
    g_object_unref(f);
    g_free(path);
    load_directory(current_dir);
}

static void on_delete(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    char *path = selected_path();
    if (!path) {
        show_error("No item selected", "Select a file or folder to delete.");
        return;
    }
    GtkWidget *dlg = gtk_message_dialog_new(GTK_WINDOW(win), GTK_DIALOG_MODAL,
                                            GTK_MESSAGE_WARNING, GTK_BUTTONS_YES_NO,
                                            "Delete this item?");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg),
                                             "%s\nThis cannot be undone.", path);
    int resp = gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
    if (resp == GTK_RESPONSE_YES) {
        GFile *f = g_file_new_for_path(path);
        GError *error = NULL;
        if (!g_file_delete(f, NULL, &error)) {
            show_error("Cannot delete item", error ? error->message : path);
            g_clear_error(&error);
        }
        g_object_unref(f);
    }
    g_free(path);
    load_directory(current_dir);
}

int main(int argc, char **argv)
{
    gtk_init(&argc, &argv);
    apencore_ui_init();

    win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    apencore_ui_window(GTK_WINDOW(win), "ApenCoreOS Files", 1040, 670);
    gtk_window_set_titlebar(GTK_WINDOW(win),
                            apencore_ui_header("Files", "ApenCoreOS File Manager"));
    g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(win), root);

    GtkWidget *toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(toolbar), 8);
    struct { const char *label; GCallback cb; } nav[] = {
        { "◀ Back", G_CALLBACK(on_back) },
        { "Forward ▶", G_CALLBACK(on_forward) },
        { "Up", G_CALLBACK(on_up) },
        { "Home", G_CALLBACK(on_home) },
    };
    for (size_t i = 0; i < sizeof(nav) / sizeof(nav[0]); i++) {
        GtkWidget *btn = gtk_button_new_with_label(nav[i].label);
        g_signal_connect(btn, "clicked", nav[i].cb, NULL);
        gtk_box_pack_start(GTK_BOX(toolbar), btn, FALSE, FALSE, 0);
    }
    path_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(path_entry), "/path/to/folder");
    g_signal_connect(path_entry, "activate", G_CALLBACK(on_go), NULL);
    gtk_box_pack_start(GTK_BOX(toolbar), path_entry, TRUE, TRUE, 0);
    GtkWidget *go = gtk_button_new_with_label("Go");
    g_signal_connect(go, "clicked", G_CALLBACK(on_go), NULL);
    gtk_box_pack_start(GTK_BOX(toolbar), go, FALSE, FALSE, 0);
    GtkWidget *newf = gtk_button_new_with_label("New Folder");
    g_signal_connect(newf, "clicked", G_CALLBACK(on_new_folder), NULL);
    gtk_box_pack_start(GTK_BOX(toolbar), newf, FALSE, FALSE, 0);
    GtkWidget *rename = gtk_button_new_with_label("Rename");
    g_signal_connect(rename, "clicked", G_CALLBACK(on_rename), NULL);
    gtk_box_pack_start(GTK_BOX(toolbar), rename, FALSE, FALSE, 0);
    GtkWidget *del = gtk_button_new_with_label("Delete");
    apencore_ui_class(del, "destructive-action");
    g_signal_connect(del, "clicked", G_CALLBACK(on_delete), NULL);
    gtk_box_pack_start(GTK_BOX(toolbar), del, FALSE, FALSE, 0);
    GtkWidget *open = gtk_button_new_with_label("Open");
    apencore_ui_class(open, "suggested-action");
    g_signal_connect(open, "clicked", G_CALLBACK(on_open), NULL);
    gtk_box_pack_start(GTK_BOX(toolbar), open, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), toolbar, FALSE, FALSE, 0);

    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_box_pack_start(GTK_BOX(root), paned, TRUE, TRUE, 0);

    GtkWidget *sidebar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_container_set_border_width(GTK_CONTAINER(sidebar), 10);
    gtk_widget_set_size_request(sidebar, 170, -1);
    GtkWidget *places_title = gtk_label_new("PLACES");
    apencore_ui_class(places_title, "section-title");
    gtk_label_set_xalign(GTK_LABEL(places_title), 0.0f);
    gtk_box_pack_start(GTK_BOX(sidebar), places_title, FALSE, FALSE, 4);
    static const char *places[][2] = {
        { "Home", "/root" },
        { "Root", "/" },
        { "Config", "/etc" },
        { "Init services", "/etc/apencore" },
        { "Logs", "/var/log" },
        { "Run state", "/run/apencore" },
        { "Share", "/usr/share/apencore" },
        { "Temporary", "/tmp" },
    };
    for (size_t i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
        GtkWidget *pb = gtk_button_new_with_label(places[i][0]);
        g_signal_connect(pb, "clicked", G_CALLBACK(on_place), (gpointer)places[i][1]);
        gtk_box_pack_start(GTK_BOX(sidebar), pb, FALSE, FALSE, 0);
    }
    gtk_paned_pack1(GTK_PANED(paned), sidebar, FALSE, FALSE);

    GtkWidget *right = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    store = gtk_list_store_new(5, G_TYPE_ICON, G_TYPE_STRING, G_TYPE_STRING,
                               G_TYPE_STRING, G_TYPE_STRING);
    tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store));
    g_object_unref(store);
    GtkCellRenderer *icon_r = gtk_cell_renderer_pixbuf_new();
    GtkTreeViewColumn *icon_col = gtk_tree_view_column_new_with_attributes(
        "", icon_r, "gicon", 0, NULL);
    gtk_tree_view_append_column(GTK_TREE_VIEW(tree), icon_col);
    static const char *cols[] = { "Name", "Size", "Type", "Modified" };
    for (int i = 0; i < 4; i++) {
        GtkCellRenderer *r = gtk_cell_renderer_text_new();
        GtkTreeViewColumn *col = gtk_tree_view_column_new_with_attributes(
            cols[i], r, "text", i + 1, NULL);
        gtk_tree_view_column_set_resizable(col, TRUE);
        gtk_tree_view_column_set_expand(col, i == 0);
        gtk_tree_view_append_column(GTK_TREE_VIEW(tree), col);
    }
    g_signal_connect(tree, "row-activated", G_CALLBACK(on_row_activated), NULL);
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scroll), tree);
    gtk_box_pack_start(GTK_BOX(right), scroll, TRUE, TRUE, 0);

    status_label = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(status_label), 0.0f);
    apencore_ui_class(status_label, "dim");
    gtk_widget_set_margin_start(status_label, 10);
    gtk_widget_set_margin_top(status_label, 4);
    gtk_widget_set_margin_bottom(status_label, 4);
    gtk_box_pack_start(GTK_BOX(right), status_label, FALSE, FALSE, 0);
    gtk_paned_pack2(GTK_PANED(paned), right, TRUE, TRUE);

    gtk_widget_show_all(win);
    navigate(g_getenv("HOME") && g_getenv("HOME")[0] ? g_getenv("HOME") : "/root", TRUE);
    gtk_main();
    return 0;
}
