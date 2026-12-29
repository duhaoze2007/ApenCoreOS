/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef APENCORE_UI_H
#define APENCORE_UI_H

#include <gtk/gtk.h>

/* Load the ApenCoreOS theme and dark settings for this process. */
void apencore_ui_init(void);

/* Add application-specific CSS on top of the common theme. */
void apencore_ui_add_css(const char *css);

/* Create a themed header bar.  subtitle may be NULL. */
GtkWidget *apencore_ui_header(const char *title, const char *subtitle);

/* Common window setup: title, default size, centered, dark theme. */
void apencore_ui_window(GtkWindow *window, const char *title, int width, int height);

/* Launch a program in the background (uses the inherited DISPLAY). */
void apencore_ui_launch(const char *command_line);

/* Shorthand for adding a CSS class to a widget. */
void apencore_ui_class(GtkWidget *widget, const char *css_class);

#endif /* APENCORE_UI_H */
