// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * apencore-clock - clock, calendar and stopwatch utility.
 */
#include <gtk/gtk.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "apencore_ui.h"
#include "apencore_ipc.h"

static GtkWidget *win, *analog, *time_label, *date_label, *tz_label, *calendar;
static GtkWidget *sw_label, *sw_start, *sw_stop;
static gboolean sw_running;
static gint64 sw_start_us, sw_elapsed_us;

static gboolean on_analog_draw(GtkWidget *widget, cairo_t *cr, gpointer data)
{
    (void)data;
    int w = gtk_widget_get_allocated_width(widget);
    int h = gtk_widget_get_allocated_height(widget);
    double cx = w / 2.0, cy = h / 2.0;
    double r = (w < h ? w : h) / 2.0 - 10;

    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);

    cairo_set_source_rgb(cr, 0.043, 0.075, 0.133);
    cairo_arc(cr, cx, cy, r, 0, 2 * G_PI);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, 0.13, 0.83, 0.93, 0.55);
    cairo_set_line_width(cr, 2.0);
    cairo_arc(cr, cx, cy, r, 0, 2 * G_PI);
    cairo_stroke(cr);
    cairo_set_source_rgba(cr, 0.51, 0.55, 0.97, 0.35);
    cairo_set_line_width(cr, 1.0);
    cairo_arc(cr, cx, cy, r - 8, 0, 2 * G_PI);
    cairo_stroke(cr);

    for (int i = 0; i < 60; i++) {
        double angle = i * G_PI / 30.0;
        double inner = r - (i % 5 == 0 ? 18 : 10);
        cairo_set_line_width(cr, i % 5 == 0 ? 2.0 : 1.0);
        cairo_set_source_rgba(cr, 0.62, 0.72, 0.86, i % 5 == 0 ? 0.9 : 0.4);
        cairo_move_to(cr, cx + sin(angle) * inner, cy - cos(angle) * inner);
        cairo_line_to(cr, cx + sin(angle) * (r - 4), cy - cos(angle) * (r - 4));
        cairo_stroke(cr);
    }

    double seconds = tm.tm_sec;
    double minutes = tm.tm_min + seconds / 60.0;
    double hours = (tm.tm_hour % 12) + minutes / 60.0;

    /* hour hand */
    cairo_set_source_rgb(cr, 0.88, 0.92, 0.97);
    cairo_set_line_width(cr, 5.0);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    double ha = hours * G_PI / 6.0;
    cairo_move_to(cr, cx, cy);
    cairo_line_to(cr, cx + sin(ha) * r * 0.48, cy - cos(ha) * r * 0.48);
    cairo_stroke(cr);
    /* minute hand */
    cairo_set_source_rgb(cr, 0.13, 0.83, 0.93);
    cairo_set_line_width(cr, 3.0);
    double ma = minutes * G_PI / 30.0;
    cairo_move_to(cr, cx, cy);
    cairo_line_to(cr, cx + sin(ma) * r * 0.68, cy - cos(ma) * r * 0.68);
    cairo_stroke(cr);
    /* second hand */
    cairo_set_source_rgb(cr, 0.66, 0.55, 0.97);
    cairo_set_line_width(cr, 1.5);
    double sa = seconds * G_PI / 30.0;
    cairo_move_to(cr, cx - sin(sa) * r * 0.12, cy + cos(sa) * r * 0.12);
    cairo_line_to(cr, cx + sin(sa) * r * 0.78, cy - cos(sa) * r * 0.78);
    cairo_stroke(cr);

    cairo_set_source_rgb(cr, 0.13, 0.83, 0.93);
    cairo_arc(cr, cx, cy, 4.5, 0, 2 * G_PI);
    cairo_fill(cr);
    return TRUE;
}

static void format_stopwatch(char *buf, size_t bufsz)
{
    gint64 total = sw_elapsed_us;
    if (sw_running)
        total = g_get_monotonic_time() - sw_start_us;
    if (total < 0)
        total = 0;
    long long ms = total / 1000;
    long long cs = (ms % 1000) / 10;
    long long s = ms / 1000;
    long long m = s / 60;
    long long h = m / 60;
    if (h > 0)
        snprintf(buf, bufsz, "%lld:%02lld:%02lld.%02lld", h, m % 60, s % 60, cs);
    else
        snprintf(buf, bufsz, "%02lld:%02lld.%02lld", m, s % 60, cs);
}

static gboolean on_tick(gpointer data)
{
    (void)data;
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char buf[128];
    strftime(buf, sizeof(buf), "%H:%M:%S", &tm);
    gtk_label_set_text(GTK_LABEL(time_label), buf);
    strftime(buf, sizeof(buf), "%A, %d %B %Y", &tm);
    gtk_label_set_text(GTK_LABEL(date_label), buf);
    gtk_widget_queue_draw(analog);

    if (sw_running) {
        format_stopwatch(buf, sizeof(buf));
        gtk_label_set_text(GTK_LABEL(sw_label), buf);
    }
    return G_SOURCE_CONTINUE;
}

static void on_sw_start(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    if (!sw_running) {
        sw_start_us = g_get_monotonic_time() - sw_elapsed_us;
        sw_running = TRUE;
    }
}

static void on_sw_stop(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    if (sw_running) {
        sw_elapsed_us = g_get_monotonic_time() - sw_start_us;
        sw_running = FALSE;
    }
}

static void on_sw_reset(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    sw_running = FALSE;
    sw_elapsed_us = 0;
    gtk_label_set_text(GTK_LABEL(sw_label), "00:00.00");
}

int main(int argc, char **argv)
{
    gtk_init(&argc, &argv);
    apencore_ui_init();

    win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    apencore_ui_window(GTK_WINDOW(win), "ApenCoreOS Clock", 860, 600);
    gtk_window_set_titlebar(GTK_WINDOW(win),
                            apencore_ui_header("Clock", "Clock, calendar and stopwatch"));
    g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 22);
    gtk_container_set_border_width(GTK_CONTAINER(root), 22);
    gtk_container_add(GTK_CONTAINER(win), root);

    GtkWidget *left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_box_pack_start(GTK_BOX(root), left, TRUE, TRUE, 0);

    analog = gtk_drawing_area_new();
    gtk_widget_set_size_request(analog, 280, 280);
    gtk_widget_set_halign(analog, GTK_ALIGN_CENTER);
    g_signal_connect(analog, "draw", G_CALLBACK(on_analog_draw), NULL);
    gtk_box_pack_start(GTK_BOX(left), analog, FALSE, FALSE, 0);

    time_label = gtk_label_new("--:--:--");
    apencore_ui_class(time_label, "ac-clock-time");
    gtk_box_pack_start(GTK_BOX(left), time_label, FALSE, FALSE, 0);

    date_label = gtk_label_new("");
    apencore_ui_class(date_label, "ac-clock-date");
    gtk_box_pack_start(GTK_BOX(left), date_label, FALSE, FALSE, 0);

    tz_label = gtk_label_new("");
    apencore_ui_class(tz_label, "dim");
    gtk_box_pack_start(GTK_BOX(left), tz_label, FALSE, FALSE, 0);

    GtkWidget *right = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_box_pack_start(GTK_BOX(root), right, TRUE, TRUE, 0);

    calendar = gtk_calendar_new();
    gtk_calendar_set_display_options(GTK_CALENDAR(calendar),
                                     GTK_CALENDAR_SHOW_HEADING |
                                     GTK_CALENDAR_SHOW_DAY_NAMES |
                                     GTK_CALENDAR_SHOW_WEEK_NUMBERS);
    gtk_box_pack_start(GTK_BOX(right), calendar, FALSE, FALSE, 0);

    GtkWidget *sw_title = gtk_label_new("STOPWATCH");
    apencore_ui_class(sw_title, "section-title");
    gtk_label_set_xalign(GTK_LABEL(sw_title), 0.0f);
    gtk_box_pack_start(GTK_BOX(right), sw_title, FALSE, FALSE, 6);

    sw_label = gtk_label_new("00:00.00");
    apencore_ui_class(sw_label, "ac-stopwatch");
    gtk_box_pack_start(GTK_BOX(right), sw_label, FALSE, FALSE, 0);

    GtkWidget *sw_buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    sw_start = gtk_button_new_with_label("Start");
    apencore_ui_class(sw_start, "suggested-action");
    g_signal_connect(sw_start, "clicked", G_CALLBACK(on_sw_start), NULL);
    sw_stop = gtk_button_new_with_label("Stop");
    g_signal_connect(sw_stop, "clicked", G_CALLBACK(on_sw_stop), NULL);
    GtkWidget *sw_reset = gtk_button_new_with_label("Reset");
    g_signal_connect(sw_reset, "clicked", G_CALLBACK(on_sw_reset), NULL);
    gtk_box_pack_start(GTK_BOX(sw_buttons), sw_start, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(sw_buttons), sw_stop, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(sw_buttons), sw_reset, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(right), sw_buttons, FALSE, FALSE, 0);

    apencore_ui_add_css(
        "label.ac-clock-time { font-size: 34pt; font-weight: 800; color: #e7f2ff; }"
        "label.ac-clock-date { font-size: 12pt; color: #9fb6d6; }"
        "label.ac-stopwatch { font-size: 26pt; font-weight: 700; color: #22d3ee;"
        " font-family: 'DejaVu Sans Mono', monospace; }");

    gtk_widget_show_all(win);

    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    gtk_calendar_select_month(GTK_CALENDAR(calendar), tm.tm_mon, tm.tm_year + 1900);
    gtk_calendar_select_day(GTK_CALENDAR(calendar), tm.tm_mday);

    char *info = apencore_ctl_rpc("INFO");
    if (info) {
        char tz[128];
        if (apencore_kv(info, "timezone", tz, sizeof(tz))) {
            char text[160];
            snprintf(text, sizeof(text), "Timezone: %s", tz);
            gtk_label_set_text(GTK_LABEL(tz_label), text);
        }
        free(info);
    }
    on_tick(NULL);
    g_timeout_add(100, on_tick, NULL);
    gtk_main();
    return 0;
}
