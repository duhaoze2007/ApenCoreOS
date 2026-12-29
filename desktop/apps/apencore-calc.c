// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * apencore-calc - standard four-function calculator for ApenCoreOS.
 */
#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "apencore_ui.h"

static GtkWidget *win, *display, *expr_label;
static char input[64] = "0";
static double accumulator;
static char pending;
static gboolean fresh = TRUE;
static gboolean error_state;

static void format_number(char *buf, size_t bufsz, double v)
{
    snprintf(buf, bufsz, "%.12g", v);
}

static double current_value(void)
{
    return atof(input);
}

static void show_error(const char *msg)
{
    error_state = TRUE;
    snprintf(input, sizeof(input), "%s", msg);
    gtk_entry_set_text(GTK_ENTRY(display), input);
}

static void refresh(void)
{
    if (!error_state)
        gtk_entry_set_text(GTK_ENTRY(display), input);
}

static void reset_all(void)
{
    snprintf(input, sizeof(input), "0");
    accumulator = 0;
    pending = 0;
    fresh = TRUE;
    error_state = FALSE;
    gtk_label_set_text(GTK_LABEL(expr_label), "");
    refresh();
}

static void clear_error_and_start(void)
{
    if (error_state) {
        error_state = FALSE;
        snprintf(input, sizeof(input), "0");
        fresh = TRUE;
        pending = 0;
        accumulator = 0;
        gtk_label_set_text(GTK_LABEL(expr_label), "");
    }
}

static void input_digit(char d)
{
    clear_error_and_start();
    if (fresh) {
        snprintf(input, sizeof(input), "%c", d);
        fresh = FALSE;
    } else if (strlen(input) < 22) {
        if (strcmp(input, "0") == 0)
            snprintf(input, sizeof(input), "%c", d);
        else
            strncat(input, &d, 1);
    }
    refresh();
}

static void input_dot(void)
{
    clear_error_and_start();
    if (fresh) {
        snprintf(input, sizeof(input), "0.");
        fresh = FALSE;
    } else if (!strchr(input, '.')) {
        strncat(input, ".", 1);
    }
    refresh();
}

static void compute_pending(void)
{
    double value = current_value();
    double result = accumulator;
    switch (pending) {
    case '+': result = accumulator + value; break;
    case '-': result = accumulator - value; break;
    case '*': result = accumulator * value; break;
    case '/':
        if (value == 0.0) {
            show_error("Error: divide by zero");
            pending = 0;
            return;
        }
        result = accumulator / value;
        break;
    case '%': result = accumulator * value / 100.0; break;
    default: result = value; break;
    }
    accumulator = result;
    format_number(input, sizeof(input), result);
    if (strlen(input) > 22)
        input[22] = '\0';
}

static const char *op_symbol(char op)
{
    switch (op) {
    case '+': return "+";
    case '-': return "−";
    case '*': return "×";
    case '/': return "÷";
    case '%': return "%";
    default: return "";
    }
}

static void choose_operator(char op)
{
    clear_error_and_start();
    if (pending && !fresh)
        compute_pending();
    else
        accumulator = current_value();
    if (error_state)
        return;
    pending = op;
    fresh = TRUE;
    char buf[128], num[64];
    format_number(num, sizeof(num), accumulator);
    snprintf(buf, sizeof(buf), "%s %s", num, op_symbol(op));
    gtk_label_set_text(GTK_LABEL(expr_label), buf);
    refresh();
}

static void apply_percent(void)
{
    clear_error_and_start();
    double value = current_value();
    if (pending && !fresh) {
        value = accumulator * value / 100.0;
        format_number(input, sizeof(input), value);
        fresh = TRUE;
        gtk_label_set_text(GTK_LABEL(expr_label), "%");
    } else {
        format_number(input, sizeof(input), value / 100.0);
        fresh = TRUE;
    }
    refresh();
}

static void evaluate(void)
{
    if (error_state || !pending)
        return;
    char num[64], buf[160];
    format_number(num, sizeof(num), accumulator);
    double right = current_value();
    snprintf(buf, sizeof(buf), "%s %s %s =", num, op_symbol(pending), input);
    char op = pending;
    compute_pending();
    pending = 0;
    fresh = TRUE;
    if (!error_state) {
        gtk_label_set_text(GTK_LABEL(expr_label), buf);
        char rhs[64];
        format_number(rhs, sizeof(rhs), right);
        (void)op;
        (void)rhs;
        refresh();
    }
}

static void backspace(void)
{
    clear_error_and_start();
    if (fresh)
        return;
    size_t n = strlen(input);
    if (n <= 1) {
        snprintf(input, sizeof(input), "0");
        fresh = TRUE;
    } else {
        input[n - 1] = '\0';
        if (n == 2 && input[0] == '-')
            snprintf(input, sizeof(input), "0");
    }
    refresh();
}

static void negate(void)
{
    clear_error_and_start();
    if (fresh) {
        format_number(input, sizeof(input), -current_value());
        fresh = FALSE;
    } else if (input[0] == '-') {
        memmove(input, input + 1, strlen(input));
    } else if (strcmp(input, "0") != 0) {
        char tmp[64];
        snprintf(tmp, sizeof(tmp), "-%s", input);
        snprintf(input, sizeof(input), "%s", tmp);
    }
    refresh();
}

static void handle_key_label(const char *label)
{
    if (strlen(label) == 1 && label[0] >= '0' && label[0] <= '9')
        input_digit(label[0]);
    else if (strcmp(label, ".") == 0)
        input_dot();
    else if (strcmp(label, "=") == 0)
        evaluate();
    else if (strcmp(label, "C") == 0 || strcmp(label, "AC") == 0)
        reset_all();
    else if (strcmp(label, "⌫") == 0)
        backspace();
    else if (strcmp(label, "±") == 0)
        negate();
    else if (strcmp(label, "+") == 0)
        choose_operator('+');
    else if (strcmp(label, "−") == 0)
        choose_operator('-');
    else if (strcmp(label, "×") == 0)
        choose_operator('*');
    else if (strcmp(label, "÷") == 0)
        choose_operator('/');
    else if (strcmp(label, "%") == 0)
        apply_percent();
}

static void on_button(GtkButton *button, gpointer data)
{
    (void)button;
    handle_key_label((const char *)data);
}

static gboolean on_key(GtkWidget *widget, GdkEventKey *event, gpointer data)
{
    (void)widget;
    (void)data;
    const char *label = NULL;
    switch (event->keyval) {
    case GDK_KEY_0: case GDK_KEY_KP_0: label = "0"; break;
    case GDK_KEY_1: case GDK_KEY_KP_1: label = "1"; break;
    case GDK_KEY_2: case GDK_KEY_KP_2: label = "2"; break;
    case GDK_KEY_3: case GDK_KEY_KP_3: label = "3"; break;
    case GDK_KEY_4: case GDK_KEY_KP_4: label = "4"; break;
    case GDK_KEY_5: case GDK_KEY_KP_5: label = "5"; break;
    case GDK_KEY_6: case GDK_KEY_KP_6: label = "6"; break;
    case GDK_KEY_7: case GDK_KEY_KP_7: label = "7"; break;
    case GDK_KEY_8: case GDK_KEY_KP_8: label = "8"; break;
    case GDK_KEY_9: case GDK_KEY_KP_9: label = "9"; break;
    case GDK_KEY_period: case GDK_KEY_KP_Decimal: label = "."; break;
    case GDK_KEY_plus: case GDK_KEY_KP_Add: label = "+"; break;
    case GDK_KEY_minus: case GDK_KEY_KP_Subtract: label = "−"; break;
    case GDK_KEY_asterisk: case GDK_KEY_KP_Multiply: label = "×"; break;
    case GDK_KEY_slash: case GDK_KEY_KP_Divide: label = "÷"; break;
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: case GDK_KEY_equal: label = "="; break;
    case GDK_KEY_BackSpace: label = "⌫"; break;
    case GDK_KEY_Escape: label = "C"; break;
    case GDK_KEY_percent: label = "%"; break;
    default: break;
    }
    if (label) {
        handle_key_label(label);
        return TRUE;
    }
    return FALSE;
}

int main(int argc, char **argv)
{
    gtk_init(&argc, &argv);
    apencore_ui_init();

    win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    apencore_ui_window(GTK_WINDOW(win), "ApenCoreOS Calculator", 380, 560);
    gtk_window_set_resizable(GTK_WINDOW(win), FALSE);
    gtk_window_set_titlebar(GTK_WINDOW(win),
                            apencore_ui_header("Calculator", "Standard · keyboard ready"));
    g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    g_signal_connect(win, "key-press-event", G_CALLBACK(on_key), NULL);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_set_border_width(GTK_CONTAINER(root), 14);
    gtk_container_add(GTK_CONTAINER(win), root);

    expr_label = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(expr_label), 1.0f);
    apencore_ui_class(expr_label, "dim");
    gtk_box_pack_start(GTK_BOX(root), expr_label, FALSE, FALSE, 0);

    display = gtk_entry_new();
    gtk_editable_set_editable(GTK_EDITABLE(display), FALSE);
    gtk_widget_set_can_focus(display, FALSE);
    gtk_entry_set_alignment(GTK_ENTRY(display), 1.0f);
    gtk_entry_set_text(GTK_ENTRY(display), "0");
    apencore_ui_class(display, "ac-calc-display");
    gtk_box_pack_start(GTK_BOX(root), display, FALSE, FALSE, 0);

    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
    gtk_grid_set_row_homogeneous(GTK_GRID(grid), TRUE);
    gtk_box_pack_start(GTK_BOX(root), grid, TRUE, TRUE, 0);

    static const char *keys[5][4] = {
        { "C", "⌫", "%", "÷" },
        { "7", "8", "9", "×" },
        { "4", "5", "6", "−" },
        { "1", "2", "3", "+" },
        { "±", "0", ".", "=" },
    };
    for (int r = 0; r < 5; r++) {
        for (int c = 0; c < 4; c++) {
            GtkWidget *btn = gtk_button_new_with_label(keys[r][c]);
            apencore_ui_class(btn, "ac-calc-button");
            if (strcmp(keys[r][c], "=") == 0)
                apencore_ui_class(btn, "suggested-action");
            if (c == 3 || strcmp(keys[r][c], "C") == 0)
                apencore_ui_class(btn, "ac-calc-op");
            g_signal_connect(btn, "clicked", G_CALLBACK(on_button),
                             (gpointer)keys[r][c]);
            gtk_grid_attach(GTK_GRID(grid), btn, c, r, 1, 1);
        }
    }

    apencore_ui_add_css(
        "entry.ac-calc-display { font-size: 28pt; font-weight: 700; padding: 10px 14px;"
        " background-color: #081120; border: 1px solid #1e3a5f; border-radius: 10px; }"
        "button.ac-calc-button { font-size: 15pt; min-height: 54px; min-width: 64px; }"
        "button.ac-calc-op { color: #22d3ee; font-weight: 700; }");

    gtk_widget_show_all(win);
    gtk_widget_grab_focus(win);
    gtk_main();
    return 0;
}
