// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * apencore-init - ApenCoreOS PID 1 service supervisor.
 *
 * Responsibilities:
 *   - bring up the API filesystems after the initramfs hands over
 *   - load the ApenCore core kernel module
 *   - start and supervise the services described in /etc/apencore/services
 *   - expose a line protocol on /run/apencore/init.sock for apencore-ctl
 *   - reap children, restart failed services and perform poweroff/reboot
 *
 * Service files are simple INI-like files:
 *     [Service]
 *     Name=System Monitor
 *     Description=...
 *     Exec=exec /usr/lib/apencore/apencored
 *     Type=simple            # simple | oneshot
 *     Restart=always         # always | no
 *
 * Services are started in lexical filename order (00-*, 10-*, ...).
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "apencore_ipc.h"

#define SERVICE_DIR "/etc/apencore/services"
#define RUN_DIR "/run/apencore"
#define LOG_DIR "/run/apencore/log"
#define INIT_LOG "/run/apencore/init.log"

#define MAX_SERVICES 64
#define MAX_CLIENT_BUFSZ 4096

enum service_state {
    ST_STOPPED = 0,
    ST_RUNNING,
    ST_FAILED,
};

struct service {
    char name[64];
    char title[128];
    char description[192];
    char exec[512];
    bool oneshot;
    bool restart_always;

    pid_t pid;
    int state;
    int restarts;
    int last_exit;
    bool intentional_stop;
    bool restart_pending;
    time_t next_restart;
    time_t kill_at;
    time_t last_start;
};

static struct service services[MAX_SERVICES];
static int nservices;
static int init_sock = -1;
static volatile sig_atomic_t sigchld_flag;
static volatile sig_atomic_t sigterm_flag;
static volatile sig_atomic_t shutdown_mode; /* 1 = poweroff, 2 = reboot */
static bool shutting_down;

/* ---------------------------------------------------------------------- */
/* logging                                                                */

static void init_log(const char *fmt, ...)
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

    int fd = open(INIT_LOG, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd >= 0) {
        dprintf(fd, "[%s] %s\n", stamp, msg);
        close(fd);
    }
    /* PID 1's stdout is /dev/console; serial console also receives this. */
    dprintf(STDOUT_FILENO, "[apencore-init %s] %s\n", stamp, msg);
}

/* ---------------------------------------------------------------------- */
/* small helpers                                                          */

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

static int mkdir_p(const char *path, mode_t mode)
{
    char tmp[512];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(tmp))
        return -1;
    snprintf(tmp, sizeof(tmp), "%s", path);
    if (tmp[len - 1] == '/')
        tmp[len - 1] = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, mode);
            *p = '/';
        }
    }
    return mkdir(tmp, mode) == 0 || errno == EEXIST ? 0 : -1;
}

static const char *state_name(int state)
{
    switch (state) {
    case ST_RUNNING:
        return "running";
    case ST_FAILED:
        return "failed";
    default:
        return "stopped";
    }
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

/* ---------------------------------------------------------------------- */
/* service files                                                          */

static int service_filter(const struct dirent *e)
{
    if (e->d_name[0] == '.')
        return 0;
    size_t n = strlen(e->d_name);
    return n > 8 && strcmp(e->d_name + n - 8, ".service") == 0;
}

static void parse_service_file(struct service *s, const char *path)
{
    FILE *fp = fopen(path, "r");
    if (!fp)
        return;
    char line[1024];
    bool have_exec = false;

    while (fgets(line, sizeof(line), fp)) {
        trim(line);
        if (line[0] == '#' || line[0] == ';' || line[0] == '\0' ||
            line[0] == '[')
            continue;
        char *eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = '\0';
        char *key = line;
        char *val = eq + 1;
        trim(key);
        trim(val);
        if (strcasecmp(key, "Name") == 0) {
            snprintf(s->title, sizeof(s->title), "%s", val);
        } else if (strcasecmp(key, "Description") == 0) {
            snprintf(s->description, sizeof(s->description), "%s", val);
        } else if (strcasecmp(key, "Exec") == 0) {
            snprintf(s->exec, sizeof(s->exec), "%s", val);
            have_exec = true;
        } else if (strcasecmp(key, "Type") == 0) {
            s->oneshot = strcasecmp(val, "oneshot") == 0;
        } else if (strcasecmp(key, "Restart") == 0) {
            s->restart_always = strcasecmp(val, "always") == 0;
        }
    }
    fclose(fp);
    if (!have_exec)
        init_log("service %s has no Exec= line; skipped", s->name);
}

static void load_services(void)
{
    struct dirent **namelist = NULL;
    int n = scandir(SERVICE_DIR, &namelist, service_filter, alphasort);
    if (n < 0) {
        init_log("could not read %s: %s", SERVICE_DIR, strerror(errno));
        return;
    }
    for (int i = 0; i < n && nservices < MAX_SERVICES; i++) {
        struct service *s = &services[nservices];
        memset(s, 0, sizeof(*s));
        snprintf(s->name, sizeof(s->name), "%s", namelist[i]->d_name);
        char *dot = strrchr(s->name, '.');
        if (dot)
            *dot = '\0';
        snprintf(s->title, sizeof(s->title), "%s", s->name);
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", SERVICE_DIR, namelist[i]->d_name);
        parse_service_file(s, path);
        if (s->exec[0]) {
            nservices++;
            init_log("registered service %s (%s)", s->name,
                     s->oneshot ? "oneshot" : "simple");
        }
    }
    for (int i = 0; i < n; i++)
        free(namelist[i]);
    free(namelist);
}

static struct service *find_service(const char *name)
{
    for (int i = 0; i < nservices; i++)
        if (strcmp(services[i].name, name) == 0)
            return &services[i];
    return NULL;
}

/* ---------------------------------------------------------------------- */
/* service control                                                        */

static int start_service(struct service *s, const char *why)
{
    if (s->pid > 0)
        return 0;

    char logpath[512];
    snprintf(logpath, sizeof(logpath), "%s/%s.log", LOG_DIR, s->name);
    mkdir_p(LOG_DIR, 0755);
    int logfd = open(logpath, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);

    pid_t pid = fork();
    if (pid < 0) {
        init_log("fork failed for %s: %s", s->name, strerror(errno));
        if (logfd >= 0)
            close(logfd);
        s->state = ST_FAILED;
        return -1;
    }
    if (pid == 0) {
        setsid();
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            if (devnull > 2)
                close(devnull);
        }
        if (logfd >= 0) {
            dup2(logfd, STDOUT_FILENO);
            dup2(logfd, STDERR_FILENO);
            if (logfd > 2)
                close(logfd);
        }
        /* Detach from PID 1's signal dispositions and mask. */
        signal(SIGCHLD, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        signal(SIGHUP, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);
        sigset_t empty;
        sigemptyset(&empty);
        sigprocmask(SIG_SETMASK, &empty, NULL);

        setenv("PATH",
               "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
               1);
        setenv("HOME", "/root", 1);
        setenv("TERM", "linux", 1);
        setenv("LANG", "en_US.UTF-8", 1);
        setenv("APENCORE_SERVICE", s->name, 1);
        setenv("DISPLAY", ":0", 1);
        chdir("/");
        execl("/bin/sh", "sh", "-c", s->exec, (char *)NULL);
        dprintf(STDERR_FILENO, "apencore-init: exec failed: %s\n",
                strerror(errno));
        _exit(127);
    }

    if (logfd >= 0)
        close(logfd);
    s->pid = pid;
    s->state = ST_RUNNING;
    s->last_start = time(NULL);
    s->next_restart = 0;
    s->kill_at = 0;
    init_log("started %s (pid %d, %s%s)", s->name, (int)pid, why,
             s->oneshot ? ", oneshot" : "");
    return 0;
}

static void stop_service(struct service *s, const char *why, bool restart)
{
    if (s->pid <= 0) {
        if (restart) {
            s->intentional_stop = false;
            s->restart_pending = false;
            start_service(s, "restart");
        }
        return;
    }

    s->intentional_stop = true;
    s->restart_pending = restart;
    s->next_restart = 0;
    if (kill(-s->pid, SIGTERM) != 0 && errno != ESRCH)
        kill(s->pid, SIGTERM);
    s->kill_at = time(NULL) + 3;
    init_log("%s %s (pid %d) -> SIGTERM", restart ? "restarting" : "stopping",
             s->name, (int)s->pid);
    (void)why;
}

static void reap_children(void)
{
    sigchld_flag = 0;
    for (;;) {
        int status = 0;
        pid_t pid = waitpid(-1, &status, WNOHANG);
        if (pid <= 0)
            break;

        struct service *s = NULL;
        for (int i = 0; i < nservices; i++)
            if (services[i].pid == pid) {
                s = &services[i];
                break;
            }
        if (!s) {
            continue; /* orphan process */
        }

        int code = WIFEXITED(status) ? WEXITSTATUS(status)
                                     : 128 + WTERMSIG(status);
        s->last_exit = code;
        s->pid = 0;
        s->kill_at = 0;
        bool clean = WIFEXITED(status) && WEXITSTATUS(status) == 0;

        if (s->restart_pending) {
            init_log("%s exited (status %d), restarting", s->name, code);
            s->restart_pending = false;
            s->intentional_stop = false;
            s->state = ST_STOPPED;
            start_service(s, "restart");
            continue;
        }

        if (s->intentional_stop) {
            s->state = ST_STOPPED;
            s->intentional_stop = false;
            init_log("%s stopped (status %d)", s->name, code);
            continue;
        }

        s->state = clean ? ST_STOPPED : ST_FAILED;
        init_log("%s exited (status %d)", s->name, code);

        if (s->restart_always && !s->oneshot && !shutting_down) {
            s->restarts++;
            s->next_restart = time(NULL) + (s->restarts > 10 ? 5 : 1);
            init_log("%s scheduled for restart in %d second(s)", s->name,
                     s->restarts > 10 ? 5 : 1);
        }
    }
}

static void tick_services(void)
{
    time_t now = time(NULL);
    for (int i = 0; i < nservices; i++) {
        struct service *s = &services[i];
        if (s->pid > 0 && s->kill_at && now >= s->kill_at) {
            init_log("%s did not exit on SIGTERM; sending SIGKILL", s->name);
            kill(-s->pid, SIGKILL);
            kill(s->pid, SIGKILL);
            s->kill_at = now + 2;
        }
        if (s->pid == 0 && s->next_restart && now >= s->next_restart &&
            s->restart_always && !s->intentional_stop && !shutting_down) {
            s->next_restart = 0;
            start_service(s, "auto-restart");
        }
    }
}

/* ---------------------------------------------------------------------- */
/* control socket                                                         */

static void append(char **buf, size_t *len, size_t *cap, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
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

static char *read_log_tail(const struct service *s, int nlines)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.log", LOG_DIR, s->name);
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return strdup("(no log output yet)\n");

    off_t size = lseek(fd, 0, SEEK_END);
    if (size < 0) {
        close(fd);
        return strdup("(cannot read log)\n");
    }
    const off_t maxread = 128 * 1024;
    off_t start = size > maxread ? size - maxread : 0;
    lseek(fd, start, SEEK_SET);
    size_t len = (size_t)(size - start);
    char *raw = malloc(len + 1);
    if (!raw) {
        close(fd);
        return NULL;
    }
    size_t got = 0;
    while (got < len) {
        ssize_t r = read(fd, raw + got, len - got);
        if (r <= 0)
            break;
        got += (size_t)r;
    }
    close(fd);
    raw[got] = '\0';
    if (start > 0) {
        char *nl = strchr(raw, '\n');
        if (nl)
            memmove(raw, nl + 1, strlen(nl + 1) + 1);
    }

    if (nlines <= 0)
        return raw;

    /* Keep only the last nlines lines. */
    size_t rawlen = strlen(raw);
    int count = 0;
    size_t pos = rawlen;
    while (pos > 0) {
        pos--;
        if (raw[pos] == '\n' && pos + 1 < rawlen)
            count++;
        if (count >= nlines)
            break;
    }
    char *tail = strdup(raw + (count >= nlines ? pos + 1 : 0));
    free(raw);
    return tail;
}

static int handle_client(int fd)
{
    char req[MAX_CLIENT_BUFSZ];
    ssize_t n = recv(fd, req, sizeof(req) - 1, 0);
    if (n <= 0)
        return 0;
    req[n] = '\0';
    char *nl = strpbrk(req, "\r\n");
    if (nl)
        *nl = '\0';

    char *save = NULL;
    char *cmd = strtok_r(req, " \t", &save);
    if (!cmd)
        cmd = "";
    char *arg1 = strtok_r(NULL, " \t", &save);
    char *arg2 = strtok_r(NULL, " \t", &save);

    char *out = NULL;
    size_t len = 0, cap = 0;
    bool stop_after = false;

    if (strcmp(cmd, "PING") == 0) {
        append(&out, &len, &cap, "OK\npong=1\n");
    } else if (strcmp(cmd, "LIST") == 0) {
        append(&out, &len, &cap, "OK\n");
        for (int i = 0; i < nservices; i++) {
            struct service *s = &services[i];
            const char *desc = s->description[0] ? s->description : s->title;
            /* keep the protocol line safe */
            char clean[256];
            size_t j = 0;
            for (size_t k = 0; desc[k] && j + 1 < sizeof(clean); k++)
                clean[j++] = (desc[k] == '\t' || desc[k] == '\n') ? ' ' : desc[k];
            clean[j] = '\0';
            append(&out, &len, &cap,
                   "SERVICE\t%s\t%s\t%d\t%d\t%s\n", s->name, state_name(s->state),
                   (int)s->pid, s->restarts, clean);
        }
    } else if (strcmp(cmd, "STATUS") == 0) {
        struct service *s = arg1 ? find_service(arg1) : NULL;
        if (!s) {
            append(&out, &len, &cap, "ERR service not found\n");
        } else {
            append(&out, &len, &cap,
                   "OK\nservice=%s\nstate=%s\npid=%d\nrestarts=%d\n"
                   "last_exit=%d\nlast_start=%ld\ntype=%s\nrestart=%s\nexec=%s\n",
                   s->name, state_name(s->state), (int)s->pid, s->restarts,
                   s->last_exit, (long)s->last_start,
                   s->oneshot ? "oneshot" : "simple",
                   s->restart_always ? "always" : "no", s->exec);
        }
    } else if (strcmp(cmd, "START") == 0) {
        struct service *s = arg1 ? find_service(arg1) : NULL;
        if (!s) {
            append(&out, &len, &cap, "ERR service not found\n");
        } else if (s->pid > 0) {
            append(&out, &len, &cap, "OK\nalready_running=1\n");
        } else {
            s->intentional_stop = false;
            s->restart_pending = false;
            if (start_service(s, "manual start") == 0)
                append(&out, &len, &cap, "OK\npid=%d\n", (int)s->pid);
            else
                append(&out, &len, &cap, "ERR could not fork\n");
        }
    } else if (strcmp(cmd, "STOP") == 0) {
        struct service *s = arg1 ? find_service(arg1) : NULL;
        if (!s) {
            append(&out, &len, &cap, "ERR service not found\n");
        } else {
            stop_service(s, "manual stop", false);
            append(&out, &len, &cap, "OK\n");
        }
    } else if (strcmp(cmd, "RESTART") == 0) {
        struct service *s = arg1 ? find_service(arg1) : NULL;
        if (!s) {
            append(&out, &len, &cap, "ERR service not found\n");
        } else {
            stop_service(s, "manual restart", true);
            append(&out, &len, &cap, "OK\n");
        }
    } else if (strcmp(cmd, "LOGS") == 0) {
        struct service *s = arg1 ? find_service(arg1) : NULL;
        if (!s) {
            append(&out, &len, &cap, "ERR service not found\n");
        } else {
            int lines = arg2 ? atoi(arg2) : 80;
            if (lines <= 0)
                lines = 80;
            if (lines > 2000)
                lines = 2000;
            char *log = read_log_tail(s, lines);
            append(&out, &len, &cap, "OK\n");
            if (log) {
                append(&out, &len, &cap, "%s", log);
                if (len == 0 || out[len - 1] != '\n')
                    append(&out, &len, &cap, "\n");
                free(log);
            }
        }
    } else if (strcmp(cmd, "SHUTDOWN") == 0) {
        if (arg1 && strcmp(arg1, "reboot") == 0)
            shutdown_mode = 2;
        else
            shutdown_mode = 1;
        append(&out, &len, &cap, "OK\n");
        stop_after = true;
    } else {
        append(&out, &len, &cap, "ERR unknown command\n");
        append(&out, &len, &cap, "hint=LIST|STATUS|START|STOP|RESTART|LOGS|POWEROFF|REBOOT\n");
    }

    if (out)
        send_all(fd, out, len);
    free(out);
    return stop_after ? 1 : 0;
}

static void accept_clients(void)
{
    for (;;) {
        int cfd = accept4(init_sock, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (cfd < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        /* make the accepted socket blocking for the request/response */
        int flags = fcntl(cfd, F_GETFL, 0);
        if (flags >= 0)
            fcntl(cfd, F_SETFL, flags & ~O_NONBLOCK);
        handle_client(cfd);
        close(cfd);
    }
}

static int setup_init_socket(void)
{
    mkdir_p(RUN_DIR, 0755);
    init_sock = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (init_sock < 0)
        return -1;
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    snprintf(sun.sun_path, sizeof(sun.sun_path), "%s", APENCORE_INIT_SOCK);
    unlink(APENCORE_INIT_SOCK);
    if (bind(init_sock, (struct sockaddr *)&sun, sizeof(sun)) != 0) {
        init_log("bind(%s) failed: %s", APENCORE_INIT_SOCK, strerror(errno));
        return -1;
    }
    chmod(APENCORE_INIT_SOCK, 0600);
    if (listen(init_sock, 16) != 0) {
        init_log("listen failed: %s", strerror(errno));
        return -1;
    }
    return 0;
}

/* ---------------------------------------------------------------------- */
/* early setup                                                            */

static void setup_environment(void)
{
    mkdir_p("/proc", 0555);
    mkdir_p("/sys", 0555);
    mkdir_p("/dev", 0755);
    mkdir_p("/run", 0755);
    mkdir_p("/tmp", 01777);

    if (mount("proc", "/proc", "proc", 0, NULL) != 0 && errno != EBUSY)
        dprintf(STDERR_FILENO, "mount /proc: %s\n", strerror(errno));
    if (mount("sysfs", "/sys", "sysfs", 0, NULL) != 0 && errno != EBUSY)
        dprintf(STDERR_FILENO, "mount /sys: %s\n", strerror(errno));
    if (mount("devtmpfs", "/dev", "devtmpfs", 0, "mode=0755") != 0 &&
        errno != EBUSY)
        dprintf(STDERR_FILENO, "mount /dev: %s\n", strerror(errno));

    mkdir_p("/dev/pts", 0755);
    mkdir_p("/dev/shm", 01777);
    mount("devpts", "/dev/pts", "devpts", 0, "mode=0620,ptmxmode=0666");
    mount("tmpfs", "/dev/shm", "tmpfs", 0, "mode=1777");

    mount("tmpfs", "/run", "tmpfs", 0, "mode=0755");
    mkdir_p(RUN_DIR, 0755);
    mkdir_p(LOG_DIR, 0755);
    mkdir_p("/run/user/0", 0700);
    chmod("/run/user/0", 0700);
    mkdir_p("/run/dbus", 0755);
    mount("tmpfs", "/tmp", "tmpfs", 0, "mode=1777");

    setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
    setenv("HOME", "/root", 1);
    setenv("TERM", "linux", 1);
    setenv("LANG", "en_US.UTF-8", 1);
}

static void set_early_hostname(void)
{
    char name[64] = "apencore";
    FILE *fp = fopen("/etc/hostname", "r");
    if (fp) {
        if (fgets(name, sizeof(name), fp)) {
            trim(name);
            if (!name[0])
                snprintf(name, sizeof(name), "apencore");
        }
        fclose(fp);
    }
    sethostname(name, strlen(name));
}

static void load_core_module(void)
{
    struct utsname u;
    if (uname(&u) != 0)
        return;
    char path[512];
    snprintf(path, sizeof(path),
             "/lib/modules/%s/extra/apencore_core.ko", u.release);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        init_log("core module not found at %s: %s", path, strerror(errno));
        return;
    }
    int ret = (int)syscall(SYS_finit_module, fd, "", 0);
    close(fd);
    if (ret == 0)
        init_log("loaded apencore_core.ko (kernel %s)", u.release);
    else if (errno == EEXIST)
        init_log("apencore_core already loaded");
    else
        init_log("could not load apencore_core: %s", strerror(errno));
}

/* ---------------------------------------------------------------------- */
/* signals / shutdown                                                     */

static void on_sigchld(int sig)
{
    (void)sig;
    sigchld_flag = 1;
}

static void on_sigterm(int sig)
{
    (void)sig;
    sigterm_flag = 1;
}

static void do_shutdown(int mode)
{
    shutting_down = true;
    init_log("%s requested", mode == 2 ? "reboot" : "poweroff");

    for (int i = 0; i < nservices; i++) {
        struct service *s = &services[i];
        if (s->pid > 0)
            kill(-s->pid, SIGTERM);
    }
    /* give services up to 3 seconds to exit */
    for (int waited = 0; waited < 30; waited++) {
        reap_children();
        bool any = false;
        for (int i = 0; i < nservices; i++)
            if (services[i].pid > 0)
                any = true;
        if (!any)
            break;
        usleep(100 * 1000);
    }
    for (int i = 0; i < nservices; i++)
        if (services[i].pid > 0)
            kill(-services[i].pid, SIGKILL);

    sync();
    if (init_sock >= 0)
        close(init_sock);
    unlink(APENCORE_INIT_SOCK);
    sleep(1);
    reboot(mode == 2 ? RB_AUTOBOOT : RB_POWER_OFF);
    init_log("reboot() returned: %s", strerror(errno));
    /* As a last resort, halt the machine. */
    for (;;)
        pause();
}

/* ---------------------------------------------------------------------- */

int main(void)
{
    struct sigaction sa;

    setvbuf(stdout, NULL, _IONBF, 0);
    mkdir_p("/run", 0755);
    mkdir_p(RUN_DIR, 0755);
    mkdir_p(LOG_DIR, 0755);
    init_log("ApenCoreOS init starting (PID %d)", (int)getpid());

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sigchld;
    sa.sa_flags = SA_NOCLDSTOP; /* no SA_RESTART: interrupt poll */
    sigaction(SIGCHLD, &sa, NULL);
    sa.sa_handler = on_sigterm;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGHUP, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);

    setup_environment();
    set_early_hostname();
    load_core_module();
    load_services();
    setup_init_socket();

    for (int i = 0; i < nservices; i++) {
        start_service(&services[i], "boot");
        if (services[i].oneshot && services[i].pid > 0) {
            /* Boot-time oneshots (udev coldplug, network bring-up) are
             * allowed to complete before the next service starts.  A
             * stuck oneshot is abandoned after 30 seconds so that the
             * console and desktop still come up. */
            time_t deadline = time(NULL) + 30;
            while (services[i].pid > 0 && time(NULL) < deadline) {
                reap_children();
                tick_services();
                usleep(50000);
            }
            if (services[i].pid > 0)
                init_log("oneshot %s still running after 30s; continuing boot",
                         services[i].name);
        }
    }

    for (;;) {
        if (sigterm_flag && !shutting_down) {
            sigterm_flag = 0;
            do_shutdown(shutdown_mode == 2 ? 2 : 1);
        }
        reap_children();
        tick_services();

        if (shutdown_mode && !shutting_down)
            do_shutdown(shutdown_mode);

        struct pollfd pfd = { .fd = init_sock, .events = POLLIN };
        int pr = poll(&pfd, 1, 100);
        if (pr > 0 && (pfd.revents & POLLIN))
            accept_clients();
    }
    return 0;
}
