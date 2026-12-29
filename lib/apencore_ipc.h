/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * ApenCoreOS - line oriented IPC helpers shared by userspace tools.
 *
 * Both apencore-init and apencored expose a small AF_UNIX control
 * interface.  A client sends exactly one request line and reads the
 * response until the server closes the connection.  The first response
 * line is "OK" or "ERR <message>".
 */
#ifndef APENCORE_IPC_H
#define APENCORE_IPC_H

#include <stddef.h>

#define APENCORE_INIT_SOCK "/run/apencore/init.sock"
#define APENCORE_CTL_SOCK  "/run/apencore/ctl.sock"

/* Send one request line to a control socket.  Returns a malloc()ed
 * response on success, NULL when the socket cannot be reached.  The
 * caller owns the returned buffer. */
char *apencore_rpc(const char *sock_path, const char *request, int timeout_ms);

/* Convenience wrappers for the two well known sockets. */
char *apencore_init_rpc(const char *request);
char *apencore_ctl_rpc(const char *request);

/* Returns 1 when the response starts with "OK", 0 otherwise.  On error
 * the message after "ERR " is copied into err (when err != NULL). */
int apencore_rpc_ok(const char *response, char *err, size_t err_size);

/* Find "key=value" in a response.  Returns the value (pointer into resp)
 * or NULL.  The value is copied into out when out != NULL. */
const char *apencore_kv(const char *response, const char *key, char *out, size_t out_size);

#endif /* APENCORE_IPC_H */
