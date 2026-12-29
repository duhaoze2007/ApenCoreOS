// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * apencore-paint - a small drawing program in the spirit of MS Paint.
 * Brush, colour picker, adjustable size, clear, open PNG and save PNG.
 */
#include <gtk/gtk.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "apencore_ui.h"

#define CANVAS_W 1000
#define CANVAS_H 520

static GtkWidget *win, *canvas, *color_button, *size_spin;
static cairo_surface_t *surface;
static gboolean drawing;
static double last_x, last_y;
static GdkRGBA brush = { 0.13, 0.83, 0.93, 1.0 };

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

static void clear_surface(void)
{
    cairo_t *cr = cairo_create(surface);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);
    cairo_destroy(cr);
}

static gboolean on_draw(GtkWidget *widget, cairo_t *cr, gpointer data)
{
    (void)widget;
    (void)data;
    cairo_set_source_surface(cr, surface, 0, 0);
    cairo_paint(cr);
    return TRUE;
}

static void draw_segment(double x, double y)
{
    cairo_t *cr = cairo_create(surface);
    cairo_set_source_rgba(cr, brush.red, brush.green, brush.blue, brush.alpha);
    cairo_set_line_width(cr, gtk_spin_button_get_value(GTK_SPIN_BUTTON(size_spin)));
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_move_to(cr, last_x, last_y);
    cairo_line_to(cr, x, y);
    cairo_stroke(cr);
    cairo_destroy(cr);
    last_x = x;
    last_y = y;
    gtk_widget_queue_draw(canvas);
}

static gboolean on_button_press(GtkWidget *widget, GdkEventButton *event, gpointer data)
{
    (void)widget;
    (void)data;
    if (event->button != 1 || event->type != GDK_BUTTON_PRESS)
        return FALSE;
    drawing = TRUE;
    last_x = event->x;
    last_y = event->y;
    draw_segment(event->x + 0.01, event->y + 0.01);
    return TRUE;
}

static gboolean on_motion_notify(GtkWidget *widget, GdkEventMotion *event, gpointer data)
{
    (void)widget;
    (void)data;
    if (!drawing)
        return FALSE;
    double x = event->x, y = event->y;
    draw_segment(x, y);
    return TRUE;
}

static gboolean on_button_release(GtkWidget *widget, GdkEventButton *event, gpointer data)
{
    (void)widget;
    (void)data;
    if (event->button == 1)
        drawing = FALSE;
    return TRUE;
}

static void on_color_set(GtkColorButton *button, gpointer data)
{
    (void)data;
    gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(button), &brush);
}

static void on_clear(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    clear_surface();
    gtk_widget_queue_draw(canvas);
}

static void on_save(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    GtkWidget *dlg = gtk_file_chooser_dialog_new("Save PNG", GTK_WINDOW(win),
                                                 GTK_FILE_CHOOSER_ACTION_SAVE,
                                                 "Cancel", GTK_RESPONSE_CANCEL,
                                                 "Save", GTK_RESPONSE_ACCEPT, NULL);
    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dlg), TRUE);
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dlg), "drawing.png");
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        if (path) {
            char final[PATH_MAX];
            snprintf(final, sizeof(final), "%s", path);
            size_t n = strlen(final);
            if (n < 4 || g_ascii_strcasecmp(final + n - 4, ".png") != 0)
                strncat(final, ".png", sizeof(final) - strlen(final) - 1);
            cairo_status_t st = cairo_surface_write_to_png(surface, final);
            if (st != CAIRO_STATUS_SUCCESS)
                show_error("Cannot save PNG", cairo_status_to_string(st));
            else
                gtk_label_set_text(GTK_LABEL(g_object_get_data(G_OBJECT(win), "status")),
                                   "Image saved.");
            g_free(path);
        }
    }
    gtk_widget_destroy(dlg);
}

static void on_open(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    GtkWidget *dlg = gtk_file_chooser_dialog_new("Open Image", GTK_WINDOW(win),
                                                 GTK_FILE_CHOOSER_ACTION_OPEN,
                                                 "Cancel", GTK_RESPONSE_CANCEL,
                                                 "Open", GTK_RESPONSE_ACCEPT, NULL);
    GtkFileFilter *filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, "Images");
    gtk_file_filter_add_pixbuf_formats(filter);
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dlg), filter);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        GError *error = NULL;
        GdkPixbuf *pix = path ? gdk_pixbuf_new_from_file(path, &error) : NULL;
        if (!pix) {
            show_error("Cannot open image", error ? error->message : "unknown error");
            g_clear_error(&error);
        } else {
            clear_surface();
            cairo_t *cr = cairo_create(surface);
            int pw = gdk_pixbuf_get_width(pix), ph = gdk_pixbuf_get_height(pix);
            double sx = (double)CANVAS_W / pw, sy = (double)CANVAS_H / ph;
            double scale = sx < sy ? sx : sy;
            if (scale > 1.0)
                scale = 1.0;
            cairo_translate(cr, (CANVAS_W - pw * scale) / 2.0,
                            (CANVAS_H - ph * scale) / 2.0);
            cairo_scale(cr, scale, scale);
            gdk_cairo_set_source_pixbuf(cr, pix, 0, 0);
            cairo_paint(cr);
            cairo_destroy(cr);
            g_object_unref(pix);
            gtk_widget_queue_draw(canvas);
        }
        g_free(path);
    }
    gtk_widget_destroy(dlg);
}

int main(int argc, char **argv)
{
    gtk_init(&argc, &argv);
    apencore_ui_init();

    surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, CANVAS_W, CANVAS_H);
    clear_surface();

    win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    apencore_ui_window(GTK_WINDOW(win), "ApenCoreOS Paint", 1060, 700);
    gtk_window_set_titlebar(GTK_WINDOW(win),
                            apencore_ui_header("Paint", "Brush · colour · PNG export"));
    g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(win), root);

    GtkWidget *toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(toolbar), 8);
    GtkWidget *clabel = gtk_label_new("Colour");
    apencore_ui_class(clabel, "dim");
    color_button = gtk_color_button_new();
    gtk_color_button_set_rgba(GTK_COLOR_BUTTON(color_button), &brush);
    gtk_color_chooser_set_use_alpha(GTK_COLOR_CHOOSER(color_button), FALSE);
    g_signal_connect(color_button, "color-set", G_CALLBACK(on_color_set), NULL);
    GtkWidget *slabel = gtk_label_new("Size");
    apencore_ui_class(slabel, "dim");
    size_spin = gtk_spin_button_new_with_range(1, 80, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(size_spin), 4);
    GtkWidget *open = gtk_button_new_with_label("Open Image…");
    g_signal_connect(open, "clicked", G_CALLBACK(on_open), NULL);
    GtkWidget *save = gtk_button_new_with_label("Save PNG…");
    apencore_ui_class(save, "suggested-action");
    g_signal_connect(save, "clicked", G_CALLBACK(on_save), NULL);
    GtkWidget *clear = gtk_button_new_with_label("Clear Canvas");
    g_signal_connect(clear, "clicked", G_CALLBACK(on_clear), NULL);
    gtk_box_pack_start(GTK_BOX(toolbar), clabel, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(toolbar), color_button, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(toolbar), slabel, FALSE, FALSE, 6);
    gtk_box_pack_start(GTK_BOX(toolbar), size_spin, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(toolbar), clear, FALSE, FALSE, 6);
    GtkWidget *spacer = gtk_label_new("");
    gtk_box_pack_start(GTK_BOX(toolbar), spacer, TRUE, TRUE, 0);
    GtkWidget *status = gtk_label_new("Left mouse button draws.  PNG export is 1000×520.");
    apencore_ui_class(status, "dim");
    gtk_box_pack_start(GTK_BOX(toolbar), status, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(toolbar), save, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(toolbar), open, FALSE, FALSE, 0);
    g_object_set_data(G_OBJECT(win), "status", status);
    gtk_box_pack_start(GTK_BOX(root), toolbar, FALSE, FALSE, 0);

    canvas = gtk_drawing_area_new();
    gtk_widget_set_size_request(canvas, CANVAS_W, CANVAS_H);
    gtk_widget_add_events(canvas, GDK_BUTTON_PRESS_MASK |
                          GDK_BUTTON1_MOTION_MASK | GDK_BUTTON_RELEASE_MASK);
    g_signal_connect(canvas, "draw", G_CALLBACK(on_draw), NULL);
    g_signal_connect(canvas, "button-press-event", G_CALLBACK(on_button_press), NULL);
    g_signal_connect(canvas, "motion-notify-event", G_CALLBACK(on_motion_notify), NULL);
    g_signal_connect(canvas, "button-release-event", G_CALLBACK(on_button_release), NULL);
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scroll), canvas);
    gtk_box_pack_start(GTK_BOX(root), scroll, TRUE, TRUE, 0);

    gtk_widget_show_all(win);
    gtk_main();
    return 0;
}
