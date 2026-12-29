// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * apencore-monitor - ApenCoreOS System Monitor.
 *
 * A self-contained task manager: CPU / memory usage, a small CPU history
 * graph, the process table read directly from /proc, and the ability to
 * terminate a process.  It also shows the ApenCore core module telemetry.
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <gtk/gtk.h>
#include <stdbool.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "apencore_ui.h"
#include "apencore_ipc.h"

#define HISTORY_LEN 60

struct proc_cpu {
    unsigned long long ticks;
    gint64 stamp_us;
};

static GtkWidget *cpu_label, *cpu_bar, *mem_label, *mem_bar, *load_label;
static GtkWidget *proc_count_label, *module_label, *cpu_graph;
static GtkListStore *proc_store;
static GtkWidget *proc_view;
static GHashTable *prev_cpu;
static double cpu_history[HISTORY_LEN];
static int history_pos;
static unsigned long long prev_total, prev_idle;
static int ncpu = 1;

static double read_cpu_percent(void)
{
    FILE *fp = fopen("/proc/stat", "r");
    if (!fp)
        return 0.0;
    char line[512];
    if (!fgets(line, sizeof(line), fp)) {
        fclose(fp);
        return 0.0;
    }
    fclose(fp);
    unsigned long long user = 0, nice = 0, system = 0, idle = 0, iowait = 0,
                       irq = 0, softirq = 0, steal = 0;
    sscanf(line, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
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
    double usage = 100.0 * (double)(dt - di) / (double)dt;
    if (usage < 0)
        usage = 0;
    if (usage > 100)
        usage = 100;
    return usage;
}

static void read_memory(double *used_pct, double *used_mb, double *total_mb)
{
    FILE *fp = fopen("/proc/meminfo", "r");
    long total = 0, avail = 0;
    if (fp) {
        char line[256];
        while (fgets(line, sizeof(line), fp)) {
            if (strncmp(line, "MemTotal:", 9) == 0)
                sscanf(line + 9, "%ld", &total);
            else if (strncmp(line, "MemAvailable:", 13) == 0)
                sscanf(line + 13, "%ld", &avail);
        }
        fclose(fp);
    }
    *total_mb = total / 1024.0;
    *used_mb = (total - avail) / 1024.0;
    *used_pct = total > 0 ? 100.0 * (double)(total - avail) / (double)total : 0.0;
}

static const char *uid_name(uid_t uid, char *buf, size_t bufsz)
{
    static struct passwd *pw;
    struct passwd pwd;
    char tmp[4096];
    if (getpwuid_r(uid, &pwd, tmp, sizeof(tmp), &pw) == 0 && pw) {
        snprintf(buf, bufsz, "%s", pwd.pw_name);
    } else {
        snprintf(buf, bufsz, "%u", (unsigned)uid);
    }
    return buf;
}

static bool read_process(pid_t pid, char *comm, size_t commsz, char *state,
                         char *user, size_t usersz, char *rss, size_t rsssz,
                         double *cpu_out)
{
    char path[64], line[2048];
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
    FILE *fp = fopen(path, "r");
    if (!fp)
        return false;
    if (!fgets(line, sizeof(line), fp)) {
        fclose(fp);
        return false;
    }
    fclose(fp);
    char *lp = strchr(line, '(');
    char *rp = strrchr(line, ')');
    if (!lp || !rp || rp <= lp)
        return false;
    size_t n = (size_t)(rp - lp - 1);
    if (n >= commsz)
        n = commsz - 1;
    memcpy(comm, lp + 1, n);
    comm[n] = '\0';

    /* token 0 after ') ' is state, tokens 11/12 are utime/stime */
    char *save = NULL;
    char *tok = strtok_r(rp + 1, " ", &save);
    int idx = 0;
    unsigned long long ticks = 0;
    state[0] = '?';
    state[1] = '\0';
    while (tok) {
        if (idx == 0)
            state[0] = tok[0];
        else if (idx == 11)
            ticks += strtoull(tok, NULL, 10);
        else if (idx == 12) {
            ticks += strtoull(tok, NULL, 10);
            break;
        }
        tok = strtok_r(NULL, " ", &save);
        idx++;
    }

    /* UID from /proc/<pid>/status */
    snprintf(path, sizeof(path), "/proc/%d/status", (int)pid);
    fp = fopen(path, "r");
    uid_t uid = 0;
    if (fp) {
        while (fgets(line, sizeof(line), fp)) {
            if (strncmp(line, "Uid:", 4) == 0) {
                unsigned u = 0;
                sscanf(line + 4, "%u", &u);
                uid = (uid_t)u;
                break;
            }
        }
        fclose(fp);
    }
    uid_name(uid, user, usersz);

    /* RSS from /proc/<pid>/statm (second field, in pages) */
    snprintf(path, sizeof(path), "/proc/%d/statm", (int)pid);
    fp = fopen(path, "r");
    long size_pages = 0, rss_pages = 0;
    if (fp) {
        if (fscanf(fp, "%ld %ld", &size_pages, &rss_pages) != 2)
            rss_pages = 0;
        fclose(fp);
    }
    (void)size_pages;
    snprintf(rss, rsssz, "%.1f MB",
             (double)rss_pages * (double)sysconf(_SC_PAGESIZE) / (1024.0 * 1024.0));

    gint64 now = g_get_monotonic_time();
    struct proc_cpu *prev = g_hash_table_lookup(prev_cpu, GUINT_TO_POINTER(pid));
    double cpu = 0.0;
    if (prev && now > prev->stamp_us) {
        double elapsed = (double)(now - prev->stamp_us) / 1e6;
        unsigned long long dticks = ticks >= prev->ticks ? ticks - prev->ticks : 0;
        cpu = 100.0 * (double)dticks / (elapsed * (double)sysconf(_SC_CLK_TCK) * ncpu);
        if (cpu < 0)
            cpu = 0;
    }
    if (prev) {
        prev->ticks = ticks;
        prev->stamp_us = now;
    } else {
        prev = g_new0(struct proc_cpu, 1);
        prev->ticks = ticks;
        prev->stamp_us = now;
        g_hash_table_insert(prev_cpu, GUINT_TO_POINTER(pid), prev);
    }
    *cpu_out = cpu;
    return true;
}

static gboolean on_cpu_graph_draw(GtkWidget *widget, cairo_t *cr, gpointer data)
{
    (void)data;
    int w = gtk_widget_get_allocated_width(widget);
    int h = gtk_widget_get_allocated_height(widget);
    cairo_set_source_rgb(cr, 0.031, 0.067, 0.125);
    cairo_paint(cr);

    cairo_set_source_rgba(cr, 0.13, 0.83, 0.93, 0.10);
    cairo_set_line_width(cr, 1.0);
    for (int i = 1; i < 4; i++) {
        cairo_move_to(cr, 0, h * i / 4.0);
        cairo_line_to(cr, w, h * i / 4.0);
    }
    cairo_stroke(cr);

    cairo_set_source_rgb(cr, 0.13, 0.83, 0.93);
    cairo_set_line_width(cr, 2.0);
    for (int i = 0; i < HISTORY_LEN; i++) {
        int idx = (history_pos + i) % HISTORY_LEN;
        double x = (double)i * w / (HISTORY_LEN - 1);
        double y = h - (cpu_history[idx] / 100.0) * (h - 4) - 2;
        if (i == 0)
            cairo_move_to(cr, x, y);
        else
            cairo_line_to(cr, x, y);
    }
    cairo_stroke(cr);
    return TRUE;
}

static void refresh_processes(void)
{
    gtk_list_store_clear(proc_store);
    DIR *dir = opendir("/proc");
    if (!dir)
        return;
    int count = 0;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        if (!isdigit((unsigned char)de->d_name[0]))
            continue;
        pid_t pid = (pid_t)atoi(de->d_name);
        if (pid <= 0)
            continue;
        char comm[256] = "", state[8] = "", user[64] = "", rss[32] = "";
        double cpu = 0;
        if (!read_process(pid, comm, sizeof(comm), state, user, sizeof(user),
                          rss, sizeof(rss), &cpu))
            continue;
        char cpu_s[32];
        snprintf(cpu_s, sizeof(cpu_s), "%.1f", cpu);
        GtkTreeIter iter;
        gtk_list_store_append(proc_store, &iter);
        gtk_list_store_set(proc_store, &iter, 0, (guint)pid, 1, user, 2, state,
                           3, rss, 4, cpu_s, 5, comm, -1);
        count++;
    }
    closedir(dir);
    char buf[64];
    snprintf(buf, sizeof(buf), "Processes: %d", count);
    gtk_label_set_text(GTK_LABEL(proc_count_label), buf);
}

static gboolean refresh_all(gpointer data)
{
    (void)data;
    double cpu = read_cpu_percent();
    cpu_history[history_pos] = cpu;
    history_pos = (history_pos + 1) % HISTORY_LEN;
    char buf[256];
    snprintf(buf, sizeof(buf), "%.1f%%", cpu);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(cpu_bar), cpu / 100.0);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(cpu_bar), buf);
    gtk_label_set_text(GTK_LABEL(cpu_label), "CPU usage (all cores)");

    double pct = 0, used_mb = 0, total_mb = 0;
    read_memory(&pct, &used_mb, &total_mb);
    snprintf(buf, sizeof(buf), "%.0f%%  (%.0f / %.0f MB)", pct, used_mb, total_mb);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(mem_bar), pct / 100.0);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(mem_bar), buf);

    char load[128] = "-";
    FILE *fp = fopen("/proc/loadavg", "r");
    if (fp) {
        if (fgets(load, sizeof(load), fp)) {
            char *nl = strchr(load, '\n');
            if (nl)
                *nl = '\0';
        }
        fclose(fp);
    }
    double up = 0;
    fp = fopen("/proc/uptime", "r");
    if (fp) {
        if (fscanf(fp, "%lf", &up) != 1)
            up = 0;
        fclose(fp);
    }
    snprintf(buf, sizeof(buf), "Load average: %s   ·   Uptime: %ldh %02ldm %02lds",
             load, (long)up / 3600, ((long)up % 3600) / 60, (long)up % 60);
    gtk_label_set_text(GTK_LABEL(load_label), buf);

    char *mod = apencore_ctl_rpc("MODULE_INFO");
    char err[256];
    if (mod && apencore_rpc_ok(mod, err, sizeof(err))) {
        char abi[16], wd[16], hb[64], procs[32], timed[32];
        apencore_kv(mod, "abi_version", abi, sizeof(abi));
        apencore_kv(mod, "watchdog_armed", wd, sizeof(wd));
        apencore_kv(mod, "heartbeat_count", hb, sizeof(hb));
        apencore_kv(mod, "procs", procs, sizeof(procs));
        apencore_kv(mod, "watchdog_timeout_ms", timed, sizeof(timed));
        snprintf(buf, sizeof(buf),
                 "apencore_core ABI %s   ·   kernel procs %s   ·   watchdog %s (timeout %s ms)   ·   heartbeats %s",
                 abi, procs, strcmp(wd, "1") == 0 ? "ARMED" : "disarmed", timed, hb);
        gtk_label_set_text(GTK_LABEL(module_label), buf);
    } else {
        gtk_label_set_text(GTK_LABEL(module_label), "apencore_core module not available");
    }
    free(mod);

    refresh_processes();
    gtk_widget_queue_draw(cpu_graph);
    return G_SOURCE_CONTINUE;
}

static void kill_selected(int sig)
{
    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(proc_view));
    GtkTreeModel *model;
    GtkTreeIter iter;
    if (!gtk_tree_selection_get_selected(sel, &model, &iter)) {
        GtkWidget *dlg = gtk_message_dialog_new(GTK_WINDOW(gtk_widget_get_toplevel(proc_view)),
                                                GTK_DIALOG_MODAL, GTK_MESSAGE_INFO,
                                                GTK_BUTTONS_CLOSE, "Select a process first.");
        gtk_dialog_run(GTK_DIALOG(dlg));
        gtk_widget_destroy(dlg);
        return;
    }
    guint pid = 0;
    char comm[256] = "";
    gtk_tree_model_get(model, &iter, 0, &pid, 5, comm, -1);
    if (pid <= 1 || (pid_t)pid == getpid()) {
        GtkWidget *dlg = gtk_message_dialog_new(GTK_WINDOW(gtk_widget_get_toplevel(proc_view)),
                                                GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING,
                                                GTK_BUTTONS_CLOSE,
                                                "Refusing to signal PID %u.", pid);
        gtk_dialog_run(GTK_DIALOG(dlg));
        gtk_widget_destroy(dlg);
        return;
    }
    char question[512];
    snprintf(question, sizeof(question), "%s process %u (%s)?",
             sig == SIGKILL ? "Force kill" : "End", pid, comm);
    GtkWidget *dlg = gtk_message_dialog_new(GTK_WINDOW(gtk_widget_get_toplevel(proc_view)),
                                            GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
                                            GTK_BUTTONS_YES_NO, "%s", question);
    int resp = gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
    if (resp != GTK_RESPONSE_YES)
        return;
    if (kill((pid_t)pid, sig) != 0) {
        char msg[256];
        snprintf(msg, sizeof(msg), "kill(%u): %s", pid, strerror(errno));
        GtkWidget *err = gtk_message_dialog_new(GTK_WINDOW(gtk_widget_get_toplevel(proc_view)),
                                                GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR,
                                                GTK_BUTTONS_CLOSE, "%s", msg);
        gtk_dialog_run(GTK_DIALOG(err));
        gtk_widget_destroy(err);
    }
    refresh_processes();
}

static void on_end_task(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    kill_selected(SIGTERM);
}

static void on_force_kill(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    kill_selected(SIGKILL);
}

int main(int argc, char **argv)
{
    ncpu = (int)sysconf(_SC_NPROCESSORS_ONLN);
    if (ncpu < 1)
        ncpu = 1;
    gtk_init(&argc, &argv);
    apencore_ui_init();
    prev_cpu = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);

    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    apencore_ui_window(GTK_WINDOW(win), "ApenCoreOS System Monitor", 1020, 700);
    gtk_window_set_titlebar(GTK_WINDOW(win),
                            apencore_ui_header("System Monitor", "Processes, resources and core module"));
    g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_set_border_width(GTK_CONTAINER(root), 16);
    gtk_container_add(GTK_CONTAINER(win), root);

    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_box_pack_start(GTK_BOX(root), top, FALSE, FALSE, 0);

    GtkWidget *left_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    apencore_ui_class(left_card, "card");
    gtk_box_pack_start(GTK_BOX(top), left_card, TRUE, TRUE, 0);

    cpu_label = gtk_label_new("CPU usage (all cores)");
    gtk_label_set_xalign(GTK_LABEL(cpu_label), 0.0f);
    gtk_box_pack_start(GTK_BOX(left_card), cpu_label, FALSE, FALSE, 0);
    cpu_bar = gtk_progress_bar_new();
    gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(cpu_bar), TRUE);
    gtk_box_pack_start(GTK_BOX(left_card), cpu_bar, FALSE, FALSE, 0);
    mem_label = gtk_label_new("Memory usage");
    gtk_label_set_xalign(GTK_LABEL(mem_label), 0.0f);
    gtk_box_pack_start(GTK_BOX(left_card), mem_label, FALSE, FALSE, 6);
    mem_bar = gtk_progress_bar_new();
    gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(mem_bar), TRUE);
    gtk_box_pack_start(GTK_BOX(left_card), mem_bar, FALSE, FALSE, 0);
    load_label = gtk_label_new("Load average: —");
    gtk_label_set_xalign(GTK_LABEL(load_label), 0.0f);
    apencore_ui_class(load_label, "dim");
    gtk_box_pack_start(GTK_BOX(left_card), load_label, FALSE, FALSE, 4);

    GtkWidget *right_card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    apencore_ui_class(right_card, "card");
    gtk_box_pack_start(GTK_BOX(top), right_card, TRUE, TRUE, 0);
    GtkWidget *graph_title = gtk_label_new("CPU history (last 60 samples)");
    gtk_label_set_xalign(GTK_LABEL(graph_title), 0.0f);
    apencore_ui_class(graph_title, "dim");
    gtk_box_pack_start(GTK_BOX(right_card), graph_title, FALSE, FALSE, 0);
    cpu_graph = gtk_drawing_area_new();
    gtk_widget_set_size_request(cpu_graph, 420, 110);
    g_signal_connect(cpu_graph, "draw", G_CALLBACK(on_cpu_graph_draw), NULL);
    gtk_box_pack_start(GTK_BOX(right_card), cpu_graph, TRUE, TRUE, 0);

    module_label = gtk_label_new("apencore_core module: reading…");
    gtk_label_set_xalign(GTK_LABEL(module_label), 0.0f);
    gtk_label_set_line_wrap(GTK_LABEL(module_label), TRUE);
    apencore_ui_class(module_label, "mono");
    gtk_box_pack_start(GTK_BOX(root), module_label, FALSE, FALSE, 0);

    GtkWidget *toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    proc_count_label = gtk_label_new("Processes: …");
    apencore_ui_class(proc_count_label, "dim");
    gtk_box_pack_start(GTK_BOX(toolbar), proc_count_label, FALSE, FALSE, 0);
    GtkWidget *spacer = gtk_label_new("");
    gtk_box_pack_start(GTK_BOX(toolbar), spacer, TRUE, TRUE, 0);
    GtkWidget *refresh = gtk_button_new_with_label("Refresh");
    g_signal_connect_swapped(refresh, "clicked", G_CALLBACK(refresh_all), NULL);
    GtkWidget *end = gtk_button_new_with_label("End Task");
    g_signal_connect(end, "clicked", G_CALLBACK(on_end_task), NULL);
    GtkWidget *force = gtk_button_new_with_label("Force Kill");
    apencore_ui_class(force, "destructive-action");
    g_signal_connect(force, "clicked", G_CALLBACK(on_force_kill), NULL);
    gtk_box_pack_end(GTK_BOX(toolbar), force, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(toolbar), end, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(toolbar), refresh, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), toolbar, FALSE, FALSE, 0);

    proc_store = gtk_list_store_new(6, G_TYPE_UINT, G_TYPE_STRING, G_TYPE_STRING,
                                    G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    proc_view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(proc_store));
    g_object_unref(proc_store);
    static const char *titles[] = { "PID", "USER", "STATE", "MEMORY", "CPU %", "COMMAND" };
    for (int i = 0; i < 6; i++) {
        GtkCellRenderer *r = gtk_cell_renderer_text_new();
        GtkTreeViewColumn *col = gtk_tree_view_column_new_with_attributes(
            titles[i], r, "text", i, NULL);
        gtk_tree_view_column_set_resizable(col, TRUE);
        if (i == 0)
            gtk_tree_view_column_set_sizing(col, GTK_TREE_VIEW_COLUMN_FIXED);
        if (i == 0)
            gtk_tree_view_column_set_fixed_width(col, 70);
        if (i == 1)
            gtk_tree_view_column_set_fixed_width(col, 90);
        if (i == 2)
            gtk_tree_view_column_set_fixed_width(col, 60);
        if (i == 3)
            gtk_tree_view_column_set_fixed_width(col, 100);
        if (i == 4)
            gtk_tree_view_column_set_fixed_width(col, 70);
        gtk_tree_view_append_column(GTK_TREE_VIEW(proc_view), col);
    }
    gtk_tree_view_set_headers_clickable(GTK_TREE_VIEW(proc_view), FALSE);
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scroll), proc_view);
    gtk_box_pack_start(GTK_BOX(root), scroll, TRUE, TRUE, 0);

    gtk_widget_show_all(win);
    refresh_all(NULL);
    g_timeout_add_seconds(2, refresh_all, NULL);
    gtk_main();
    return 0;
}
