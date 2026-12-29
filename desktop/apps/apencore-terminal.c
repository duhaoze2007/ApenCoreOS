// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * apencore-terminal - graphical terminal for ApenCoreOS, built on VTE.
 */
#include <gtk/gtk.h>
#include <stdlib.h>
#include <string.h>
#include <vte/vte.h>

#include "apencore_ui.h"

static GtkWidget *win;

static void on_spawn_ready(VteTerminal *terminal, GPid pid, GError *error, gpointer data)
{
    (void)terminal;
    (void)pid;
    (void)data;
    if (error) {
        g_warning("terminal spawn: %s", error->message);
        g_error_free(error);
    }
}

static void on_child_exited(VteTerminal *terminal, gint status, gpointer data)
{
    (void)terminal;
    (void)status;
    (void)data;
    if (win)
        gtk_widget_destroy(win);
}

int main(int argc, char **argv)
{
    gtk_init(&argc, &argv);
    apencore_ui_init();

    win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    apencore_ui_window(GTK_WINDOW(win), "ApenCoreOS Terminal", 920, 600);
    gtk_window_set_titlebar(GTK_WINDOW(win),
                            apencore_ui_header("Terminal", "bash · ApenCoreOS"));
    g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *term = vte_terminal_new();
    vte_terminal_set_scrollback_lines(VTE_TERMINAL(term), 10000);
    vte_terminal_set_cursor_blink_mode(VTE_TERMINAL(term), VTE_CURSOR_BLINK_OFF);
    vte_terminal_set_scroll_on_output(VTE_TERMINAL(term), FALSE);

    PangoFontDescription *font = pango_font_description_from_string("DejaVu Sans Mono 11");
    vte_terminal_set_font(VTE_TERMINAL(term), font);
    pango_font_description_free(font);

    GdkRGBA fg = { 0.88, 0.92, 0.97, 1.0 };
    GdkRGBA bg = { 0.031, 0.067, 0.125, 1.0 };
    vte_terminal_set_colors(VTE_TERMINAL(term), &fg, &bg, NULL, 0);

    g_signal_connect(term, "child-exited", G_CALLBACK(on_child_exited), NULL);
    gtk_container_add(GTK_CONTAINER(win), term);
    gtk_widget_show_all(win);

    const char *home = g_getenv("HOME");
    if (!home || !home[0])
        home = "/root";
    char *cwd = g_strdup(home);
    char *envv[] = {
        (char *)"TERM=xterm-256color",
        (char *)"COLORTERM=truecolor",
        (char *)"LANG=en_US.UTF-8",
        (char *)"HOME=/root",
        (char *)"PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
        NULL,
    };
    char *argv_bash[] = { (char *)"/bin/bash", (char *)"-l", NULL };
    vte_terminal_spawn_async(VTE_TERMINAL(term), VTE_PTY_DEFAULT, cwd, argv_bash,
                             envv, G_SPAWN_DEFAULT, NULL, NULL, NULL, -1, NULL,
                             on_spawn_ready, NULL);
    g_free(cwd);
    gtk_widget_grab_focus(term);
    gtk_main();
    return 0;
}
