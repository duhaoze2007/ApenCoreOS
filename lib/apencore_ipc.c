/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "apencore_ipc.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

static int connect_with_timeout(const char *sock_path, int timeout_ms)
{
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;

    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    if (strlen(sock_path) >= sizeof(sun.sun_path)) {
        close(fd);
        return -1;
    }
    strcpy(sun.sun_path, sock_path);

    if (connect(fd, (struct sockaddr *)&sun, sizeof(sun)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

char *apencore_rpc(const char *sock_path, const char *request, int timeout_ms)
{
    int fd = connect_with_timeout(sock_path, timeout_ms);
    if (fd < 0)
        return NULL;

    size_t req_len = strlen(request);
    char *line = malloc(req_len + 2);
    if (!line) {
        close(fd);
        return NULL;
    }
    memcpy(line, request, req_len);
    line[req_len] = '\n';
    line[req_len + 1] = '\0';

    size_t sent = 0;
    while (sent < req_len + 1) {
        ssize_t n = write(fd, line + sent, req_len + 1 - sent);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            free(line);
            close(fd);
            return NULL;
        }
        sent += (size_t)n;
    }
    free(line);

    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    if (!buf) {
        close(fd);
        return NULL;
    }
    for (;;) {
        if (len + 2048 > cap) {
            cap *= 2;
            char *nbuf = realloc(buf, cap);
            if (!nbuf) {
                free(buf);
                close(fd);
                return NULL;
            }
            buf = nbuf;
        }
        ssize_t n = read(fd, buf + len, cap - len - 1);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (n == 0)
            break;
        len += (size_t)n;
        if (len > (1 << 20)) /* protect the caller from a runaway server */
            break;
    }
    close(fd);
    buf[len] = '\0';
    return buf;
}

char *apencore_init_rpc(const char *request)
{
    return apencore_rpc(APENCORE_INIT_SOCK, request, 5000);
}

char *apencore_ctl_rpc(const char *request)
{
    return apencore_rpc(APENCORE_CTL_SOCK, request, 15000);
}

int apencore_rpc_ok(const char *response, char *err, size_t err_size)
{
    if (!response)
        return 0;
    if (strncmp(response, "OK", 2) == 0 &&
        (response[2] == '\0' || response[2] == '\n'))
        return 1;
    if (err && err_size) {
        const char *p = response;
        if (strncmp(p, "ERR ", 4) == 0)
            p += 4;
        size_t i = 0;
        while (p[i] && p[i] != '\n' && i + 1 < err_size) {
            err[i] = p[i];
            i++;
        }
        err[i] = '\0';
    }
    return 0;
}

const char *apencore_kv(const char *response, const char *key, char *out, size_t out_size)
{
    if (!response || !key)
        return NULL;
    size_t klen = strlen(key);
    const char *line = response;
    while (line && *line) {
        if (strncmp(line, key, klen) == 0 && line[klen] == '=') {
            const char *val = line + klen + 1;
            size_t i = 0;
            while (val[i] && val[i] != '\n') {
                if (out && i + 1 < out_size)
                    out[i] = val[i];
                i++;
            }
            if (out && out_size) {
                size_t n = i < out_size - 1 ? i : out_size - 1;
                out[n] = '\0';
            }
            return val;
        }
        line = strchr(line, '\n');
        if (line)
            line++;
    }
    return NULL;
}
