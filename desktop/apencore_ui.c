// SPDX-License-Identifier: GPL-3.0-or-later
#include "apencore_ui.h"

#include <stdio.h>

#define APENCORE_CSS_PATH "/usr/share/apencore/apencore.css"

static void load_css_data(const char *css)
{
    GtkCssProvider *provider = gtk_css_provider_new();
    GError *error = NULL;
    if (!gtk_css_provider_load_from_data(provider, css, -1, &error)) {
        g_warning("ApenCoreOS theme: %s", error ? error->message : "parse error");
        g_clear_error(&error);
    }
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
                                              GTK_STYLE_PROVIDER(provider),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(provider);
}

void apencore_ui_init(void)
{
    GtkSettings *settings = gtk_settings_get_default();
    if (settings)
        g_object_set(settings, "gtk-application-prefer-dark-theme", TRUE, NULL);

    GtkCssProvider *provider = gtk_css_provider_new();
    GError *error = NULL;
    if (!gtk_css_provider_load_from_path(provider, APENCORE_CSS_PATH, &error)) {
        g_warning("ApenCoreOS theme: %s", error ? error->message : "cannot load CSS");
        g_clear_error(&error);
    }
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
                                              GTK_STYLE_PROVIDER(provider),
                                              GTK_STYLE_PROVIDER_PRIORITY_USER);
    g_object_unref(provider);
}

void apencore_ui_add_css(const char *css)
{
    load_css_data(css);
}

GtkWidget *apencore_ui_header(const char *title, const char *subtitle)
{
    GtkWidget *bar = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(bar), TRUE);
    gtk_header_bar_set_title(GTK_HEADER_BAR(bar), title);
    if (subtitle)
        gtk_header_bar_set_subtitle(GTK_HEADER_BAR(bar), subtitle);
    gtk_widget_show(bar);
    return bar;
}

void apencore_ui_window(GtkWindow *window, const char *title, int width, int height)
{
    gtk_window_set_title(window, title);
    gtk_window_set_default_size(window, width, height);
    gtk_window_set_position(window, GTK_WIN_POS_CENTER);
    gtk_window_set_icon_name(window, "computer");
}

void apencore_ui_launch(const char *command_line)
{
    GError *error = NULL;
    if (!g_spawn_command_line_async(command_line, &error)) {
        g_warning("could not launch '%s': %s", command_line,
                  error ? error->message : "unknown error");
        g_clear_error(&error);
    }
}

void apencore_ui_class(GtkWidget *widget, const char *css_class)
{
    gtk_style_context_add_class(gtk_widget_get_style_context(widget), css_class);
}
