// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * apencore-heartbeat - userspace companion for the ApenCore watchdog.
 *
 * When the core module's watchdog is armed, this daemon pings it every
 * interval.  It never arms the watchdog itself: arming is an explicit
 * administrative action (apencore-ctl watchdog arm N or the Settings
 * panel).  If this daemon dies and the watchdog is armed, the kernel-side
 * timeout fires.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "apencore_ioctl.h"

static volatile sig_atomic_t stop_flag;

static void on_signal(int sig)
{
    (void)sig;
    stop_flag = 1;
}

int main(int argc, char **argv)
{
    int interval_ms = 1000;
    int once = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--once") == 0)
            once = 1;
        else if (strcmp(argv[i], "--interval-ms") == 0 && i + 1 < argc)
            interval_ms = atoi(argv[++i]);
        else if (strcmp(argv[i], "--help") == 0) {
            printf("usage: apencore-heartbeat [--interval-ms N] [--once]\n");
            return 0;
        }
    }
    if (interval_ms < 100)
        interval_ms = 100;

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);

    int last_armed = -1;
    int last_module = -1;
    printf("apencore-heartbeat: starting, interval %d ms\n", interval_ms);
    fflush(stdout);

    while (!stop_flag) {
        int fd = open("/dev/apencore", O_RDWR | O_CLOEXEC);
        if (fd < 0) {
            if (last_module != 0) {
                printf("apencore-heartbeat: /dev/apencore not available: %s\n",
                       strerror(errno));
                fflush(stdout);
                last_module = 0;
            }
        } else {
            last_module = 1;
            struct apencore_info info;
            if (ioctl(fd, APENCORE_IOC_GET_INFO, &info) == 0) {
                int armed = (info.state & 1) ? 1 : 0;
                if (armed != last_armed) {
                    printf("apencore-heartbeat: watchdog %s (timeout %u ms, heartbeats %llu)\n",
                           armed ? "ARMED" : "disarmed", info.timeout_ms,
                           (unsigned long long)info.heartbeat_count);
                    fflush(stdout);
                    last_armed = armed;
                }
                if (armed) {
                    if (ioctl(fd, APENCORE_IOC_PING, 0) != 0) {
                        printf("apencore-heartbeat: PING failed: %s\n",
                               strerror(errno));
                        fflush(stdout);
                    }
                }
            } else {
                printf("apencore-heartbeat: GET_INFO failed: %s\n",
                       strerror(errno));
                fflush(stdout);
            }
            close(fd);
        }
        if (once)
            break;
        struct timespec ts = { .tv_sec = interval_ms / 1000,
                               .tv_nsec = (long)(interval_ms % 1000) * 1000000L };
        while (!stop_flag && nanosleep(&ts, &ts) < 0 && errno == EINTR)
            ;
    }
    printf("apencore-heartbeat: stopping\n");
    fflush(stdout);
    return 0;
}
