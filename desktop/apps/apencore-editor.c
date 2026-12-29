// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * apencore-editor - Notepad-style UTF-8 text editor for ApenCoreOS.
 */
#include <gtk/gtk.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "apencore_ui.h"

static GtkWidget *win, *textview, *status, *title_label;
static char current_path[PATH_MAX];
static gboolean loading;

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

static void set_title(void)
{
    const char *base = current_path[0] ? strrchr(current_path, '/') : NULL;
    base = base ? base + 1 : (current_path[0] ? current_path : "Untitled");
    char title[PATH_MAX + 64];
    snprintf(title, sizeof(title), "%s — ApenCoreOS Editor", base);
    gtk_window_set_title(GTK_WINDOW(win), title);
    if (title_label)
        gtk_label_set_text(GTK_LABEL(title_label), current_path[0] ? current_path : "Untitled document");
}

static void update_status(void)
{
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(textview));
    GtkTextIter iter;
    gtk_text_buffer_get_iter_at_mark(buf, &iter, gtk_text_buffer_get_insert(buf));
    int line = gtk_text_iter_get_line(&iter) + 1;
    int col = gtk_text_iter_get_line_offset(&iter) + 1;
    int chars = gtk_text_buffer_get_char_count(buf);
    char msg[256];
    snprintf(msg, sizeof(msg), "Ln %d, Col %d   ·   %d characters   ·   UTF-8", line, col, chars);
    gtk_label_set_text(GTK_LABEL(status), msg);
}

static void on_mark_set(GtkTextBuffer *buf, GtkTextIter *loc, GtkTextMark *mark, gpointer d)
{
    (void)buf;
    (void)loc;
    (void)mark;
    (void)d;
    update_status();
}

static void on_changed(GtkTextBuffer *buf, gpointer d)
{
    (void)buf;
    (void)d;
    if (!loading)
        update_status();
}

static gboolean load_file(const char *path)
{
    gchar *contents = NULL;
    gsize len = 0;
    GError *error = NULL;
    if (!g_file_get_contents(path, &contents, &len, &error)) {
        show_error("Cannot open file", error ? error->message : path);
        g_clear_error(&error);
        return FALSE;
    }
    if (!g_utf8_validate(contents, (gssize)len, NULL)) {
        g_free(contents);
        show_error("Not a text file", "The file is not valid UTF-8.");
        return FALSE;
    }
    loading = TRUE;
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(textview));
    gtk_text_buffer_set_text(buf, contents, (gint)len);
    loading = FALSE;
    g_free(contents);
    snprintf(current_path, sizeof(current_path), "%s", path);
    set_title();
    update_status();
    return TRUE;
}

static gboolean save_to(const char *path)
{
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(textview));
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buf, &start, &end);
    gchar *text = gtk_text_buffer_get_text(buf, &start, &end, FALSE);
    GError *error = NULL;
    gboolean ok = g_file_set_contents(path, text, -1, &error);
    g_free(text);
    if (!ok) {
        show_error("Cannot save file", error ? error->message : path);
        g_clear_error(&error);
        return FALSE;
    }
    snprintf(current_path, sizeof(current_path), "%s", path);
    set_title();
    gtk_label_set_text(GTK_LABEL(status), "Saved.");
    return TRUE;
}

static void on_open(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    GtkWidget *dlg = gtk_file_chooser_dialog_new("Open File", GTK_WINDOW(win),
                                                 GTK_FILE_CHOOSER_ACTION_OPEN,
                                                 "Cancel", GTK_RESPONSE_CANCEL,
                                                 "Open", GTK_RESPONSE_ACCEPT, NULL);
    GtkFileFilter *filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, "Text files");
    gtk_file_filter_add_mime_type(filter, "text/plain");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dlg), filter);
    if (current_path[0])
        gtk_file_chooser_set_filename(GTK_FILE_CHOOSER(dlg), current_path);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        if (path)
            load_file(path);
        g_free(path);
    }
    gtk_widget_destroy(dlg);
}

static void on_save_as(GtkButton *b, gpointer d);

static void on_save(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    if (current_path[0])
        save_to(current_path);
    else
        on_save_as(NULL, NULL);
}

static void on_save_as(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    GtkWidget *dlg = gtk_file_chooser_dialog_new("Save File As", GTK_WINDOW(win),
                                                 GTK_FILE_CHOOSER_ACTION_SAVE,
                                                 "Cancel", GTK_RESPONSE_CANCEL,
                                                 "Save", GTK_RESPONSE_ACCEPT, NULL);
    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dlg), TRUE);
    if (current_path[0])
        gtk_file_chooser_set_filename(GTK_FILE_CHOOSER(dlg), current_path);
    else
        gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dlg), "untitled.txt");
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        if (path)
            save_to(path);
        g_free(path);
    }
    gtk_widget_destroy(dlg);
}

static void on_new(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    loading = TRUE;
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(textview)), "", -1);
    loading = FALSE;
    current_path[0] = '\0';
    set_title();
    update_status();
}

int main(int argc, char **argv)
{
    gtk_init(&argc, &argv);
    apencore_ui_init();

    win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    apencore_ui_window(GTK_WINDOW(win), "ApenCoreOS Editor", 900, 650);
    gtk_window_set_titlebar(GTK_WINDOW(win),
                            apencore_ui_header("Text Editor", "Notepad-style editor · UTF-8"));
    g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(win), root);

    GtkWidget *toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(toolbar), 8);
    GtkWidget *bnew = gtk_button_new_with_label("New");
    g_signal_connect(bnew, "clicked", G_CALLBACK(on_new), NULL);
    GtkWidget *bopen = gtk_button_new_with_label("Open…");
    g_signal_connect(bopen, "clicked", G_CALLBACK(on_open), NULL);
    GtkWidget *bsave = gtk_button_new_with_label("Save");
    apencore_ui_class(bsave, "suggested-action");
    g_signal_connect(bsave, "clicked", G_CALLBACK(on_save), NULL);
    GtkWidget *bsaveas = gtk_button_new_with_label("Save As…");
    g_signal_connect(bsaveas, "clicked", G_CALLBACK(on_save_as), NULL);
    gtk_box_pack_start(GTK_BOX(toolbar), bnew, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(toolbar), bopen, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(toolbar), bsave, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(toolbar), bsaveas, FALSE, FALSE, 0);
    title_label = gtk_label_new("Untitled document");
    apencore_ui_class(title_label, "dim");
    gtk_label_set_ellipsize(GTK_LABEL(title_label), PANGO_ELLIPSIZE_START);
    gtk_label_set_xalign(GTK_LABEL(title_label), 1.0f);
    gtk_box_pack_end(GTK_BOX(toolbar), title_label, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(root), toolbar, FALSE, FALSE, 0);

    textview = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(textview), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(textview), 10);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(textview), 10);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(textview), 8);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(textview), 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(textview), "mono");
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css,
        "textview { font-family: 'DejaVu Sans Mono', monospace; font-size: 11pt; }"
        "textview text { background-color: #081120; color: #e7f2ff; }", -1, NULL);
    gtk_style_context_add_provider(gtk_widget_get_style_context(textview),
                                   GTK_STYLE_PROVIDER(css),
                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scroll), textview);
    gtk_box_pack_start(GTK_BOX(root), scroll, TRUE, TRUE, 0);

    status = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(status), 0.0f);
    apencore_ui_class(status, "dim");
    gtk_widget_set_margin_start(status, 10);
    gtk_widget_set_margin_top(status, 4);
    gtk_widget_set_margin_bottom(status, 4);
    gtk_box_pack_start(GTK_BOX(root), status, FALSE, FALSE, 0);

    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(textview));
    g_signal_connect(buf, "mark-set", G_CALLBACK(on_mark_set), NULL);
    g_signal_connect(buf, "changed", G_CALLBACK(on_changed), NULL);

    gtk_widget_show_all(win);
    if (argc >= 2)
        load_file(argv[1]);
    else {
        set_title();
        update_status();
    }
    gtk_main();
    return 0;
}
