// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * apencored - ApenCoreOS system configuration and telemetry daemon.
 *
 * Runs as root (started by apencore-init).  It owns the policy decisions
 * that GUI utilities and apencore-ctl are not allowed to make directly:
 * hostname, timezone, wall clock, network addressing and the kernel
 * heartbeat watchdog.  The control interface is a line protocol on
 * /run/apencore/ctl.sock (root only, prototype trust model).
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <signal.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "apencore_ipc.h"
#include "apencore_ioctl.h"

#define APENCORE_VERSION "0.1.0"
#define APENCORE_RUN_DIR "/run/apencore"
#define APENCORE_LOG "/run/apencore/apencored.log"

static int ctl_sock = -1;

static void daemon_log(const char *fmt, ...)
{
    char msg[1024];
    va_list ap;
    time_t now = time(NULL);
    struct tm tm;
    char stamp[32];

    localtime_r(&now, &tm);
    strftime(stamp, sizeof(stamp), "%H:%M:%S", &tm);
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    int fd = open(APENCORE_LOG, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd >= 0) {
        dprintf(fd, "[%s] %s\n", stamp, msg);
        close(fd);
    }
    dprintf(STDERR_FILENO, "[apencored %s] %s\n", stamp, msg);
}

static void trim(char *s)
{
    char *p = s;
    while (*p && isspace((unsigned char)*p))
        p++;
    if (p != s)
        memmove(s, p, strlen(p) + 1);
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1]))
        s[--n] = '\0';
}

static int read_file_trim(const char *path, char *out, size_t outsz)
{
    FILE *fp = fopen(path, "r");
    if (!fp)
        return -1;
    if (!fgets(out, (int)outsz, fp)) {
        fclose(fp);
        return -1;
    }
    fclose(fp);
    trim(out);
    return 0;
}

static long long meminfo_kb(const char *key)
{
    FILE *fp = fopen("/proc/meminfo", "r");
    if (!fp)
        return -1;
    char line[256];
    long long val = -1;
    while (fgets(line, sizeof(line), fp)) {
        if (strncmp(line, key, strlen(key)) == 0) {
            sscanf(line + strlen(key), ": %lld", &val);
            break;
        }
    }
    fclose(fp);
    return val;
}

static int module_info(struct apencore_info *info)
{
    int fd = open("/dev/apencore", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    int ret = ioctl(fd, APENCORE_IOC_GET_INFO, info);
    close(fd);
    return ret;
}

static const char *current_timezone(char *buf, size_t bufsz)
{
    char link[512];
    ssize_t n = readlink("/etc/localtime", link, sizeof(link) - 1);
    if (n > 0) {
        link[n] = '\0';
        const char *prefix = "/usr/share/zoneinfo/";
        const char *p = strstr(link, prefix);
        if (p) {
            snprintf(buf, bufsz, "%s", p + strlen(prefix));
            return buf;
        }
    }
    if (read_file_trim("/etc/timezone", buf, bufsz) == 0)
        return buf;
    snprintf(buf, bufsz, "UTC");
    return buf;
}

static void append(char **buf, size_t *len, size_t *cap, const char *fmt, ...)
{
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int need = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (need < 0) {
        va_end(ap2);
        return;
    }
    if (*len + (size_t)need + 1 > *cap) {
        size_t ncap = *cap ? *cap * 2 : 4096;
        while (ncap < *len + (size_t)need + 1)
            ncap *= 2;
        char *nbuf = realloc(*buf, ncap);
        if (!nbuf) {
            va_end(ap2);
            return;
        }
        *buf = nbuf;
        *cap = ncap;
    }
    vsnprintf(*buf + *len, *cap - *len, fmt, ap2);
    va_end(ap2);
    *len += (size_t)need;
}

static int send_all(int fd, const char *data, size_t len)
{
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, data + off, len - off, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (n == 0)
            return -1;
        off += (size_t)n;
    }
    return 0;
}

/* ---- individual operations -------------------------------------------- */

static void cmd_info(char **out, size_t *len, size_t *cap)
{
    char hostname[128] = "unknown";
    char kernel[256] = "unknown";
    char tz[128];
    char datetime[64];
    char loadavg[128] = "";
    struct utsname u;
    struct sysinfo si;
    time_t now = time(NULL);
    struct tm tm;
    long long mem_total = meminfo_kb("MemTotal");
    long long mem_avail = meminfo_kb("MemAvailable");
    struct apencore_info mi;

    gethostname(hostname, sizeof(hostname));
    hostname[sizeof(hostname) - 1] = '\0';
    if (uname(&u) == 0) {
        snprintf(kernel, sizeof(kernel), "%s %s", u.release, u.machine);
        snprintf(kernel, sizeof(kernel), "%s", u.release);
    }
    sysinfo(&si);
    localtime_r(&now, &tm);
    strftime(datetime, sizeof(datetime), "%Y-%m-%d %H:%M:%S", &tm);
    read_file_trim("/proc/loadavg", loadavg, sizeof(loadavg));

    append(out, len, cap, "OK\n");
    append(out, len, cap, "version=%s\n", APENCORE_VERSION);
    append(out, len, cap, "edition=Prototype\n");
    append(out, len, cap, "hostname=%s\n", hostname);
    append(out, len, cap, "kernel=%s\n", kernel);
    append(out, len, cap, "uptime=%ld\n", si.uptime);
    append(out, len, cap, "mem_total_kb=%lld\n", mem_total);
    append(out, len, cap, "mem_available_kb=%lld\n", mem_avail);
    append(out, len, cap, "cpus=%ld\n", sysconf(_SC_NPROCESSORS_ONLN));
    append(out, len, cap, "timezone=%s\n", current_timezone(tz, sizeof(tz)));
    append(out, len, cap, "datetime=%s\n", datetime);
    append(out, len, cap, "loadavg=%s\n", loadavg);
    if (module_info(&mi) == 0) {
        append(out, len, cap, "module=loaded\n");
        append(out, len, cap, "module_abi=%u\n", mi.version);
        append(out, len, cap, "watchdog_armed=%d\n", (mi.state & 1) ? 1 : 0);
        append(out, len, cap, "watchdog_timeout_ms=%u\n", mi.timeout_ms);
        append(out, len, cap, "heartbeat_count=%llu\n",
               (unsigned long long)mi.heartbeat_count);
        append(out, len, cap, "procs=%u\n", mi.procs);
        append(out, len, cap, "kernel_uptime_ms=%llu\n",
               (unsigned long long)mi.uptime_ms);
    } else {
        append(out, len, cap, "module=absent\n");
        append(out, len, cap, "watchdog_armed=0\n");
        append(out, len, cap, "watchdog_timeout_ms=0\n");
        append(out, len, cap, "heartbeat_count=0\n");
        append(out, len, cap, "procs=0\n");
    }
}

static bool valid_hostname(const char *name)
{
    size_t n = strlen(name);
    if (n == 0 || n > 63)
        return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)name[i];
        if (!(isalnum(c) || c == '-' || c == '.'))
            return false;
    }
    if (name[0] == '-' || name[n - 1] == '-')
        return false;
    return true;
}

static void cmd_set_hostname(char **out, size_t *len, size_t *cap,
                             const char *name)
{
    if (!name || !valid_hostname(name)) {
        append(out, len, cap,
               "ERR hostname must be 1-63 chars of letters, digits, '-' or '.'\n");
        return;
    }
    FILE *fp = fopen("/etc/hostname", "w");
    if (!fp) {
        append(out, len, cap, "ERR cannot write /etc/hostname: %s\n",
               strerror(errno));
        return;
    }
    fprintf(fp, "%s\n", name);
    fclose(fp);
    if (sethostname(name, strlen(name)) != 0) {
        append(out, len, cap, "ERR sethostname: %s\n", strerror(errno));
        return;
    }
    daemon_log("hostname changed to %s", name);
    append(out, len, cap, "OK\nhostname=%s\n", name);
}

static bool valid_timezone(const char *zone)
{
    if (!zone || !zone[0] || zone[0] == '/' || strstr(zone, ".."))
        return false;
    if (strchr(zone, '\\'))
        return false;
    char path[512];
    snprintf(path, sizeof(path), "/usr/share/zoneinfo/%s", zone);
    struct stat st;
    return stat(path, &st) == 0;
}

static void cmd_set_timezone(char **out, size_t *len, size_t *cap,
                             const char *zone)
{
    if (!valid_timezone(zone)) {
        append(out, len, cap, "ERR unknown timezone: %s\n",
               zone ? zone : "(empty)");
        return;
    }
    char target[512];
    snprintf(target, sizeof(target), "/usr/share/zoneinfo/%s", zone);
    unlink("/etc/localtime");
    if (symlink(target, "/etc/localtime") != 0) {
        append(out, len, cap, "ERR cannot set /etc/localtime: %s\n",
               strerror(errno));
        return;
    }
    FILE *fp = fopen("/etc/timezone", "w");
    if (fp) {
        fprintf(fp, "%s\n", zone);
        fclose(fp);
    }
    setenv("TZ", zone, 1);
    tzset();
    daemon_log("timezone changed to %s", zone);
    append(out, len, cap, "OK\ntimezone=%s\n", zone);
}

static void cmd_set_time(char **out, size_t *len, size_t *cap, const char *arg)
{
    if (!arg) {
        append(out, len, cap, "ERR usage: SET_TIME <unix-epoch>\n");
        return;
    }
    char *end = NULL;
    errno = 0;
    long long epoch = strtoll(arg, &end, 10);
    if (errno || !end || *end || epoch < 946684800LL || epoch > 4102444800LL) {
        append(out, len, cap, "ERR epoch out of range\n");
        return;
    }
    struct timespec ts = { .tv_sec = (time_t)epoch, .tv_nsec = 0 };
    if (clock_settime(CLOCK_REALTIME, &ts) != 0) {
        append(out, len, cap, "ERR clock_settime: %s\n", strerror(errno));
        return;
    }
    daemon_log("system clock set to %lld", epoch);
    append(out, len, cap, "OK\nepoch=%lld\n", epoch);
}

static void cmd_watchdog(char **out, size_t *len, size_t *cap,
                         const char *action, const char *arg)
{
    if (!action) {
        append(out, len, cap, "ERR usage: WATCHDOG ARM|PING|DISARM|STATUS\n");
        return;
    }
    int fd = open("/dev/apencore", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        append(out, len, cap, "ERR /dev/apencore unavailable: %s\n",
               strerror(errno));
        return;
    }
    int ret = -1;
    if (strcasecmp(action, "ARM") == 0) {
        unsigned int sec = arg ? (unsigned int)atoi(arg) : 30;
        if (sec < 2 || sec > 86400) {
            append(out, len, cap, "ERR timeout must be 2..86400 seconds\n");
            close(fd);
            return;
        }
        struct apencore_timeout t = { .timeout_sec = sec, .reserved = 0 };
        ret = ioctl(fd, APENCORE_IOC_ARM, &t);
    } else if (strcasecmp(action, "PING") == 0) {
        ret = ioctl(fd, APENCORE_IOC_PING, 0);
    } else if (strcasecmp(action, "DISARM") == 0) {
        ret = ioctl(fd, APENCORE_IOC_DISARM, 0);
    } else if (strcasecmp(action, "STATUS") == 0) {
        struct apencore_info mi;
        if (ioctl(fd, APENCORE_IOC_GET_INFO, &mi) == 0) {
            append(out, len, cap, "OK\narmed=%d\n", (mi.state & 1) ? 1 : 0);
            append(out, len, cap, "timeout_ms=%u\n", mi.timeout_ms);
            append(out, len, cap, "reboot_on_timeout=%d\n", (mi.state & 2) ? 1 : 0);
            append(out, len, cap, "heartbeat_count=%llu\n",
                   (unsigned long long)mi.heartbeat_count);
            append(out, len, cap, "state=%d\n", mi.state);
            close(fd);
            return;
        }
        ret = -1;
    } else {
        append(out, len, cap, "ERR unknown watchdog action\n");
        close(fd);
        return;
    }
    int saved = errno;
    close(fd);
    if (ret != 0) {
        append(out, len, cap, "ERR ioctl: %s\n", strerror(saved));
        return;
    }
    if (strcasecmp(action, "ARM") == 0)
        daemon_log("watchdog armed for %s seconds", arg ? arg : "30");
    append(out, len, cap, "OK\n");
    if (strcasecmp(action, "ARM") == 0)
        append(out, len, cap, "armed=1\ntimeout_sec=%s\n", arg ? arg : "30");
    else if (strcasecmp(action, "DISARM") == 0)
        append(out, len, cap, "armed=0\n");
}

static bool valid_iface(const char *name)
{
    if (!name || !name[0] || strlen(name) >= IFNAMSIZ)
        return false;
    for (size_t i = 0; name[i]; i++)
        if (!(isalnum((unsigned char)name[i]) || name[i] == '.' ||
              name[i] == '_' || name[i] == '-' || name[i] == ':'))
            return false;
    char path[256];
    snprintf(path, sizeof(path), "/sys/class/net/%s", name);
    struct stat st;
    return stat(path, &st) == 0;
}

static void cmd_net_list(char **out, size_t *len, size_t *cap)
{
    struct {
        char name[IFNAMSIZ];
        char ip[INET_ADDRSTRLEN];
        int prefix;
        int seen;
    } addrs[32];
    int naddrs = 0;

    struct ifaddrs *ifas = NULL;
    if (getifaddrs(&ifas) != 0) {
        append(out, len, cap, "ERR getifaddrs: %s\n", strerror(errno));
        return;
    }
    for (struct ifaddrs *ifa = ifas; ifa; ifa = ifa->ifa_next) {
        if (!ifa->ifa_name || !ifa->ifa_addr ||
            ifa->ifa_addr->sa_family != AF_INET)
            continue;
        if (naddrs >= (int)(sizeof(addrs) / sizeof(addrs[0])))
            break;
        snprintf(addrs[naddrs].name, sizeof(addrs[naddrs].name), "%s",
                 ifa->ifa_name);
        struct sockaddr_in *sin = (struct sockaddr_in *)ifa->ifa_addr;
        inet_ntop(AF_INET, &sin->sin_addr, addrs[naddrs].ip,
                  sizeof(addrs[naddrs].ip));
        int prefix = 0;
        if (ifa->ifa_netmask) {
            struct sockaddr_in *nm = (struct sockaddr_in *)ifa->ifa_netmask;
            unsigned int m = ntohl(nm->sin_addr.s_addr);
            while (m & 0x80000000U) {
                prefix++;
                m <<= 1;
            }
        }
        addrs[naddrs].prefix = prefix;
        addrs[naddrs].seen = 0;
        naddrs++;
    }
    freeifaddrs(ifas);

    append(out, len, cap, "OK\n");
    struct if_nameindex *ifs = if_nameindex();
    if (!ifs) {
        append(out, len, cap, "ERR if_nameindex: %s\n", strerror(errno));
        return;
    }
    for (struct if_nameindex *it = ifs; it && it->if_index; it++) {
        char path[256], flags[32] = "", mac[32] = "-", rx[64] = "0", tx[64] = "0";
        snprintf(path, sizeof(path), "/sys/class/net/%s/flags", it->if_name);
        if (read_file_trim(path, flags, sizeof(flags)) != 0)
            continue;
        unsigned long f = strtoul(flags, NULL, 0);
        snprintf(path, sizeof(path), "/sys/class/net/%s/address", it->if_name);
        read_file_trim(path, mac, sizeof(mac));
        snprintf(path, sizeof(path), "/sys/class/net/%s/statistics/rx_bytes",
                 it->if_name);
        read_file_trim(path, rx, sizeof(rx));
        snprintf(path, sizeof(path), "/sys/class/net/%s/statistics/tx_bytes",
                 it->if_name);
        read_file_trim(path, tx, sizeof(tx));

        int found = 0;
        for (int i = 0; i < naddrs; i++) {
            if (strcmp(addrs[i].name, it->if_name) == 0) {
                addrs[i].seen = 1;
                append(out, len, cap, "IF\t%s\t%s\t%s\t%s/%d\t%s\t%s\n",
                       it->if_name, (f & IFF_UP) ? "up" : "down", mac,
                       addrs[i].ip, addrs[i].prefix, rx, tx);
                found = 1;
            }
        }
        if (!found)
            append(out, len, cap, "IF\t%s\t%s\t%s\t-/0\t%s\t%s\n",
                   it->if_name, (f & IFF_UP) ? "up" : "down", mac, rx, tx);
    }
    if_freenameindex(ifs);
}

static int run_argv(char *const argv[])
{
    pid_t pid = fork();
    if (pid < 0)
        return -1;
    if (pid == 0) {
        int logfd = open("/run/apencore/net.log",
                         O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (logfd >= 0) {
            dup2(logfd, STDOUT_FILENO);
            dup2(logfd, STDERR_FILENO);
        }
        setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
        execvp(argv[0], argv);
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
        ;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static bool valid_cidr(const char *cidr)
{
    if (!cidr)
        return false;
    char buf[64];
    snprintf(buf, sizeof(buf), "%s", cidr);
    char *slash = strchr(buf, '/');
    if (!slash)
        return false;
    *slash = '\0';
    struct in_addr a;
    if (inet_pton(AF_INET, buf, &a) != 1)
        return false;
    char *end = NULL;
    long prefix = strtol(slash + 1, &end, 10);
    return end && *end == '\0' && prefix >= 1 && prefix <= 32;
}

static bool valid_ipv4(const char *ip)
{
    struct in_addr a;
    return ip && inet_pton(AF_INET, ip, &a) == 1;
}

static void cmd_net_dhcp(char **out, size_t *len, size_t *cap, const char *iface)
{
    if (!valid_iface(iface)) {
        append(out, len, cap, "ERR unknown interface\n");
        return;
    }
    char *ip_argv[] = { "ip", "link", "set", "dev", (char *)iface, "up", NULL };
    run_argv(ip_argv);
    char *dhcp_argv[] = { "busybox", "udhcpc", "-i", (char *)iface, "-q", "-n",
                          "-t", "5", "-T", "2", "-s",
                          "/usr/lib/apencore/udhcpc.script", NULL };
    int ret = run_argv(dhcp_argv);
    if (ret != 0) {
        append(out, len, cap,
               "ERR udhcpc failed (exit %d); see /run/apencore/net.log\n", ret);
        return;
    }
    daemon_log("DHCP requested on %s", iface);
    append(out, len, cap, "OK\niface=%s\n", iface);
}

static void cmd_net_static(char **out, size_t *len, size_t *cap,
                           const char *iface, const char *cidr,
                           const char *gateway)
{
    if (!valid_iface(iface) || !valid_cidr(cidr) ||
        (gateway && !valid_ipv4(gateway))) {
        append(out, len, cap, "ERR usage: NET_STATIC <iface> <a.b.c.d/prefix> [gateway]\n");
        return;
    }
    char *flush[] = { "ip", "addr", "flush", "dev", (char *)iface, NULL };
    char *up[] = { "ip", "link", "set", "dev", (char *)iface, "up", NULL };
    char *add[] = { "ip", "addr", "add", (char *)cidr, "dev", (char *)iface, NULL };
    run_argv(flush);
    run_argv(up);
    int ret = run_argv(add);
    if (ret != 0) {
        append(out, len, cap, "ERR ip addr add failed (exit %d)\n", ret);
        return;
    }
    if (gateway) {
        char *route[] = { "ip", "route", "replace", "default", "via",
                          (char *)gateway, "dev", (char *)iface, NULL };
        ret = run_argv(route);
        if (ret != 0) {
            append(out, len, cap, "ERR ip route failed (exit %d)\n", ret);
            return;
        }
    }
    daemon_log("static address %s on %s (gateway %s)", cidr, iface,
               gateway ? gateway : "-");
    append(out, len, cap, "OK\niface=%s\naddress=%s\n", iface, cidr);
}

static void cmd_hwinfo(char **out, size_t *len, size_t *cap)
{
    char cpu[256] = "unknown";
    char vendor[128] = "unknown", product[128] = "unknown", bios[128] = "unknown";
    char line[512];
    FILE *fp = fopen("/proc/cpuinfo", "r");
    if (fp) {
        while (fgets(line, sizeof(line), fp)) {
            if (strncmp(line, "model name", 10) == 0) {
                char *colon = strchr(line, ':');
                if (colon) {
                    snprintf(cpu, sizeof(cpu), "%s", colon + 1);
                    trim(cpu);
                }
                break;
            }
        }
        fclose(fp);
    }
    read_file_trim("/sys/class/dmi/id/sys_vendor", vendor, sizeof(vendor));
    read_file_trim("/sys/class/dmi/id/product_name", product, sizeof(product));
    read_file_trim("/sys/class/dmi/id/bios_version", bios, sizeof(bios));
    struct utsname u;
    uname(&u);

    append(out, len, cap, "OK\n");
    append(out, len, cap, "cpu=%s\n", cpu);
    append(out, len, cap, "cpus=%ld\n", sysconf(_SC_NPROCESSORS_ONLN));
    append(out, len, cap, "mem_total_kb=%lld\n", meminfo_kb("MemTotal"));
    append(out, len, cap, "arch=%s\n", u.machine);
    append(out, len, cap, "kernel=%s\n", u.release);
    append(out, len, cap, "vendor=%s\n", vendor);
    append(out, len, cap, "product=%s\n", product);
    append(out, len, cap, "bios=%s\n", bios);
    {
        char hostname[128] = "apencore";
        gethostname(hostname, sizeof(hostname));
        hostname[sizeof(hostname) - 1] = '\0';
        append(out, len, cap, "hostname=%s\n", hostname);
    }
}

static void cmd_module_info(char **out, size_t *len, size_t *cap)
{
    struct apencore_info mi;
    if (module_info(&mi) != 0) {
        append(out, len, cap, "ERR /dev/apencore unavailable: %s\n",
               strerror(errno));
        return;
    }
    append(out, len, cap, "OK\n");
    append(out, len, cap, "abi_version=%u\n", mi.version);
    append(out, len, cap, "module_version=%s\n", APENCORE_VERSION);
    append(out, len, cap, "uptime_ms=%llu\n", (unsigned long long)mi.uptime_ms);
    append(out, len, cap, "mem_total_kb=%llu\n", (unsigned long long)mi.mem_total_kb);
    append(out, len, cap, "mem_free_kb=%llu\n", (unsigned long long)mi.mem_free_kb);
    append(out, len, cap, "procs=%u\n", mi.procs);
    append(out, len, cap, "cpus=%u\n", mi.cpus);
    append(out, len, cap, "watchdog_armed=%d\n", (mi.state & 1) ? 1 : 0);
    append(out, len, cap, "reboot_on_timeout=%d\n", (mi.state & 2) ? 1 : 0);
    append(out, len, cap, "watchdog_timeout_ms=%u\n", mi.timeout_ms);
    append(out, len, cap, "heartbeat_count=%llu\n",
           (unsigned long long)mi.heartbeat_count);
}

static void process_request(char *req, char **out, size_t *len, size_t *cap)
{
    char *nl = strpbrk(req, "\r\n");
    if (nl)
        *nl = '\0';
    char *save = NULL;
    char *cmd = strtok_r(req, " \t", &save);
    char *a1 = strtok_r(NULL, " \t", &save);
    char *a2 = strtok_r(NULL, " \t", &save);
    char *a3 = strtok_r(NULL, " \t", &save);

    if (!cmd) {
        append(out, len, cap, "ERR empty request\n");
    } else if (strcmp(cmd, "INFO") == 0) {
        cmd_info(out, len, cap);
    } else if (strcmp(cmd, "HWINFO") == 0) {
        cmd_hwinfo(out, len, cap);
    } else if (strcmp(cmd, "VERSION") == 0) {
        append(out, len, cap, "OK\nversion=%s\nedition=Prototype\n", APENCORE_VERSION);
    } else if (strcmp(cmd, "SET_HOSTNAME") == 0) {
        cmd_set_hostname(out, len, cap, a1);
    } else if (strcmp(cmd, "SET_TIMEZONE") == 0) {
        cmd_set_timezone(out, len, cap, a1);
    } else if (strcmp(cmd, "SET_TIME") == 0) {
        cmd_set_time(out, len, cap, a1);
    } else if (strcmp(cmd, "NET_LIST") == 0) {
        cmd_net_list(out, len, cap);
    } else if (strcmp(cmd, "NET_DHCP") == 0) {
        cmd_net_dhcp(out, len, cap, a1);
    } else if (strcmp(cmd, "NET_STATIC") == 0) {
        cmd_net_static(out, len, cap, a1, a2, a3);
    } else if (strcmp(cmd, "WATCHDOG") == 0) {
        cmd_watchdog(out, len, cap, a1, a2);
    } else if (strcmp(cmd, "MODULE_INFO") == 0) {
        cmd_module_info(out, len, cap);
    } else {
        append(out, len, cap, "ERR unknown command\n");
        append(out, len, cap,
               "hint=INFO|HWINFO|SET_HOSTNAME|SET_TIMEZONE|SET_TIME|NET_LIST|"
               "NET_DHCP|NET_STATIC|WATCHDOG|MODULE_INFO|VERSION\n");
    }
}

static int handle_client(int fd)
{
    char req[2048];
    ssize_t n = recv(fd, req, sizeof(req) - 1, 0);
    if (n <= 0)
        return -1;
    req[n] = '\0';
    char *out = NULL;
    size_t len = 0, cap = 0;
    process_request(req, &out, &len, &cap);
    if (out)
        send_all(fd, out, len);
    free(out);
    return 0;
}

int main(void)
{
    mkdir("/run/apencore", 0755);
    setvbuf(stderr, NULL, _IONBF, 0);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);
    daemon_log("ApenCoreOS configuration daemon %s starting", APENCORE_VERSION);

    ctl_sock = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (ctl_sock < 0) {
        daemon_log("socket: %s", strerror(errno));
        return 1;
    }
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", APENCORE_CTL_SOCK);
    unlink(APENCORE_CTL_SOCK);
    if (bind(ctl_sock, (struct sockaddr *)&sun, sizeof(sun)) != 0) {
        daemon_log("bind %s: %s", APENCORE_CTL_SOCK, strerror(errno));
        return 1;
    }
    chmod(APENCORE_CTL_SOCK, 0600);
    if (listen(ctl_sock, 16) != 0) {
        daemon_log("listen: %s", strerror(errno));
        return 1;
    }
    daemon_log("listening on %s", APENCORE_CTL_SOCK);

    for (;;) {
        int cfd = accept4(ctl_sock, NULL, NULL, SOCK_CLOEXEC);
        if (cfd < 0) {
            if (errno == EINTR)
                continue;
            daemon_log("accept: %s", strerror(errno));
            continue;
        }
        handle_client(cfd);
        close(cfd);
    }
    return 0;
}
