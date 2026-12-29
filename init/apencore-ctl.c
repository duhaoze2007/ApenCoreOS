// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * apencore-ctl - command line control panel for ApenCoreOS.
 *
 * Talks to apencore-init (services / power) and apencored (system
 * configuration / telemetry / watchdog).  This is the text mode twin of
 * the GTK3 Settings and Services applications.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "apencore_ipc.h"

#define APENCORE_VERSION "0.1.0"

static const char *ansi(const char *code)
{
    static int color = -1;
    if (color < 0)
        color = isatty(1) ? 1 : 0;
    return color ? code : "";
}

static void kv_line(const char *key, const char *value, int width)
{
    printf("  %s%-*s%s %s%s%s\n", ansi("\033[36m"), width, key, ansi("\033[0m"),
           ansi("\033[1m"), value && *value ? value : "-", ansi("\033[0m"));
}

static const char *kv(const char *resp, const char *key, const char *fallback)
{
    /* Ring of buffers so that several kv() calls can appear in one
     * printf()/snprintf() without aliasing each other. */
    static char bufs[8][1024];
    static unsigned int next;
    char *buf = bufs[next++ % 8];
    if (apencore_kv(resp, key, buf, sizeof(bufs[0])))
        return buf;
    return fallback;
}

static int fail(const char *msg)
{
    fprintf(stderr, "apencore-ctl: %s\n", msg);
    return 1;
}

static int print_response(char *resp, int print_ok)
{
    char err[512];
    if (!resp)
        return fail("control service is not reachable (is apencore-init/apencored running?)");
    if (!apencore_rpc_ok(resp, err, sizeof(err))) {
        fprintf(stderr, "apencore-ctl: %s\n", err[0] ? err : "request failed");
        free(resp);
        return 1;
    }
    const char *body = strchr(resp, '\n');
    if (print_ok)
        printf("%sOK%s\n", ansi("\033[32m"), ansi("\033[0m"));
    if (body && body[1])
        fputs(body + 1, stdout);
    free(resp);
    return 0;
}

static int cmd_info(void)
{
    char *resp = apencore_ctl_rpc("INFO");
    char err[512];
    if (!resp)
        return fail("apencored is not reachable (system daemon not running?)");
    if (!apencore_rpc_ok(resp, err, sizeof(err))) {
        fprintf(stderr, "apencore-ctl: %s\n", err);
        free(resp);
        return 1;
    }

    long uptime = atol(kv(resp, "uptime", "0"));
    long long mem_total = atoll(kv(resp, "mem_total_kb", "0"));
    long long mem_avail = atoll(kv(resp, "mem_available_kb", "0"));
    char line[256];

    printf("%sApenCoreOS %s%s  %s\n", ansi("\033[1;36m"), APENCORE_VERSION,
           ansi("\033[0m"), "Industrial Micro-OS (Prototype)");
    printf("%s------------------------------------------------------------------------%s\n",
           ansi("\033[2m"), ansi("\033[0m"));
    kv_line("Hostname", kv(resp, "hostname", "-"), 12);
    kv_line("Kernel", kv(resp, "kernel", "-"), 12);
    snprintf(line, sizeof(line), "%ldh %02ldm %02lds", uptime / 3600,
             (uptime % 3600) / 60, uptime % 60);
    kv_line("Uptime", line, 12);
    snprintf(line, sizeof(line), "%.1f GiB total, %.1f GiB available",
             mem_total / 1048576.0, mem_avail / 1048576.0);
    kv_line("Memory", line, 12);
    kv_line("CPUs", kv(resp, "cpus", "-"), 12);
    kv_line("Timezone", kv(resp, "timezone", "-"), 12);
    kv_line("Date/time", kv(resp, "datetime", "-"), 12);
    kv_line("Load avg", kv(resp, "loadavg", "-"), 12);
    if (strcmp(kv(resp, "module", "absent"), "loaded") == 0) {
        snprintf(line, sizeof(line), "loaded (ABI %s, %s procs, %s heartbeats)",
                 kv(resp, "module_abi", "?"), kv(resp, "procs", "?"),
                 kv(resp, "heartbeat_count", "0"));
        kv_line("Core module", line, 12);
        if (strcmp(kv(resp, "watchdog_armed", "0"), "1") == 0)
            snprintf(line, sizeof(line), "ARMED, timeout %s ms",
                     kv(resp, "watchdog_timeout_ms", "?"));
        else
            snprintf(line, sizeof(line), "disarmed (timeout %s ms)",
                     kv(resp, "watchdog_timeout_ms", "?"));
        kv_line("Heartbeat", line, 12);
    } else {
        kv_line("Core module", "not loaded", 12);
    }
    free(resp);
    return 0;
}

static int cmd_hwinfo(void)
{
    char *resp = apencore_ctl_rpc("HWINFO");
    char err[512];
    if (!resp)
        return fail("apencored is not reachable");
    if (!apencore_rpc_ok(resp, err, sizeof(err))) {
        fprintf(stderr, "apencore-ctl: %s\n", err);
        free(resp);
        return 1;
    }
    kv_line("CPU", kv(resp, "cpu", "-"), 12);
    kv_line("CPU count", kv(resp, "cpus", "-"), 12);
    kv_line("Architecture", kv(resp, "arch", "-"), 12);
    kv_line("Kernel", kv(resp, "kernel", "-"), 12);
    long long mt = atoll(kv(resp, "mem_total_kb", "0"));
    char line[128];
    snprintf(line, sizeof(line), "%.2f GiB", mt / 1048576.0);
    kv_line("Memory", line, 12);
    kv_line("Vendor", kv(resp, "vendor", "-"), 12);
    kv_line("Product", kv(resp, "product", "-"), 12);
    kv_line("BIOS", kv(resp, "bios", "-"), 12);
    kv_line("Hostname", kv(resp, "hostname", "-"), 12);
    free(resp);
    return 0;
}

static int cmd_module_info(void)
{
    char *resp = apencore_ctl_rpc("MODULE_INFO");
    return print_response(resp, 1);
}

static int cmd_service(int argc, char **argv)
{
    char req[512];
    if (argc < 1) {
        fprintf(stderr, "usage: apencore-ctl service list|status NAME|start NAME|stop NAME|restart NAME|logs NAME [N]\n");
        return 2;
    }
    if (strcmp(argv[0], "list") == 0) {
        char *resp = apencore_init_rpc("LIST");
        char err[512];
        if (!resp)
            return fail("apencore-init is not reachable");
        if (!apencore_rpc_ok(resp, err, sizeof(err))) {
            fprintf(stderr, "apencore-ctl: %s\n", err);
            free(resp);
            return 1;
        }
        printf("%s%-22s %-9s %-7s %-9s %s%s\n", ansi("\033[1;36m"),
               "SERVICE", "STATE", "PID", "RESTARTS", "DESCRIPTION", ansi("\033[0m"));
        char *line = strchr(resp, '\n');
        if (line)
            line++;
        while (line && *line) {
            char *nl = strchr(line, '\n');
            if (nl)
                *nl = '\0';
            if (strncmp(line, "SERVICE\t", 8) == 0) {
                char *fields[6] = { NULL };
                int nf = 0;
                char *p = line;
                while (nf < 6) {
                    fields[nf++] = p;
                    char *tab = strchr(p, '\t');
                    if (!tab)
                        break;
                    *tab = '\0';
                    p = tab + 1;
                }
                if (nf >= 6) {
                    const char *st = fields[2];
                    const char *col = strcmp(st, "running") == 0 ? "\033[32m"
                                    : strcmp(st, "failed") == 0 ? "\033[31m" : "\033[2m";
                    printf("%-22s %s%-9s%s %-7s %-9s %s\n", fields[1], ansi(col),
                           st, ansi("\033[0m"), fields[3], fields[4], fields[5]);
                }
            }
            if (!nl)
                break;
            line = nl + 1;
        }
        free(resp);
        return 0;
    }
    if (strcmp(argv[0], "logs") == 0) {
        if (argc < 2) {
            fprintf(stderr, "usage: apencore-ctl service logs NAME [N]\n");
            return 2;
        }
        snprintf(req, sizeof(req), "LOGS %s %s", argv[1],
                 argc >= 3 ? argv[2] : "80");
        char *resp = apencore_init_rpc(req);
        return print_response(resp, 0);
    }
    if (strcmp(argv[0], "status") == 0) {
        if (argc < 2)
            return fail("usage: apencore-ctl service status NAME");
        snprintf(req, sizeof(req), "STATUS %s", argv[1]);
        return print_response(apencore_init_rpc(req), 0);
    }
    if (strcmp(argv[0], "start") == 0 || strcmp(argv[0], "stop") == 0 ||
        strcmp(argv[0], "restart") == 0) {
        if (argc < 2)
            return fail("service name required");
        snprintf(req, sizeof(req), "%s %s",
                 strcmp(argv[0], "start") == 0 ? "START" :
                 strcmp(argv[0], "stop") == 0 ? "STOP" : "RESTART", argv[1]);
        return print_response(apencore_init_rpc(req), 1);
    }
    fprintf(stderr, "unknown service subcommand: %s\n", argv[0]);
    return 2;
}

static int cmd_net(int argc, char **argv)
{
    char req[512];
    if (argc < 1) {
        fprintf(stderr, "usage: apencore-ctl net list|dhcp IFACE|static IFACE CIDR [GW]\n");
        return 2;
    }
    if (strcmp(argv[0], "list") == 0) {
        char *resp = apencore_ctl_rpc("NET_LIST");
        char err[512];
        if (!resp)
            return fail("apencored is not reachable");
        if (!apencore_rpc_ok(resp, err, sizeof(err))) {
            fprintf(stderr, "apencore-ctl: %s\n", err);
            free(resp);
            return 1;
        }
        printf("%s%-10s %-5s %-19s %-18s %-12s %s%s\n", ansi("\033[1;36m"),
               "IFACE", "STATE", "MAC", "IP/PREFIX", "RX", "TX", ansi("\033[0m"));
        char *line = strchr(resp, '\n');
        if (line)
            line++;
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
                if (nf >= 7)
                    printf("%-10s %-5s %-19s %-18s %-12s %s\n", fields[1],
                           fields[2], fields[3], fields[4], fields[5], fields[6]);
            }
            if (!nl)
                break;
            line = nl + 1;
        }
        free(resp);
        return 0;
    }
    if (strcmp(argv[0], "dhcp") == 0) {
        if (argc < 2)
            return fail("interface required");
        snprintf(req, sizeof(req), "NET_DHCP %s", argv[1]);
        return print_response(apencore_ctl_rpc(req), 1);
    }
    if (strcmp(argv[0], "static") == 0) {
        if (argc < 3)
            return fail("usage: apencore-ctl net static IFACE CIDR [GATEWAY]");
        snprintf(req, sizeof(req), "NET_STATIC %s %s %s", argv[1], argv[2],
                 argc >= 4 ? argv[3] : "");
        return print_response(apencore_ctl_rpc(req), 1);
    }
    fprintf(stderr, "unknown net subcommand: %s\n", argv[0]);
    return 2;
}

static int cmd_watchdog(int argc, char **argv)
{
    char req[256];
    if (argc < 1) {
        fprintf(stderr, "usage: apencore-ctl watchdog status|arm SECONDS|ping|disarm\n");
        return 2;
    }
    if (strcmp(argv[0], "arm") == 0) {
        if (argc < 2)
            return fail("timeout in seconds required");
        snprintf(req, sizeof(req), "WATCHDOG ARM %s", argv[1]);
    } else if (strcmp(argv[0], "ping") == 0) {
        snprintf(req, sizeof(req), "WATCHDOG PING");
    } else if (strcmp(argv[0], "disarm") == 0) {
        snprintf(req, sizeof(req), "WATCHDOG DISARM");
    } else if (strcmp(argv[0], "status") == 0) {
        snprintf(req, sizeof(req), "WATCHDOG STATUS");
    } else {
        fprintf(stderr, "unknown watchdog action: %s\n", argv[0]);
        return 2;
    }
    return print_response(apencore_ctl_rpc(req), 1);
}

static int cmd_health(void)
{
    char *info = apencore_ctl_rpc("INFO");
    char *init = apencore_init_rpc("LIST");
    char *mod = apencore_ctl_rpc("MODULE_INFO");
    char err[256];
    int bad = 0;

    printf("%sApenCoreOS health check%s\n", ansi("\033[1;36m"), ansi("\033[0m"));
    if (info && apencore_rpc_ok(info, err, sizeof(err))) {
        printf("  [%s OK %s] apencored  reachable, host %s, uptime %ss\n",
               ansi("\033[32m"), ansi("\033[0m"), kv(info, "hostname", "?"),
               kv(info, "uptime", "?"));
    } else {
        printf("  [%sFAIL%s] apencored not reachable\n", ansi("\033[31m"), ansi("\033[0m"));
        bad = 1;
    }
    if (init && apencore_rpc_ok(init, err, sizeof(err))) {
        int total = 0, running = 0;
        char *line = strchr(init, '\n');
        if (line)
            line++;
        while (line && *line) {
            if (strncmp(line, "SERVICE\t", 8) == 0) {
                total++;
                char *p = line + 8;
                char *tab1 = strchr(p, '\t');
                if (tab1) {
                    char *state = tab1 + 1;
                    if (strncmp(state, "running", 7) == 0)
                        running++;
                }
            }
            line = strchr(line, '\n');
            if (line)
                line++;
        }
        printf("  [%s OK %s] apencore-init reachable, %d/%d services running\n",
               ansi("\033[32m"), ansi("\033[0m"), running, total);
    } else {
        printf("  [%sFAIL%s] apencore-init not reachable\n", ansi("\033[31m"), ansi("\033[0m"));
        bad = 1;
    }
    if (mod && apencore_rpc_ok(mod, err, sizeof(err))) {
        printf("  [%s OK %s] apencore_core module ABI %s, watchdog %s, %s heartbeats\n",
               ansi("\033[32m"), ansi("\033[0m"), kv(mod, "abi_version", "?"),
               strcmp(kv(mod, "watchdog_armed", "0"), "1") == 0 ? "ARMED" : "disarmed",
               kv(mod, "heartbeat_count", "0"));
    } else {
        printf("  [%sWARN%s] apencore_core module not available\n",
               ansi("\033[33m"), ansi("\033[0m"));
        bad = 1;
    }
    free(info);
    free(init);
    free(mod);
    return bad ? 1 : 0;
}

static void usage(void)
{
    printf("ApenCoreOS control utility %s\n\n", APENCORE_VERSION);
    printf("Usage: apencore-ctl <command> [arguments]\n\n");
    printf("  info                         system overview\n");
    printf("  health                       check init, daemon and core module\n");
    printf("  hw                           hardware inventory\n");
    printf("  module                       core kernel module telemetry\n");
    printf("  service list                 list supervised services\n");
    printf("  service start|stop|restart NAME\n");
    printf("  service status NAME          detailed service state\n");
    printf("  service logs NAME [N]        last N log lines (default 80)\n");
    printf("  hostname [NAME]              show or set the hostname\n");
    printf("  timezone [ZONE]              show or set the timezone (e.g. Asia/Shanghai)\n");
    printf("  time [UNIX_EPOCH]            show or set the wall clock\n");
    printf("  net list                     network interfaces\n");
    printf("  net dhcp IFACE               run DHCP on an interface\n");
    printf("  net static IFACE CIDR [GW]   configure a static IPv4 address\n");
    printf("  watchdog status|arm SECONDS|ping|disarm\n");
    printf("  poweroff | reboot            shutdown or reboot the machine\n");
    printf("  version\n");
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        usage();
        return 0;
    }
    const char *cmd = argv[1];
    char req[512];

    if (strcmp(cmd, "info") == 0)
        return cmd_info();
    if (strcmp(cmd, "health") == 0)
        return cmd_health();
    if (strcmp(cmd, "hw") == 0)
        return cmd_hwinfo();
    if (strcmp(cmd, "module") == 0)
        return cmd_module_info();
    if (strcmp(cmd, "service") == 0)
        return cmd_service(argc - 2, argv + 2);
    if (strcmp(cmd, "net") == 0)
        return cmd_net(argc - 2, argv + 2);
    if (strcmp(cmd, "watchdog") == 0)
        return cmd_watchdog(argc - 2, argv + 2);
    if (strcmp(cmd, "hostname") == 0) {
        if (argc >= 3) {
            snprintf(req, sizeof(req), "SET_HOSTNAME %s", argv[2]);
            return print_response(apencore_ctl_rpc(req), 1);
        }
        char *resp = apencore_ctl_rpc("INFO");
        if (!resp)
            return fail("apencored is not reachable");
        printf("%s\n", kv(resp, "hostname", "unknown"));
        free(resp);
        return 0;
    }
    if (strcmp(cmd, "timezone") == 0) {
        if (argc >= 3) {
            snprintf(req, sizeof(req), "SET_TIMEZONE %s", argv[2]);
            return print_response(apencore_ctl_rpc(req), 1);
        }
        char *resp = apencore_ctl_rpc("INFO");
        if (!resp)
            return fail("apencored is not reachable");
        printf("%s\n", kv(resp, "timezone", "unknown"));
        free(resp);
        return 0;
    }
    if (strcmp(cmd, "time") == 0) {
        if (argc >= 3) {
            snprintf(req, sizeof(req), "SET_TIME %s", argv[2]);
            return print_response(apencore_ctl_rpc(req), 1);
        }
        char *resp = apencore_ctl_rpc("INFO");
        if (!resp)
            return fail("apencored is not reachable");
        printf("%s\n", kv(resp, "datetime", "unknown"));
        free(resp);
        return 0;
    }
    if (strcmp(cmd, "poweroff") == 0 || strcmp(cmd, "reboot") == 0) {
        snprintf(req, sizeof(req), "SHUTDOWN %s", cmd);
        char *resp = apencore_init_rpc(req);
        if (!resp)
            return fail("apencore-init is not reachable");
        char err[256];
        int ok = apencore_rpc_ok(resp, err, sizeof(err));
        free(resp);
        if (!ok) {
            fprintf(stderr, "apencore-ctl: %s\n", err);
            return 1;
        }
        printf("OK\n");
        return 0;
    }
    if (strcmp(cmd, "version") == 0) {
        printf("ApenCoreOS %s (Prototype)\n", APENCORE_VERSION);
        return 0;
    }
    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0 ||
        strcmp(cmd, "-h") == 0) {
        usage();
        return 0;
    }

    fprintf(stderr, "apencore-ctl: unknown command '%s'\n\n", cmd);
    usage();
    return 2;
}
