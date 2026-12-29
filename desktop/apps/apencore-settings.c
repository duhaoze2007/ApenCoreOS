// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * apencore-settings - ApenCoreOS Control Panel.
 *
 * System, network and heartbeat settings.  All privileged changes are
 * performed by apencored through its control socket.
 */
#include <gtk/gtk.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "apencore_ui.h"
#include "apencore_ipc.h"

static GtkWidget *hostname_entry, *timezone_combo, *date_entry, *time_entry;
static GtkWidget *system_status, *sys_info_label, *uptime_label;

static GtkWidget *iface_combo, *net_info_label, *cidr_entry, *gw_entry, *net_status;
static char net_iface[32] = "";

static GtkWidget *wd_status, *wd_spin, *wd_count, *wd_msg;

static GtkWidget *hw_label;

static void set_status(GtkWidget *label, const char *text, int kind)
{
    GtkStyleContext *ctx = gtk_widget_get_style_context(label);
    gtk_style_context_remove_class(ctx, "success");
    gtk_style_context_remove_class(ctx, "error");
    gtk_style_context_remove_class(ctx, "dim");
    gtk_style_context_add_class(ctx, kind == 0 ? "success" : kind > 0 ? "error" : "dim");
    gtk_label_set_text(GTK_LABEL(label), text);
}

static const char *get_kv(const char *resp, const char *key, const char *fallback,
                          char *buf, size_t bufsz)
{
    if (apencore_kv(resp, key, buf, bufsz))
        return buf;
    return fallback;
}

static void fill_system_info(void)
{
    char *resp = apencore_ctl_rpc("INFO");
    if (!resp) {
        gtk_label_set_text(GTK_LABEL(sys_info_label), "apencored is not reachable");
        return;
    }
    char err[256];
    if (!apencore_rpc_ok(resp, err, sizeof(err))) {
        gtk_label_set_text(GTK_LABEL(sys_info_label), err);
        free(resp);
        return;
    }
    char host[128], kernel[128], tz[128], dt[128], memt[64], mema[64], cpus[32];
    char buf[1024];
    snprintf(buf, sizeof(buf),
             "Hostname   %s\n"
             "Kernel     %s\n"
             "CPU cores  %s\n"
             "Memory     %.1f GiB total / %.1f GiB available\n"
             "Timezone   %s\n"
             "Date/time  %s",
             get_kv(resp, "hostname", "-", host, sizeof(host)),
             get_kv(resp, "kernel", "-", kernel, sizeof(kernel)),
             get_kv(resp, "cpus", "-", cpus, sizeof(cpus)),
             atoll(get_kv(resp, "mem_total_kb", "0", memt, sizeof(memt))) / 1048576.0,
             atoll(get_kv(resp, "mem_available_kb", "0", mema, sizeof(mema))) / 1048576.0,
             get_kv(resp, "timezone", "-", tz, sizeof(tz)),
             get_kv(resp, "datetime", "-", dt, sizeof(dt)));
    gtk_label_set_text(GTK_LABEL(sys_info_label), buf);

    long uptime = atol(get_kv(resp, "uptime", "0", buf, sizeof(buf)));
    char up[64];
    snprintf(up, sizeof(up), "Uptime: %ldh %02ldm %02lds", uptime / 3600,
             (uptime % 3600) / 60, uptime % 60);
    gtk_label_set_text(GTK_LABEL(uptime_label), up);

    char *hw = apencore_ctl_rpc("HWINFO");
    if (hw && apencore_rpc_ok(hw, err, sizeof(err))) {
        char cpu[256], vendor[128], product[128], bios[128], arch[64], kver[128];
        char text[1024];
        snprintf(text, sizeof(text),
                 "Processor   %s\n"
                 "Architecture %s\n"
                 "Firmware    %s\n"
                 "BIOS        %s\n"
                 "System      %s %s\n"
                 "Kernel      %s\n"
                 "ApenCoreOS  0.1.0 Prototype (GPL-3.0)",
                 get_kv(hw, "cpu", "-", cpu, sizeof(cpu)),
                 get_kv(hw, "arch", "-", arch, sizeof(arch)),
                 "UEFI / BIOS (GRUB2 hybrid)",
                 get_kv(hw, "bios", "-", bios, sizeof(bios)),
                 get_kv(hw, "vendor", "-", vendor, sizeof(vendor)),
                 get_kv(hw, "product", "-", product, sizeof(product)),
                 get_kv(hw, "kernel", "-", kver, sizeof(kver)));
        gtk_label_set_text(GTK_LABEL(hw_label), text);
    }
    free(hw);
    free(resp);
}

static void fill_watchdog(void)
{
    char *resp = apencore_ctl_rpc("WATCHDOG STATUS");
    if (!resp) {
        set_status(wd_status, "apencored is not reachable", 1);
        return;
    }
    char err[256];
    if (!apencore_rpc_ok(resp, err, sizeof(err))) {
        set_status(wd_status, err, 1);
        free(resp);
        return;
    }
    char armed[16], timeout[32], hb[64];
    int is_armed = strcmp(get_kv(resp, "armed", "0", armed, sizeof(armed)), "1") == 0;
    set_status(wd_status, is_armed ? "ARMED — heartbeat supervision active" :
                                    "DISARMED — idle", is_armed ? 0 : -1);
    snprintf(timeout, sizeof(timeout), "%s",
             get_kv(resp, "timeout_ms", "0", timeout, sizeof(timeout)));
    char text[256];
    snprintf(text, sizeof(text), "Timeout: %s ms   ·   Reboot on timeout: %s",
             timeout,
             strcmp(get_kv(resp, "reboot_on_timeout", "0", hb, sizeof(hb)), "1") == 0
                 ? "yes" : "no");
    gtk_label_set_text(GTK_LABEL(wd_count), text);
    (void)hb;
    free(resp);
}

static void refresh_interfaces(void)
{
    char *resp = apencore_ctl_rpc("NET_LIST");
    char err[256];
    if (!resp || !apencore_rpc_ok(resp, err, sizeof(err))) {
        gtk_label_set_text(GTK_LABEL(net_info_label), "network information unavailable");
        free(resp);
        return;
    }
    char current[32] = "";
    if (gtk_combo_box_get_active_id(GTK_COMBO_BOX(iface_combo)))
        snprintf(current, sizeof(current), "%s",
                 gtk_combo_box_get_active_id(GTK_COMBO_BOX(iface_combo)));

    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(iface_combo));
    char *line = strchr(resp, '\n');
    if (line)
        line++;
    char first[32] = "";
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl)
            *nl = '\0';
        if (strncmp(line, "IF\t", 3) == 0) {
            char *fields[7] = { NULL };
            int nf = 0;
            char *p = line;
            while (nf < 7) {
                fields[nf++] = p;
                char *tab = strchr(p, '\t');
                if (!tab)
                    break;
                *tab = '\0';
                p = tab + 1;
            }
            if (nf >= 7 && fields[1][0]) {
                gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(iface_combo),
                                          fields[1], fields[1]);
                if (!first[0])
                    snprintf(first, sizeof(first), "%s", fields[1]);
            }
        }
        if (!nl)
            break;
        line = nl + 1;
    }
    if (current[0])
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(iface_combo), current);
    else if (first[0])
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(iface_combo), first);
    else
        gtk_label_set_text(GTK_LABEL(net_info_label), "No network interfaces found.");
    free(resp);
}

static void refresh_net_info(void)
{
    const char *iface = gtk_combo_box_get_active_id(GTK_COMBO_BOX(iface_combo));
    if (!iface) {
        gtk_label_set_text(GTK_LABEL(net_info_label), "No interface selected.");
        return;
    }
    snprintf(net_iface, sizeof(net_iface), "%s", iface);
    char *resp = apencore_ctl_rpc("NET_LIST");
    char err[256];
    if (!resp || !apencore_rpc_ok(resp, err, sizeof(err))) {
        gtk_label_set_text(GTK_LABEL(net_info_label), "network information unavailable");
        free(resp);
        return;
    }
    char *line = strchr(resp, '\n');
    if (line)
        line++;
    bool found = false;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl)
            *nl = '\0';
        if (strncmp(line, "IF\t", 3) == 0) {
            char *fields[7] = { NULL };
            int nf = 0;
            char *p = line;
            while (nf < 7) {
                fields[nf++] = p;
                char *tab = strchr(p, '\t');
                if (!tab)
                    break;
                *tab = '\0';
                p = tab + 1;
            }
            if (nf >= 7 && strcmp(fields[1], iface) == 0) {
                char text[512];
                snprintf(text, sizeof(text),
                         "Interface  %s (%s)\nMAC        %s\nIPv4       %s\nRX bytes   %s\nTX bytes   %s",
                         fields[1], fields[2], fields[3], fields[4], fields[5],
                         fields[6]);
                gtk_label_set_text(GTK_LABEL(net_info_label), text);
                found = true;
            }
        }
        if (!nl)
            break;
        line = nl + 1;
    }
    if (!found)
        gtk_label_set_text(GTK_LABEL(net_info_label), "Interface details unavailable.");
    free(resp);
}

static gboolean tick(gpointer data)
{
    (void)data;
    fill_system_info();
    fill_watchdog();
    if (gtk_combo_box_get_active(GTK_COMBO_BOX(iface_combo)) >= 0)
        refresh_net_info();
    return G_SOURCE_CONTINUE;
}

static void on_apply_hostname(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    const char *name = gtk_entry_get_text(GTK_ENTRY(hostname_entry));
    if (!name || !name[0]) {
        set_status(system_status, "Enter a hostname first.", 1);
        return;
    }
    char req[256];
    snprintf(req, sizeof(req), "SET_HOSTNAME %s", name);
    char *resp = apencore_ctl_rpc(req);
    char err[256];
    if (!resp) {
        set_status(system_status, "apencored is not reachable.", 1);
        return;
    }
    if (apencore_rpc_ok(resp, err, sizeof(err))) {
        set_status(system_status, "Hostname updated.", 0);
        gtk_entry_set_text(GTK_ENTRY(hostname_entry), "");
    } else {
        set_status(system_status, err, 1);
    }
    free(resp);
    fill_system_info();
}

static void on_apply_timezone(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    const char *zone = gtk_combo_box_get_active_id(GTK_COMBO_BOX(timezone_combo));
    if (!zone) {
        set_status(system_status, "Select a timezone first.", 1);
        return;
    }
    char req[256];
    snprintf(req, sizeof(req), "SET_TIMEZONE %s", zone);
    char *resp = apencore_ctl_rpc(req);
    char err[256];
    if (!resp) {
        set_status(system_status, "apencored is not reachable.", 1);
        return;
    }
    if (apencore_rpc_ok(resp, err, sizeof(err)))
        set_status(system_status, "Timezone updated.", 0);
    else
        set_status(system_status, err, 1);
    free(resp);
    fill_system_info();
}

static void on_set_time(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    const char *date = gtk_entry_get_text(GTK_ENTRY(date_entry));
    const char *time = gtk_entry_get_text(GTK_ENTRY(time_entry));
    int y = 0, mo = 0, da = 0, h = 0, mi = 0, s = 0;
    if (sscanf(date, "%d-%d-%d", &y, &mo, &da) != 3 ||
        sscanf(time, "%d:%d:%d", &h, &mi, &s) != 3) {
        set_status(system_status, "Use YYYY-MM-DD and HH:MM:SS.", 1);
        return;
    }
    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = y - 1900;
    tm.tm_mon = mo - 1;
    tm.tm_mday = da;
    tm.tm_hour = h;
    tm.tm_min = mi;
    tm.tm_sec = s;
    tm.tm_isdst = -1;
    time_t epoch = mktime(&tm);
    if (epoch < 0) {
        set_status(system_status, "Invalid date/time.", 1);
        return;
    }
    char req[128];
    snprintf(req, sizeof(req), "SET_TIME %lld", (long long)epoch);
    char *resp = apencore_ctl_rpc(req);
    char err[256];
    if (!resp) {
        set_status(system_status, "apencored is not reachable.", 1);
        return;
    }
    if (apencore_rpc_ok(resp, err, sizeof(err)))
        set_status(system_status, "System clock updated.", 0);
    else
        set_status(system_status, err, 1);
    free(resp);
}

static void on_iface_changed(GtkComboBox *combo, gpointer d)
{
    (void)combo;
    (void)d;
    refresh_net_info();
}

static void on_dhcp(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    if (!net_iface[0]) {
        set_status(net_status, "Select an interface first.", 1);
        return;
    }
    set_status(net_status, "Requesting a DHCP lease…", -1);
    char req[128];
    snprintf(req, sizeof(req), "NET_DHCP %s", net_iface);
    char *resp = apencore_ctl_rpc(req);
    char err[256];
    if (!resp) {
        set_status(net_status, "apencored is not reachable.", 1);
        return;
    }
    if (apencore_rpc_ok(resp, err, sizeof(err)))
        set_status(net_status, "DHCP lease obtained.", 0);
    else
        set_status(net_status, err, 1);
    free(resp);
    refresh_interfaces();
    refresh_net_info();
}

static void on_static(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    if (!net_iface[0]) {
        set_status(net_status, "Select an interface first.", 1);
        return;
    }
    const char *cidr = gtk_entry_get_text(GTK_ENTRY(cidr_entry));
    const char *gw = gtk_entry_get_text(GTK_ENTRY(gw_entry));
    if (!cidr[0]) {
        set_status(net_status, "Enter an address in CIDR form, e.g. 10.0.2.15/24.", 1);
        return;
    }
    char req[256];
    snprintf(req, sizeof(req), "NET_STATIC %s %s %s", net_iface, cidr, gw);
    char *resp = apencore_ctl_rpc(req);
    char err[256];
    if (!resp) {
        set_status(net_status, "apencored is not reachable.", 1);
        return;
    }
    if (apencore_rpc_ok(resp, err, sizeof(err)))
        set_status(net_status, "Static configuration applied.", 0);
    else
        set_status(net_status, err, 1);
    free(resp);
    refresh_net_info();
}

static void on_wd_arm(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    int sec = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(wd_spin));
    char req[128];
    snprintf(req, sizeof(req), "WATCHDOG ARM %d", sec);
    char *resp = apencore_ctl_rpc(req);
    char err[256];
    if (!resp) {
        set_status(wd_msg, "apencored is not reachable.", 1);
        return;
    }
    if (apencore_rpc_ok(resp, err, sizeof(err)))
        set_status(wd_msg, "Watchdog armed. apencore-heartbeat keeps it alive.", 0);
    else
        set_status(wd_msg, err, 1);
    free(resp);
    fill_watchdog();
}

static void on_wd_ping(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    char *resp = apencore_ctl_rpc("WATCHDOG PING");
    char err[256];
    if (resp && apencore_rpc_ok(resp, err, sizeof(err)))
        set_status(wd_msg, "Heartbeat sent.", 0);
    else
        set_status(wd_msg, resp ? err : "apencored is not reachable.", 1);
    free(resp);
    fill_watchdog();
}

static void on_wd_disarm(GtkButton *b, gpointer d)
{
    (void)b;
    (void)d;
    char *resp = apencore_ctl_rpc("WATCHDOG DISARM");
    char err[256];
    if (resp && apencore_rpc_ok(resp, err, sizeof(err)))
        set_status(wd_msg, "Watchdog disarmed.", 0);
    else
        set_status(wd_msg, resp ? err : "apencored is not reachable.", 1);
    free(resp);
    fill_watchdog();
}

static GtkWidget *labeled(const char *text, GtkWidget *widget)
{
    GtkWidget *label = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_widget_set_size_request(label, 130, -1);
    apencore_ui_class(label, "dim");
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_pack_start(GTK_BOX(box), label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), widget, FALSE, FALSE, 0);
    return box;
}

static GtkWidget *tab_page(void)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_container_set_border_width(GTK_CONTAINER(box), 22);
    return box;
}

static GtkWidget *build_system_tab(void)
{
    GtkWidget *page = tab_page();

    GtkWidget *host_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    hostname_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(hostname_entry), "new hostname, e.g. line7-gateway");
    gtk_entry_set_width_chars(GTK_ENTRY(hostname_entry), 28);
    GtkWidget *happly = gtk_button_new_with_label("Apply");
    g_signal_connect(happly, "clicked", G_CALLBACK(on_apply_hostname), NULL);
    gtk_box_pack_start(GTK_BOX(host_box), hostname_entry, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(host_box), happly, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), labeled("Hostname", host_box), FALSE, FALSE, 0);

    GtkWidget *tz_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    timezone_combo = gtk_combo_box_text_new();
    gtk_widget_set_size_request(timezone_combo, 260, -1);
    FILE *fp = fopen("/usr/share/zoneinfo/zone.tab", "r");
    if (fp) {
        char line[512];
        while (fgets(line, sizeof(line), fp)) {
            if (line[0] == '#')
                continue;
            char *nl = strchr(line, '\n');
            if (nl)
                *nl = '\0';
            char *p1 = strchr(line, '\t');
            if (!p1)
                continue;
            char *p2 = strchr(p1 + 1, '\t');
            if (!p2)
                continue;
            char *zone = p2 + 1;
            char *p3 = strchr(zone, '\t');
            if (p3)
                *p3 = '\0';
            if (zone[0])
                gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(timezone_combo), zone, zone);
        }
        fclose(fp);
    }
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(timezone_combo), "UTC", "UTC");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(timezone_combo), "Etc/UTC", "Etc/UTC");
    GtkWidget *tzapply = gtk_button_new_with_label("Apply");
    g_signal_connect(tzapply, "clicked", G_CALLBACK(on_apply_timezone), NULL);
    gtk_box_pack_start(GTK_BOX(tz_box), timezone_combo, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(tz_box), tzapply, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), labeled("Timezone", tz_box), FALSE, FALSE, 0);

    GtkWidget *time_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    date_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(date_entry), "YYYY-MM-DD");
    gtk_entry_set_width_chars(GTK_ENTRY(date_entry), 12);
    time_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(time_entry), "HH:MM:SS");
    gtk_entry_set_width_chars(GTK_ENTRY(time_entry), 9);
    GtkWidget *tapply = gtk_button_new_with_label("Set Clock");
    g_signal_connect(tapply, "clicked", G_CALLBACK(on_set_time), NULL);
    gtk_box_pack_start(GTK_BOX(time_box), date_entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(time_box), time_entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(time_box), tapply, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), labeled("Date & time", time_box), FALSE, FALSE, 0);

    system_status = gtk_label_new("Ready.");
    gtk_label_set_xalign(GTK_LABEL(system_status), 0.0f);
    apencore_ui_class(system_status, "dim");
    gtk_box_pack_start(GTK_BOX(page), system_status, FALSE, FALSE, 0);

    GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_box_pack_start(GTK_BOX(page), sep, FALSE, FALSE, 4);

    uptime_label = gtk_label_new("Uptime: —");
    gtk_label_set_xalign(GTK_LABEL(uptime_label), 0.0f);
    gtk_box_pack_start(GTK_BOX(page), uptime_label, FALSE, FALSE, 0);

    sys_info_label = gtk_label_new("Collecting system information…");
    gtk_label_set_xalign(GTK_LABEL(sys_info_label), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(sys_info_label), TRUE);
    apencore_ui_class(sys_info_label, "mono");
    gtk_box_pack_start(GTK_BOX(page), sys_info_label, FALSE, FALSE, 0);

    return page;
}

static GtkWidget *build_network_tab(void)
{
    GtkWidget *page = tab_page();

    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    iface_combo = gtk_combo_box_text_new();
    gtk_widget_set_size_request(iface_combo, 180, -1);
    g_signal_connect(iface_combo, "changed", G_CALLBACK(on_iface_changed), NULL);
    GtkWidget *refresh = gtk_button_new_with_label("Refresh");
    g_signal_connect_swapped(refresh, "clicked", G_CALLBACK(refresh_interfaces), NULL);
    gtk_box_pack_start(GTK_BOX(top), iface_combo, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(top), refresh, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), labeled("Interface", top), FALSE, FALSE, 0);

    net_info_label = gtk_label_new("No interface selected.");
    gtk_label_set_xalign(GTK_LABEL(net_info_label), 0.0f);
    apencore_ui_class(net_info_label, "mono");
    gtk_box_pack_start(GTK_BOX(page), net_info_label, FALSE, FALSE, 0);

    GtkWidget *dhcp_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *dhcp_btn = gtk_button_new_with_label("Obtain automatically (DHCP)");
    g_signal_connect(dhcp_btn, "clicked", G_CALLBACK(on_dhcp), NULL);
    gtk_box_pack_start(GTK_BOX(dhcp_box), dhcp_btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), labeled("IPv4 address", dhcp_box), FALSE, FALSE, 0);

    GtkWidget *static_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    cidr_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(cidr_entry), "192.168.1.50/24");
    gtk_entry_set_width_chars(GTK_ENTRY(cidr_entry), 18);
    gw_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(gw_entry), "gateway (optional)");
    gtk_entry_set_width_chars(GTK_ENTRY(gw_entry), 18);
    GtkWidget *sapply = gtk_button_new_with_label("Apply static");
    g_signal_connect(sapply, "clicked", G_CALLBACK(on_static), NULL);
    gtk_box_pack_start(GTK_BOX(static_box), cidr_entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(static_box), gw_entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(static_box), sapply, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), labeled("Static IPv4", static_box), FALSE, FALSE, 0);

    net_status = gtk_label_new("Changes are applied immediately.");
    gtk_label_set_xalign(GTK_LABEL(net_status), 0.0f);
    apencore_ui_class(net_status, "dim");
    gtk_box_pack_start(GTK_BOX(page), net_status, FALSE, FALSE, 0);
    return page;
}

static GtkWidget *build_watchdog_tab(void)
{
    GtkWidget *page = tab_page();

    GtkWidget *intro = gtk_label_new(
        "The ApenCore core module can supervise userspace with a software "
        "heartbeat. While armed, apencore-heartbeat must ping the kernel "
        "before the deadline, otherwise the machine is restarted. Arming is "
        "always an explicit action and is cleared on every boot.");
    gtk_label_set_line_wrap(GTK_LABEL(intro), TRUE);
    gtk_label_set_xalign(GTK_LABEL(intro), 0.0f);
    gtk_label_set_max_width_chars(GTK_LABEL(intro), 78);
    apencore_ui_class(intro, "dim");
    gtk_box_pack_start(GTK_BOX(page), intro, FALSE, FALSE, 0);

    wd_status = gtk_label_new("Reading watchdog state…");
    gtk_label_set_xalign(GTK_LABEL(wd_status), 0.0f);
    gtk_box_pack_start(GTK_BOX(page), wd_status, FALSE, FALSE, 0);

    wd_count = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(wd_count), 0.0f);
    apencore_ui_class(wd_count, "mono");
    gtk_box_pack_start(GTK_BOX(page), wd_count, FALSE, FALSE, 0);

    GtkWidget *controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *lbl = gtk_label_new("Timeout (seconds)");
    wd_spin = gtk_spin_button_new_with_range(2, 86400, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(wd_spin), 30);
    GtkWidget *arm = gtk_button_new_with_label("Arm");
    g_signal_connect(arm, "clicked", G_CALLBACK(on_wd_arm), NULL);
    GtkWidget *ping = gtk_button_new_with_label("Send heartbeat");
    g_signal_connect(ping, "clicked", G_CALLBACK(on_wd_ping), NULL);
    GtkWidget *disarm = gtk_button_new_with_label("Disarm");
    g_signal_connect(disarm, "clicked", G_CALLBACK(on_wd_disarm), NULL);
    gtk_box_pack_start(GTK_BOX(controls), lbl, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(controls), wd_spin, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(controls), arm, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(controls), ping, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(controls), disarm, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), controls, FALSE, FALSE, 0);

    wd_msg = gtk_label_new("Idle.");
    gtk_label_set_xalign(GTK_LABEL(wd_msg), 0.0f);
    apencore_ui_class(wd_msg, "dim");
    gtk_box_pack_start(GTK_BOX(page), wd_msg, FALSE, FALSE, 0);
    return page;
}

static GtkWidget *build_hardware_tab(void)
{
    GtkWidget *page = tab_page();
    GtkWidget *title = gtk_label_new("ABOUT THIS SYSTEM");
    apencore_ui_class(title, "section-title");
    gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
    gtk_box_pack_start(GTK_BOX(page), title, FALSE, FALSE, 0);

    hw_label = gtk_label_new("Reading hardware inventory…");
    gtk_label_set_xalign(GTK_LABEL(hw_label), 0.0f);
    gtk_label_set_selectable(GTK_LABEL(hw_label), TRUE);
    apencore_ui_class(hw_label, "mono");
    gtk_box_pack_start(GTK_BOX(page), hw_label, FALSE, FALSE, 0);

    GtkWidget *note = gtk_label_new(
        "ApenCoreOS is a prototype: it pairs a Linux 6.8 LTS hardware layer "
        "with ApenCore's own init, control daemon, kernel module, desktop "
        "shell and utilities. The research kernel (ARK) on the same ISO is a "
        "from-scratch x86-64 kernel used to explore ApenCore's own core "
        "mechanisms.");
    gtk_label_set_line_wrap(GTK_LABEL(note), TRUE);
    gtk_label_set_xalign(GTK_LABEL(note), 0.0f);
    gtk_label_set_max_width_chars(GTK_LABEL(note), 78);
    apencore_ui_class(note, "dim");
    gtk_box_pack_start(GTK_BOX(page), note, FALSE, FALSE, 16);
    return page;
}

int main(int argc, char **argv)
{
    gtk_init(&argc, &argv);
    apencore_ui_init();

    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    apencore_ui_window(GTK_WINDOW(win), "ApenCoreOS Settings", 920, 650);
    gtk_window_set_titlebar(GTK_WINDOW(win),
                            apencore_ui_header("Settings", "Control Panel · ApenCoreOS 0.1.0"));
    g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *notebook = gtk_notebook_new();
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), build_system_tab(), gtk_label_new("System"));
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), build_network_tab(), gtk_label_new("Network"));
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), build_watchdog_tab(), gtk_label_new("Watchdog"));
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), build_hardware_tab(), gtk_label_new("About"));
    gtk_container_add(GTK_CONTAINER(win), notebook);

    gtk_widget_show_all(win);

    refresh_interfaces();
    fill_system_info();
    fill_watchdog();
    /* prefill the clock editor once; the user may overwrite it */
    time_t now = time(NULL);
    struct tm tm;
    char buf[32];
    localtime_r(&now, &tm);
    strftime(buf, sizeof(buf), "%Y-%m-%d", &tm);
    gtk_entry_set_text(GTK_ENTRY(date_entry), buf);
    strftime(buf, sizeof(buf), "%H:%M:%S", &tm);
    gtk_entry_set_text(GTK_ENTRY(time_entry), buf);

    /* select the active timezone */
    char *info = apencore_ctl_rpc("INFO");
    if (info) {
        char tz[128];
        if (apencore_kv(info, "timezone", tz, sizeof(tz)) &&
            gtk_combo_box_set_active_id(GTK_COMBO_BOX(timezone_combo), tz) == FALSE) {
            /* fall through; selection is best-effort */
        }
        free(info);
    }

    g_timeout_add_seconds(2, tick, NULL);
    gtk_main();
    return 0;
}
