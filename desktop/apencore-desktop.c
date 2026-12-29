// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * apencore-desktop - ApenCoreOS desktop shell.
 *
 * Three X11 windows cooperate:
 *   - a DESKTOP-type wallpaper window (drawn with cairo),
 *   - an always-on-top DOCK panel (launcher, quick launch, telemetry, clock,
 *     power menu),
 *   - an application launcher overlay opened from the panel.
 *
 * The shell only depends on GTK3 and the ApenCore control sockets, so it
 * stays usable even when individual utilities are missing.
 */
#include <glib-unix.h>
#include <gtk/gtk.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "apencore_ui.h"
#include "apencore_ipc.h"

#define APENCORE_VERSION "0.1.0"

static GtkWidget *launcher_window;
static GtkWidget *panel_window;
static GtkWidget *telemetry_label;
static GtkWidget *clock_label;
static GtkWidget *power_label;

struct app_entry {
    const char *title;
    const char *desc;
    const char *icon;
    const char *command;
};

static const struct app_entry apps[] = {
    { "Files", "Browse the live filesystem", "system-file-manager", "apencore-files" },
    { "Terminal", "Command line shell", "utilities-terminal", "apencore-terminal" },
    { "System Monitor", "Tasks, CPU and memory", "utilities-system-monitor", "apencore-monitor" },
    { "Settings", "Configure ApenCoreOS", "preferences-system", "apencore-settings" },
    { "Text Editor", "Notepad-style editor", "accessories-text-editor", "apencore-editor" },
    { "Calculator", "Standard calculator", "accessories-calculator", "apencore-calc" },
    { "Paint", "Draw and export PNG", "applications-graphics", "apencore-paint" },
    { "Clock", "Clock, calendar, stopwatch", "preferences-system-time", "apencore-clock" },
    { "Services", "Supervise system services", "emblem-system", "apencore-services" },
    { "Quick Guide", "ApenCoreOS handbook", "help-contents",
      "apencore-editor /usr/share/apencore/QUICKSTART.md" },
};

/* ---- utilities -------------------------------------------------------- */

static double cpu_percent(void)
{
    static unsigned long long prev_total, prev_idle;
    FILE *fp = fopen("/proc/stat", "r");
    if (!fp)
        return -1.0;
    char line[512];
    if (!fgets(line, sizeof(line), fp)) {
        fclose(fp);
        return -1.0;
    }
    fclose(fp);
    if (strncmp(line, "cpu ", 4) != 0)
        return -1.0;
    unsigned long long user = 0, nice = 0, system = 0, idle = 0, iowait = 0,
                       irq = 0, softirq = 0, steal = 0;
    sscanf(line + 4, "%llu %llu %llu %llu %llu %llu %llu %llu",
           &user, &nice, &system, &idle, &iowait, &irq, &softirq, &steal);
    unsigned long long total = user + nice + system + idle + iowait + irq +
                               softirq + steal;
    unsigned long long idle_all = idle + iowait;
    if (prev_total == 0) {
        prev_total = total;
        prev_idle = idle_all;
        return 0.0;
    }
    unsigned long long dt = total - prev_total;
    unsigned long long di = idle_all - prev_idle;
    prev_total = total;
    prev_idle = idle_all;
    if (dt == 0)
        return 0.0;
    return 100.0 * (double)(dt - di) / (double)dt;
}

static void mem_percent(double *used, double *total)
{
    FILE *fp = fopen("/proc/meminfo", "r");
    long total_kb = 0, avail_kb = 0;
    if (fp) {
        char line[256];
        while (fgets(line, sizeof(line), fp)) {
            if (strncmp(line, "MemTotal:", 9) == 0)
                sscanf(line + 9, "%ld", &total_kb);
            else if (strncmp(line, "MemAvailable:", 13) == 0)
                sscanf(line + 13, "%ld", &avail_kb);
        }
        fclose(fp);
    }
    *total = (double)total_kb / 1024.0;
    *used = total_kb > 0 ? 100.0 * (double)(total_kb - avail_kb) / (double)total_kb : 0.0;
}

static void screen_size(int *width, int *height)
{
    *width = 1024;
    *height = 768;
    GdkDisplay *display = gdk_display_get_default();
    GdkMonitor *monitor = gdk_display_get_primary_monitor(display);
    if (!monitor)
        monitor = gdk_display_get_monitor(display, 0);
    if (monitor) {
        GdkRectangle geom;
        gdk_monitor_get_geometry(monitor, &geom);
        *width = geom.width;
        *height = geom.height;
    }
}

static gboolean on_wallpaper_draw(GtkWidget *widget, cairo_t *cr, gpointer data)
{
    (void)data;
    int w = gtk_widget_get_allocated_width(widget);
    int h = gtk_widget_get_allocated_height(widget);

    cairo_pattern_t *bg = cairo_pattern_create_linear(0, 0, w, h);
    cairo_pattern_add_color_stop_rgb(bg, 0.0, 0.016, 0.031, 0.055);
    cairo_pattern_add_color_stop_rgb(bg, 0.55, 0.031, 0.063, 0.118);
    cairo_pattern_add_color_stop_rgb(bg, 1.0, 0.020, 0.035, 0.070);
    cairo_set_source(cr, bg);
    cairo_paint(cr);
    cairo_pattern_destroy(bg);

    /* cyan glow, upper right */
    cairo_pattern_t *glow = cairo_pattern_create_radial(w * 0.78, h * 0.20, 0,
                                                        w * 0.78, h * 0.20, h * 0.55);
    cairo_pattern_add_color_stop_rgba(glow, 0.0, 0.13, 0.83, 0.93, 0.16);
    cairo_pattern_add_color_stop_rgba(glow, 1.0, 0.13, 0.83, 0.93, 0.0);
    cairo_set_source(cr, glow);
    cairo_paint(cr);
    cairo_pattern_destroy(glow);

    /* violet glow, lower left */
    cairo_pattern_t *glow2 = cairo_pattern_create_radial(w * 0.15, h * 0.85, 0,
                                                         w * 0.15, h * 0.85, h * 0.45);
    cairo_pattern_add_color_stop_rgba(glow2, 0.0, 0.51, 0.55, 0.97, 0.10);
    cairo_pattern_add_color_stop_rgba(glow2, 1.0, 0.51, 0.55, 0.97, 0.0);
    cairo_set_source(cr, glow2);
    cairo_paint(cr);
    cairo_pattern_destroy(glow2);

    /* technical grid */
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, 0.13, 0.65, 0.85, 0.055);
    for (int x = 0; x < w; x += 48) {
        cairo_move_to(cr, x + 0.5, 0);
        cairo_line_to(cr, x + 0.5, h);
    }
    for (int y = 0; y < h; y += 48) {
        cairo_move_to(cr, 0, y + 0.5);
        cairo_line_to(cr, w, y + 0.5);
    }
    cairo_stroke(cr);

    /* static star field, deterministic */
    unsigned int seed = 0x5eed1234u;
    for (int i = 0; i < 90; i++) {
        seed = seed * 1664525u + 1013904223u;
        double x = (double)(seed & 0xffff) / 65535.0 * w;
        seed = seed * 1664525u + 1013904223u;
        double y = (double)(seed & 0xffff) / 65535.0 * h;
        double r = 0.5 + (double)((seed >> 16) & 0xff) / 255.0;
        cairo_set_source_rgba(cr, 0.55, 0.85, 1.0, 0.10 + 0.25 * r / 1.5);
        cairo_arc(cr, x, y, r, 0, 2 * G_PI);
        cairo_fill(cr);
    }

    /* frame line accent */
    cairo_set_source_rgba(cr, 0.13, 0.83, 0.93, 0.18);
    cairo_set_line_width(cr, 1.0);
    cairo_rectangle(cr, 26.5, 66.5, w - 53, h - 100);
    cairo_stroke(cr);

    return TRUE;
}

/* ---- power ------------------------------------------------------------ */

static void power_action(const char *action)
{
    char req[64];
    snprintf(req, sizeof(req), "SHUTDOWN %s", action);
    char *resp = apencore_init_rpc(req);
    char err[256];
    if (!resp || !apencore_rpc_ok(resp, err, sizeof(err))) {
        GtkWidget *dlg = gtk_message_dialog_new(NULL, GTK_DIALOG_MODAL,
                                                GTK_MESSAGE_ERROR,
                                                GTK_BUTTONS_CLOSE,
                                                "Could not contact apencore-init");
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg),
                                                 "%s",
                                                 resp ? err : "control socket unreachable");
        gtk_dialog_run(GTK_DIALOG(dlg));
        gtk_widget_destroy(dlg);
    } else {
        gtk_main_quit();
    }
    free(resp);
}

static void confirm_power(const char *action, const char *label)
{
    GtkWidget *dlg = gtk_message_dialog_new(GTK_WINDOW(panel_window),
                                            GTK_DIALOG_MODAL,
                                            GTK_MESSAGE_QUESTION,
                                            GTK_BUTTONS_NONE,
                                            "%s ApenCoreOS?", label);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dlg),
                                             "Unsaved work will be lost.");
    gtk_dialog_add_buttons(GTK_DIALOG(dlg), "Cancel", GTK_RESPONSE_CANCEL,
                           label, GTK_RESPONSE_YES, NULL);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_YES)
        power_action(action);
    gtk_widget_destroy(dlg);
}

static void on_power_off(GtkButton *button, gpointer data)
{
    (void)button;
    (void)data;
    confirm_power("poweroff", "Power Off");
}

static void on_reboot(GtkButton *button, gpointer data)
{
    (void)button;
    (void)data;
    confirm_power("reboot", "Reboot");
}

/* ---- launcher --------------------------------------------------------- */

static void launch_app(const char *command)
{
    GError *error = NULL;
    if (!g_spawn_command_line_async(command, &error)) {
        g_warning("launch failed for '%s': %s", command,
                  error ? error->message : "unknown");
        g_clear_error(&error);
    }
}

static void on_tile_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    const char *command = data;
    launch_app(command);
    gtk_widget_hide(launcher_window);
}

static gboolean on_launcher_key(GtkWidget *widget, GdkEventKey *event, gpointer data)
{
    (void)widget;
    (void)data;
    if (event->keyval == GDK_KEY_Escape) {
        gtk_widget_hide(launcher_window);
        return TRUE;
    }
    return FALSE;
}

static gboolean show_launcher_cb(gpointer data)
{
    (void)data;
    gtk_widget_show_all(launcher_window);
    gtk_window_present(GTK_WINDOW(launcher_window));
    return G_SOURCE_REMOVE;
}

static void build_launcher(void)
{
    launcher_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_decorated(GTK_WINDOW(launcher_window), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(launcher_window), 940, 620);
    gtk_window_set_position(GTK_WINDOW(launcher_window), GTK_WIN_POS_CENTER);
    gtk_window_set_keep_above(GTK_WINDOW(launcher_window), TRUE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(launcher_window), TRUE);
    gtk_window_set_type_hint(GTK_WINDOW(launcher_window), GDK_WINDOW_TYPE_HINT_DIALOG);

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    apencore_ui_class(outer, "launcher-overlay");
    gtk_container_set_border_width(GTK_CONTAINER(outer), 24);
    gtk_container_add(GTK_CONTAINER(launcher_window), outer);

    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *title = gtk_label_new("APPLICATIONS");
    apencore_ui_class(title, "launcher-title");
    gtk_box_pack_start(GTK_BOX(header), title, FALSE, FALSE, 0);
    GtkWidget *sub = gtk_label_new("ApenCoreOS 0.1.0 · Prototype");
    apencore_ui_class(sub, "launcher-sub");
    gtk_box_pack_start(GTK_BOX(header), sub, FALSE, FALSE, 0);
    GtkWidget *close = gtk_button_new_from_icon_name("window-close-symbolic",
                                                     GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_tooltip_text(close, "Close (Escape)");
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_widget_hide),
                             launcher_window);
    gtk_box_pack_end(GTK_BOX(header), close, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(outer), header, FALSE, FALSE, 0);

    GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_box_pack_start(GTK_BOX(outer), sep, FALSE, FALSE, 0);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 12);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
    gtk_grid_set_row_homogeneous(GTK_GRID(grid), TRUE);
    gtk_box_pack_start(GTK_BOX(outer), grid, TRUE, TRUE, 0);

    int count = (int)(sizeof(apps) / sizeof(apps[0]));
    for (int i = 0; i < count; i++) {
        GtkWidget *tile = gtk_button_new();
        apencore_ui_class(tile, "app-tile");
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
        gtk_container_set_border_width(GTK_CONTAINER(box), 6);
        GtkWidget *icon = gtk_image_new_from_icon_name(apps[i].icon, GTK_ICON_SIZE_DIALOG);
        gtk_image_set_pixel_size(GTK_IMAGE(icon), 48);
        gtk_box_pack_start(GTK_BOX(box), icon, FALSE, FALSE, 0);
        GtkWidget *tl = gtk_label_new(apps[i].title);
        apencore_ui_class(tl, "tile-title");
        gtk_box_pack_start(GTK_BOX(box), tl, FALSE, FALSE, 0);
        GtkWidget *dl = gtk_label_new(apps[i].desc);
        apencore_ui_class(dl, "tile-desc");
        gtk_label_set_line_wrap(GTK_LABEL(dl), TRUE);
        gtk_label_set_justify(GTK_LABEL(dl), GTK_JUSTIFY_CENTER);
        gtk_box_pack_start(GTK_BOX(box), dl, FALSE, FALSE, 0);
        gtk_container_add(GTK_CONTAINER(tile), box);
        g_signal_connect(tile, "clicked", G_CALLBACK(on_tile_clicked),
                         (gpointer)apps[i].command);
        gtk_grid_attach(GTK_GRID(grid), tile, i % 5, i / 5, 1, 1);
    }

    GtkWidget *footer = gtk_label_new("Click a tile to launch · 10 applications · GPL-3.0");
    apencore_ui_class(footer, "launcher-sub");
    gtk_box_pack_start(GTK_BOX(outer), footer, FALSE, FALSE, 0);

    g_signal_connect(launcher_window, "key-press-event",
                     G_CALLBACK(on_launcher_key), NULL);
    gtk_widget_show_all(launcher_window);
    gtk_widget_hide(launcher_window);
}

static gboolean on_toggle_signal(gpointer data)
{
    (void)data;
    if (gtk_widget_get_visible(launcher_window))
        gtk_widget_hide(launcher_window);
    else {
        gtk_widget_show_all(launcher_window);
        gtk_window_present(GTK_WINDOW(launcher_window));
    }
    return G_SOURCE_CONTINUE;
}

static void toggle_launcher(GtkButton *button, gpointer data)
{
    (void)button;
    (void)data;
    if (gtk_widget_get_visible(launcher_window)) {
        gtk_widget_hide(launcher_window);
    } else {
        gtk_widget_show_all(launcher_window);
        gtk_window_present(GTK_WINDOW(launcher_window));
    }
}

/* ---- panel ------------------------------------------------------------ */

static void on_launch_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    launch_app((const char *)data);
}

static GtkWidget *panel_button(const char *label, const char *icon, const char *command)
{
    GtkWidget *btn = gtk_button_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    GtkWidget *img = gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON);
    gtk_box_pack_start(GTK_BOX(box), img, FALSE, FALSE, 0);
    if (label) {
        GtkWidget *lbl = gtk_label_new(label);
        gtk_box_pack_start(GTK_BOX(box), lbl, FALSE, FALSE, 0);
    }
    gtk_container_add(GTK_CONTAINER(btn), box);
    gtk_widget_set_can_focus(btn, FALSE);
    if (command)
        g_signal_connect(btn, "clicked", G_CALLBACK(on_launch_clicked),
                         (gpointer)command);
    return btn;
}

static gboolean update_clock(gpointer data)
{
    (void)data;
    time_t now = time(NULL);
    struct tm tm;
    char buf[128];
    localtime_r(&now, &tm);
    strftime(buf, sizeof(buf), "%a %d %b  %H:%M:%S", &tm);
    if (clock_label)
        gtk_label_set_text(GTK_LABEL(clock_label), buf);
    if (power_label) {
        char info[256];
        snprintf(info, sizeof(info), "%s\n%s",
                 gtk_label_get_text(GTK_LABEL(power_label)),
                 "Power menu");
        (void)info;
    }
    return G_SOURCE_CONTINUE;
}

static gboolean update_telemetry(gpointer data)
{
    (void)data;
    double cpu = cpu_percent();
    double used = 0, total = 0;
    mem_percent(&used, &total);
    char markup[256];
    if (cpu < 0)
        snprintf(markup, sizeof(markup),
                 "CPU <span foreground='#22d3ee'>--</span>   MEM <span foreground='#a78bfa'>%.0f%%</span>",
                 used);
    else
        snprintf(markup, sizeof(markup),
                 "CPU <span foreground='#22d3ee'>%.0f%%</span>   MEM <span foreground='#a78bfa'>%.0f%%</span>",
                 cpu, used);
    if (telemetry_label)
        gtk_label_set_markup(GTK_LABEL(telemetry_label), markup);
    return G_SOURCE_CONTINUE;
}

static void build_panel(void)
{
    panel_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_decorated(GTK_WINDOW(panel_window), FALSE);
    gtk_window_set_type_hint(GTK_WINDOW(panel_window), GDK_WINDOW_TYPE_HINT_DOCK);
    gtk_window_set_keep_above(GTK_WINDOW(panel_window), TRUE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(panel_window), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(panel_window), TRUE);
    gtk_window_set_resizable(GTK_WINDOW(panel_window), FALSE);
    int screen_width, screen_height;
    screen_size(&screen_width, &screen_height);
    gtk_widget_set_size_request(panel_window, screen_width, 44);
    gtk_window_set_default_size(GTK_WINDOW(panel_window), screen_width, 44);
    gtk_window_move(GTK_WINDOW(panel_window), 0, 0);

    GtkWidget *panel = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    apencore_ui_class(panel, "panel");
    gtk_container_set_border_width(GTK_CONTAINER(panel), 4);
    gtk_container_add(GTK_CONTAINER(panel_window), panel);

    GtkWidget *brand = gtk_button_new();
    GtkWidget *brand_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *brand_dot = gtk_image_new_from_icon_name("view-app-grid-symbolic",
                                                        GTK_ICON_SIZE_BUTTON);
    gtk_box_pack_start(GTK_BOX(brand_box), brand_dot, FALSE, FALSE, 0);
    GtkWidget *brand_label = gtk_label_new("APENCORE");
    apencore_ui_class(brand_label, "brand");
    gtk_box_pack_start(GTK_BOX(brand_box), brand_label, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(brand), brand_box);
    gtk_widget_set_tooltip_text(brand, "Open the application launcher");
    g_signal_connect(brand, "clicked", G_CALLBACK(toggle_launcher), NULL);
    gtk_box_pack_start(GTK_BOX(panel), brand, FALSE, FALSE, 0);

    GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
    gtk_box_pack_start(GTK_BOX(panel), sep, FALSE, FALSE, 2);

    gtk_box_pack_start(GTK_BOX(panel),
                       panel_button("Files", "system-file-manager", "apencore-files"),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(panel),
                       panel_button("Terminal", "utilities-terminal", "apencore-terminal"),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(panel),
                       panel_button("Monitor", "utilities-system-monitor", "apencore-monitor"),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(panel),
                       panel_button("Settings", "preferences-system", "apencore-settings"),
                       FALSE, FALSE, 0);

    GtkWidget *spacer = gtk_label_new("");
    gtk_box_pack_start(GTK_BOX(panel), spacer, TRUE, TRUE, 0);

    telemetry_label = gtk_label_new("");
    apencore_ui_class(telemetry_label, "telemetry");
    gtk_widget_set_margin_end(telemetry_label, 14);
    gtk_box_pack_start(GTK_BOX(panel), telemetry_label, FALSE, FALSE, 0);

    clock_label = gtk_label_new("");
    apencore_ui_class(clock_label, "clock");
    gtk_widget_set_margin_end(clock_label, 10);
    gtk_box_pack_start(GTK_BOX(panel), clock_label, FALSE, FALSE, 0);

    GtkWidget *power_menu = gtk_menu_button_new();
    gtk_button_set_image(GTK_BUTTON(power_menu),
                         gtk_image_new_from_icon_name("system-shutdown-symbolic",
                                                      GTK_ICON_SIZE_BUTTON));
    gtk_widget_set_tooltip_text(power_menu, "Power");
    GtkWidget *popover = gtk_popover_new(power_menu);
    GtkWidget *pbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(pbox), 10);
    GtkWidget *plabel = gtk_label_new("Power");
    apencore_ui_class(plabel, "section-title");
    gtk_box_pack_start(GTK_BOX(pbox), plabel, FALSE, FALSE, 0);
    power_label = gtk_label_new("ApenCoreOS 0.1.0");
    apencore_ui_class(power_label, "dim");
    gtk_box_pack_start(GTK_BOX(pbox), power_label, FALSE, FALSE, 0);
    GtkWidget *off = gtk_button_new_with_label("Power Off");
    apencore_ui_class(off, "destructive-action");
    g_signal_connect(off, "clicked", G_CALLBACK(on_power_off), NULL);
    gtk_box_pack_start(GTK_BOX(pbox), off, FALSE, FALSE, 0);
    GtkWidget *reboot = gtk_button_new_with_label("Reboot");
    g_signal_connect(reboot, "clicked", G_CALLBACK(on_reboot), NULL);
    gtk_box_pack_start(GTK_BOX(pbox), reboot, FALSE, FALSE, 0);
    gtk_widget_show_all(pbox);
    gtk_container_add(GTK_CONTAINER(popover), pbox);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(power_menu), popover);
    gtk_box_pack_end(GTK_BOX(panel), power_menu, FALSE, FALSE, 0);

    gtk_widget_show_all(panel_window);
    update_clock(NULL);
    update_telemetry(NULL);
    g_timeout_add_seconds(1, update_clock, NULL);
    g_timeout_add_seconds(2, update_telemetry, NULL);
}

/* ---- wallpaper window ------------------------------------------------- */

static void build_wallpaper(void)
{
    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_window_set_type_hint(GTK_WINDOW(win), GDK_WINDOW_TYPE_HINT_DESKTOP);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(win), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(win), TRUE);
    gtk_window_set_keep_below(GTK_WINDOW(win), TRUE);
    gtk_window_set_title(GTK_WINDOW(win), "ApenCoreOS Desktop");
    int sw, sh;
    screen_size(&sw, &sh);
    gtk_widget_set_size_request(win, sw, sh);
    gtk_window_set_default_size(GTK_WINDOW(win), sw, sh);
    apencore_ui_class(win, "desktop-root");

    GtkWidget *overlay = gtk_overlay_new();
    GtkWidget *canvas = gtk_drawing_area_new();
    g_signal_connect(canvas, "draw", G_CALLBACK(on_wallpaper_draw), NULL);
    gtk_container_add(GTK_CONTAINER(overlay), canvas);

    GtkWidget *center = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_halign(center, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(center, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(center, 40);
    GtkWidget *title = gtk_label_new("APENCORE OS");
    apencore_ui_class(title, "wallpaper-title");
    gtk_box_pack_start(GTK_BOX(center), title, FALSE, FALSE, 0);
    GtkWidget *sub = gtk_label_new("INDUSTRIAL MICRO-OS  ·  PROTOTYPE 0.1.0");
    apencore_ui_class(sub, "wallpaper-sub");
    gtk_box_pack_start(GTK_BOX(center), sub, FALSE, FALSE, 0);
    GtkWidget *line = gtk_label_new("────────────────────────────────");
    apencore_ui_class(line, "wallpaper-foot");
    gtk_box_pack_start(GTK_BOX(center), line, FALSE, FALSE, 6);
    GtkWidget *foot = gtk_label_new("x86-64  ·  UEFI + BIOS  ·  custom init  ·  Linux 6.8 LTS core  ·  GPL-3.0");
    apencore_ui_class(foot, "wallpaper-foot");
    gtk_box_pack_start(GTK_BOX(center), foot, FALSE, FALSE, 0);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), center);

    GtkWidget *corner = gtk_label_new("ApenCoreOS Prototype 0.1.0  ·  /run/apencore/init.sock");
    apencore_ui_class(corner, "wallpaper-foot");
    gtk_widget_set_halign(corner, GTK_ALIGN_END);
    gtk_widget_set_valign(corner, GTK_ALIGN_END);
    gtk_widget_set_margin_end(corner, 34);
    gtk_widget_set_margin_bottom(corner, 30);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), corner);

    gtk_container_add(GTK_CONTAINER(win), overlay);
    gtk_widget_show_all(win);
    gtk_window_move(GTK_WINDOW(win), 0, 0);
}

int main(int argc, char **argv)
{
    gboolean show_launcher = FALSE;
    for (int i = 1; i < argc; i++)
        if (strcmp(argv[i], "--show-launcher") == 0)
            show_launcher = TRUE;

    gtk_init(&argc, &argv);
    apencore_ui_init();

    build_wallpaper();
    build_launcher();
    build_panel();
    g_unix_signal_add(SIGUSR1, on_toggle_signal, NULL);
    if (show_launcher)
        g_timeout_add(400, show_launcher_cb, NULL);

    gtk_main();
    return 0;
}
