# ApenCoreOS Developer & API Guide

**Version:** 0.1.0 Prototype  
**Audience:** anyone adding a service, a control command, a desktop app, a kernel-module feature, or an ARK command.  
**Language:** [简体中文](https://github.com/duhaoze2007/ApenCoreOS/blob/main/docs/api/README.zh-CN.md) · **Website:** [apencoreos.jackdu.cloud](https://apencoreos.jackdu.cloud)

This guide documents the interfaces that ApenCoreOS 0.1.0 actually exposes. Most of the code you need is small, plain C, and already in the repository; the tables below tell you where to plug in and what must stay compatible.

The 0.1.0 live system runs as root and is not a hardened multi-user OS. Read [Security model](#security-model) before exposing any of these interfaces to untrusted code.

## 0. What this covers

| Interface | Direction | Source of truth |
| --- | --- | --- |
| Service supervisor protocol | root clients ↔ `apencore-init` | [init/apencore-init.c](https://github.com/duhaoze2007/ApenCoreOS/blob/main/init/apencore-init.c) |
| Configuration / telemetry protocol | root clients ↔ `apencored` | [daemon/apencored.c](https://github.com/duhaoze2007/ApenCoreOS/blob/main/daemon/apencored.c) |
| Kernel module ABI | userspace ↔ `apencore_core.ko` | [lib/apencore_ioctl.h](https://github.com/duhaoze2007/ApenCoreOS/blob/main/lib/apencore_ioctl.h) |
| Service definition files | `/etc/apencore/services/*.service` | [init/apencore-init.c](https://github.com/duhaoze2007/ApenCoreOS/blob/main/init/apencore-init.c) |
| C client helpers | userspace C code | [lib/apencore_ipc.h](https://github.com/duhaoze2007/ApenCoreOS/blob/main/lib/apencore_ipc.h) |
| Desktop widget/theme helpers | GTK3 applications | [desktop/apencore_ui.h](https://github.com/duhaoze2007/ApenCoreOS/blob/main/desktop/apencore_ui.h) |
| Launcher entries | desktop shell | [desktop/apencore-desktop.c](https://github.com/duhaoze2007/ApenCoreOS/blob/main/desktop/apencore-desktop.c) |
| ARK monitor commands | bare-metal ARK shell | [kernel/ark/kernel.c](https://github.com/duhaoze2007/ApenCoreOS/blob/main/kernel/ark/kernel.c) |

The Linux-based live system uses Linux 6.8 LTS as its hardware layer. ARK is the separate from-scratch kernel on the same ISO. The interfaces here are the ApenCore parts, not Linux kernel APIs.

## 1. System map

```text
GRUB2 hybrid ISO (BIOS + UEFI)
├── Linux 6.8 LTS + ApenCore initramfs
│   └── apencore-init (PID 1)  →  rows of services from /etc/apencore/services/
│       ├── 00-udev       udev coldplug / DRM / NIC
│       ├── 10-dbus       system bus
│       ├── 20-apencored  /run/apencore/ctl.sock
│       ├── 30-heartbeat  pings /dev/apencore while armed
│       ├── 40-x11        Xorg + Openbox + apencore-desktop + GTK3 apps
│       ├── 50-network    DHCP bring-up
│       └── 60/61-*       tty1 + serial root consoles
└── ARK (Multiboot2) → kernel/ark/ark.elf, monitor commands
```

Sockets live in `/run/apencore/` and are mode `0600`, owner root. Services, desktop apps and GUI utilities run as root in 0.1.0.

## 2. Shared conventions

### 2.1 Control-socket protocol

Both `apencore-init` and `apencored` use the same tiny line protocol on an `AF_UNIX`, `SOCK_STREAM` socket:

1. The client connects and sends **one** request line, terminated by `\n`.
2. The server handles the request and sends zero or more response lines.
3. The first response line is either `OK` or `ERR <message>`.
4. The server closes the connection when the response is complete.
5. The client reads until EOF or a selected timeout.

There is no JSON, no framing length, and no session state. One request per connection. `apencore_rpc()` in `lib/apencore_ipc.c` implements exactly this.

Request size limits are implementation details: 4 KiB for `apencore-init` and 2 KiB for `apencored`. Keep requests short. Response bodies use either `key=value` lines, tab-separated rows, or raw log text.

Do not build request strings from untrusted input. The daemon validates hostnames, timezones, interface names and addresses before it calls privileged helpers.

### 2.2 Stability and compatibility

- The socket paths (`APENCORE_INIT_SOCK`, `APENCORE_CTL_SOCK`) and existing request names are intended to stay stable within the 0.1.x series.
- New response keys may be added. Clients must ignore unknown `key=value` lines.
- New commands may be added. Unknown commands receive `ERR unknown command` plus a `hint=` line.
- `apencore_core` has an explicit ABI version. Check `struct apencore_info.version` against `APENCORE_ABI_VERSION`; bump the version for any struct/ioctl change and keep old ioctl numbers.
- The service-file format is version 1. Unknown keys are currently ignored; keep new keys optional.
- The desktop theme's CSS class names are shared conventions, not a binary ABI. Avoid depending on exact pixel sizes.

## 3. apencore-init: service supervisor

**Socket:** `/run/apencore/init.sock` (mode `0600`). **PID 1** is `/sbin/apencore-init`. It also logs to `/run/apencore/init.log` and the console.

### 3.1 Commands

| Request | Response | Notes |
| --- | --- | --- |
| `PING` | `OK` + `pong=1` | Liveness check. |
| `LIST` | `OK` + `SERVICE` rows | One row per registered service. |
| `STATUS <name>` | `OK` + `key=value` fields | `ERR service not found` if unknown. |
| `START <name>` | `OK` + `pid=<pid>`, or `already_running=1`; `ERR` on failure | Clears an intentional manual stop. |
| `STOP <name>` | `OK` | Sends SIGTERM, then SIGKILL after 3 s. |
| `RESTART <name>` | `OK` | Stops then starts again (after the process exits). |
| `LOGS <name> [N]` | `OK` + raw log tail | `N` defaults to 80, clamped to 1..2000; at most the last 128 KiB is read. |
| `SHUTDOWN poweroff` / `SHUTDOWN reboot` | `OK`, then shutdown begins | Any argument other than `reboot` means poweroff. Services get SIGTERM, then the system calls `reboot(2)`. |

`LIST` rows are tab-separated:

```text
SERVICE<TAB>name<TAB>state<TAB>pid<TAB>restarts<TAB>description
```

`state` is `running`, `stopped` or `failed`. Tabs and newlines in the description are replaced with spaces. The description is `Description=` if present, otherwise `Name=`, otherwise the service id.

`STATUS` fields are `service`, `state`, `pid`, `restarts`, `last_exit`, `last_start` (Unix epoch), `type` (`simple`/`oneshot`), `restart` (`always`/`no`) and `exec` (the raw `Exec=` string).

### 3.2 Example

```text
-> STATUS 40-x11
<- OK
   service=40-x11
   state=running
   pid=145
   restarts=0
   last_exit=0
   last_start=1798550159
   type=simple
   restart=always
   exec=exec /usr/lib/apencore/start-x11
```

The CLI is a reference client:

```sh
apencore-ctl service list
apencore-ctl service status 40-x11
apencore-ctl service logs 40-x11 120
apencore-ctl service restart 40-x11
```

### 3.3 Lifecycle semantics

- Services start in lexical filename order. `oneshot` services are waited for during boot (up to 30 seconds each); `simple` services are not.
- Every service runs in its own session and process group. `STOP`/`RESTART` send to the process group, so shell children are included.
- `Type=simple` with `Restart=always` is restarted after 1 second; after more than 10 restarts the delay becomes 5 seconds. `oneshot` services are never auto-restarted.
- A service stopped explicitly with `STOP` stays down until `START` or `RESTART`.
- `apencore-init` reaps children, restarts failed services, and on `SHUTDOWN` sends SIGTERM to every service, waits up to 3 seconds, then SIGKILLs survivors.
- Service stdout/stderr is appended to `/run/apencore/log/<name>.log`. These logs are on tmpfs and disappear on reboot.

## 4. apencored: system configuration daemon

**Socket:** `/run/apencore/ctl.sock` (mode `0600`). Started by `apencore-init` as the `20-apencored.service`. It owns privileged writes to hostname, timezone, clock, network and the watchdog.

### 4.1 Commands

| Request | Response |
| --- | --- |
| `INFO` | Identity, uptime, memory, CPU count, timezone, clock, load average, module/watchdog status. |
| `HWINFO` | CPU brand, architecture, memory, DMI vendor/product/BIOS, hostname. |
| `VERSION` | `version=0.1.0`, `edition=Prototype`. |
| `SET_HOSTNAME <name>` | Validates and applies a hostname; returns `hostname=`. |
| `SET_TIMEZONE <zone>` | Validates a zoneinfo name; rewrites `/etc/localtime` and `/etc/timezone`. |
| `SET_TIME <unix-epoch>` | Sets `CLOCK_REALTIME`; accepts 946684800..4102444800. |
| `NET_LIST` | One `IF` row per interface. |
| `NET_DHCP <iface>` | Runs `ip link set up` and BusyBox `udhcpc` with the ApenCore script. |
| `NET_STATIC <iface> <cidr> [gateway]` | Flushes the interface, adds the address, optional default route. |
| `WATCHDOG STATUS` | Current watchdog status. |
| `WATCHDOG ARM <seconds>` | Arms the kernel watchdog; 2..86400 s. |
| `WATCHDOG PING` | Sends one heartbeat. |
| `WATCHDOG DISARM` | Disarms it. |
| `MODULE_INFO` | Raw `apencore_core` telemetry. |

Unknown commands return `ERR unknown command` plus a `hint=` line.

### 4.2 Field reference

`INFO` returns these keys (the `module_*`/watchdog/procs keys are replaced with zero/absent values if the module is not loaded):

| Key | Meaning |
| --- | --- |
| `version`, `edition` | `0.1.0`, `Prototype`. |
| `hostname` | Current hostname. |
| `kernel` | Kernel release (`uname -r`). |
| `uptime` | Seconds since boot. |
| `mem_total_kb`, `mem_available_kb` | `/proc/meminfo` values. |
| `cpus` | Online CPU count. |
| `timezone` | Zone name resolved from `/etc/localtime` or `/etc/timezone`. |
| `datetime` | `YYYY-MM-DD HH:MM:SS` local time. |
| `loadavg` | Contents of `/proc/loadavg`. |
| `module`, `module_abi` | `loaded`/`absent`; ABI version if loaded. |
| `watchdog_armed`, `watchdog_timeout_ms`, `heartbeat_count` | Module watchdog state. |
| `procs`, `kernel_uptime_ms` | Process count and kernel-reported uptime. |

`NET_LIST` rows are tab-separated:

```text
IF<TAB>name<TAB>state<TAB>mac<TAB>ipv4/prefix<TAB>rx_bytes<TAB>tx_bytes
```

`ipv4/prefix` is `-/0` when the interface has no IPv4 address. `state` is `up` or `down`.

`WATCHDOG STATUS` returns `OK` plus `armed=0|1`, `timeout_ms`, `reboot_on_timeout=0|1`, `heartbeat_count`, `state` (bit 0 = armed, bit 1 = reboot-on-timeout). `ARM` returns `armed=1` and `timeout_sec=`; `DISARM` returns `armed=0`.

`MODULE_INFO` returns `abi_version`, `module_version`, `uptime_ms`, `mem_total_kb`, `mem_free_kb`, `procs`, `cpus`, `watchdog_armed`, `reboot_on_timeout`, `watchdog_timeout_ms` and `heartbeat_count`.

### 4.3 Validation and side effects

- Hostnames: 1–63 characters of letters, digits, `-` or `.`, no leading/trailing `-`. The daemon writes `/etc/hostname` and calls `sethostname(2)`.
- Timezones: no leading `/`, no `..`, no backslash; the file must exist under `/usr/share/zoneinfo/`. `/etc/localtime` becomes a symlink and `/etc/timezone` is rewritten.
- `NET_DHCP` blocks until `udhcpc` exits. It uses `/usr/lib/apencore/udhcpc.script` to configure the IPv4 address, default route and `/etc/resolv.conf` on `bound`/`renew`, and to flush the address on `deconfig`.
- `NET_STATIC` validates the interface, CIDR (IPv4 prefix 1..32) and optional gateway as an IPv4 literal; commands run via `fork`/`execvp`, never a shell.
- All of these changes land in the squashfs+tmpfs live overlay and are lost at reboot. On the next boot the hostname is read again from the pristine `/etc/hostname` in the squashfs image, which is `apencore`.

## 5. apencore_core: kernel module ABI

**Source:** [kernel/apencore_core/apencore_core.c](https://github.com/duhaoze2007/ApenCoreOS/blob/main/kernel/apencore_core/apencore_core.c)  
**Userspace ABI header:** [lib/apencore_ioctl.h](https://github.com/duhaoze2007/ApenCoreOS/blob/main/lib/apencore_ioctl.h)  
**ABI version:** `APENCORE_ABI_VERSION` = 1

### 5.1 Device and ioctl

`apencore_core` is a misc character device at `/dev/apencore`. It exposes telemetry and an optional software heartbeat watchdog. In 0.1.0 the node is registered with mode `0666`.

| ioctl | Argument | Privilege | Result |
| --- | --- | --- | --- |
| `APENCORE_IOC_GET_INFO` | `struct apencore_info *` | none | Fills the telemetry snapshot. |
| `APENCORE_IOC_PING` | none | none | Records a heartbeat. |
| `APENCORE_IOC_ARM` | `struct apencore_timeout *` | `CAP_SYS_ADMIN` | Arms the watchdog. |
| `APENCORE_IOC_DISARM` | none | `CAP_SYS_ADMIN` | Disarms it. |

The ABI structures, from `lib/apencore_ioctl.h`:

```c
#define APENCORE_IOC_MAGIC 0xA9
#define APENCORE_ABI_VERSION 1

struct apencore_info {
    __u32 version;      /* APENCORE_ABI_VERSION */
    __u32 state;        /* bit 0: watchdog armed, bit 1: reboot on timeout */
    __u64 uptime_ms;
    __u64 mem_total_kb;
    __u64 mem_free_kb;
    __u32 procs;
    __u32 cpus;
    __u32 timeout_ms;   /* watchdog timeout */
    __u32 reserved;
    __u64 heartbeat_count;
};

struct apencore_timeout {
    __u32 timeout_sec;
    __u32 reserved;
};

#define APENCORE_IOC_GET_INFO _IOR(APENCORE_IOC_MAGIC, 0x01, struct apencore_info)
#define APENCORE_IOC_PING     _IO(APENCORE_IOC_MAGIC, 0x02)
#define APENCORE_IOC_ARM      _IOW(APENCORE_IOC_MAGIC, 0x03, struct apencore_timeout)
#define APENCORE_IOC_DISARM   _IO(APENCORE_IOC_MAGIC, 0x04)
```

`APENCORE_IOC_ARM` accepts 0 (use the module's default timeout) and clamps the effective timeout to 2..86400 seconds. `mem_free_kb` comes from `sysinfo.freeram` (free frames, not `MemAvailable`).

Example:

```c
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "apencore_ioctl.h"

int main(void)
{
    int fd = open("/dev/apencore", O_RDWR);
    if (fd < 0) return 1;
    struct apencore_info info;
    if (ioctl(fd, APENCORE_IOC_GET_INFO, &info) == 0 &&
        info.version == APENCORE_ABI_VERSION) {
        /* use info.uptime_ms, info.mem_free_kb, info.procs, ... */
    }
    struct apencore_timeout t = { .timeout_sec = 30, .reserved = 0 };
    (void)ioctl(fd, APENCORE_IOC_ARM, &t);
    (void)ioctl(fd, APENCORE_IOC_PING, 0);
    close(fd);
    return 0;
}
```

### 5.2 sysfs

Directory: `/sys/kernel/apencore/`

| File | Meaning |
| --- | --- |
| `version` | Module version (`0.1.0`). |
| `armed` | `1` while the watchdog is armed, else `0`. |
| `timeout_ms` | Current timeout in milliseconds. |
| `last_ping_ms` | Milliseconds since the last heartbeat; `0` if none yet. |
| `heartbeat_count` | Total heartbeats since the module loaded. |
| `reboot_on_timeout` | `1` if expiry restarts the machine, else `0`. |

All files are read-only (0444).

### 5.3 Write commands on /dev/apencore

For convenience, the device also accepts short text commands through `write(2)`:

| Write | Effect |
| --- | --- |
| `PING\n` | Same as `APENCORE_IOC_PING`. |
| `ARM\n` or `ARM <seconds>\n` | Arms with the default or given timeout (clamped 2..86400). |
| `DISARM\n` | Disarms. |

Trailing whitespace is stripped; the command buffer is 64 bytes. Unknown commands return `-EINVAL`.

### 5.4 Watchdog behaviour

- The watchdog is **disarmed after every module load/boot**; arming is always explicit.
- The kernel thread `apencore-watchdog` wakes every 250 ms. When armed, it compares `jiffies` with the last heartbeat plus the timeout.
- On expiry with `reboot_on_timeout=1` (the default), it logs `apencore: heartbeat watchdog expired`, clears `armed` and calls `kernel_restart(NULL)`.
- With `reboot_on_timeout=0`, it logs the expiry, disarms and keeps running.
- Module parameters: `default_timeout_sec` (default 30) and `reboot_on_timeout` (default true). The shipped init loads the module with defaults; setting parameters requires loading it yourself (for example with `modprobe` after adding a drop-in under `/etc/modprobe.d/`, or by changing the init load call).
- `apencore-heartbeat` only sends `PING` while the module reports armed state; it never arms the watchdog.

### 5.5 Security model

In the live prototype every ApenCore process runs as root and `/dev/apencore` is mode `0666`; the ioctl `ARM`/`DISARM` calls are capability-checked with `CAP_SYS_ADMIN`, while the convenience `write()` path is not. Do not expose `/dev/apencore` or the root sockets to untrusted users. For a production build, change the node mode (for example `0600`) and/or route all control through a privileged daemon; the 0.1.0 trust model is documented in [docs/ARCHITECTURE.md](https://github.com/duhaoze2007/ApenCoreOS/blob/main/docs/ARCHITECTURE.md).

## 6. Service definition format

Service files live in `/etc/apencore/services/` and must end in `.service`. The service id is the filename with `.service` removed. Files are started in lexical order and at most 64 services are loaded.

### 6.1 Fields

| Key | Required | Meaning |
| --- | --- | --- |
| `Name` | no | Human-readable title (defaults to the id). |
| `Description` | no | Shown in `LIST`/`STATUS` and the Services GUI. |
| `Exec` | yes | Command string passed to `/bin/sh -c`. Prefix with `exec` to replace the shell. |
| `Type` | no | `simple` (default) or `oneshot`. |
| `Restart` | no | `always` or `no` (default). Only `simple` services are auto-restarted. |

The section header `[Service]` is ignored; `#` and `;` lines are comments; keys are case-insensitive. Other keys are ignored.

### 6.2 Runtime environment

Each service is started with `setsid()`, stdin on `/dev/null`, stdout/stderr appended to `/run/apencore/log/<id>.log`, and the working directory set to `/`. The environment includes:

- `PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin`
- `HOME=/root`
- `TERM=linux`
- `LANG=en_US.UTF-8`
- `DISPLAY=:0`
- `APENCORE_SERVICE=<id>`

The process runs as root. `Exec=` is executed through `/bin/sh -c`; use `exec /path/to/program` when the service should have the real program as its PID and receive process-group signals directly. You can use shell constructs, but keep quoting in mind because the string is written verbatim in the service file.

### 6.3 Adding a service

Create the file, then either reboot or reload it through the supervisor. The supervisor reads files only at startup; after creating a new file, a `RESTART` of an existing service does not reload the service list. For a live change, install the file and use a new boot, or add the service to the image.

Example `/etc/apencore/services/70-hello.service`:

```ini
[Service]
Name=Hello Agent
Description=Example service for ApenCoreOS contributors
Exec=exec /usr/lib/apencore/hello-agent
Type=simple
Restart=always
```

Then build/install the program and add a smoke check if it is part of the default image. There is no per-service `User=`, dependency graph, socket activation or resource limit in 0.1.0; use filename order for boot ordering and keep services small.

## 7. libapencore: C client helpers

`lib/apencore_ipc.h` is the shared client API used by `apencore-ctl`, the GUI apps and the desktop. Link `lib/apencore_ipc.c` (the top-level `Makefile` puts it in `build/libapencore.a`).

| Function | Behaviour |
| --- | --- |
| `char *apencore_rpc(const char *sock_path, const char *request, int timeout_ms)` | Connect, send one request line, read until EOF. Returns a `malloc()`ed response; `NULL` if the socket cannot be reached. |
| `char *apencore_init_rpc(const char *request)` | `apencore_rpc` for `/run/apencore/init.sock` with a 5 s timeout. |
| `char *apencore_ctl_rpc(const char *request)` | `apencore_rpc` for `/run/apencore/ctl.sock` with a 15 s timeout. |
| `int apencore_rpc_ok(const char *response, char *err, size_t err_size)` | Returns 1 if the response starts with `OK`; otherwise copies the message after `ERR ` into `err` and returns 0. |
| `const char *apencore_kv(const char *response, const char *key, char *out, size_t out_size)` | Finds the first `key=value` line. Returns a pointer into `response` and optionally copies the value into `out`. |

The caller owns the returned string and must `free()` it. `apencore_kv()` returns a pointer into the response buffer, so do not free it separately. Responses are at most 1 MiB by client-side limit; unknown lines should be ignored.

Example:

```c
#include <stdio.h>
#include <stdlib.h>
#include "apencore_ipc.h"

int main(void)
{
    char *resp = apencore_ctl_rpc("SET_HOSTNAME edge-01");
    char err[256];
    if (!resp) {
        fprintf(stderr, "apencored is not reachable\n");
        return 1;
    }
    if (!apencore_rpc_ok(resp, err, sizeof(err))) {
        fprintf(stderr, "hostname: %s\n", err);
        free(resp);
        return 1;
    }
    char hostname[128];
    if (apencore_kv(resp, "hostname", hostname, sizeof(hostname)))
        printf("hostname is now %s\n", hostname);
    free(resp);
    return 0;
}
```

## 8. Desktop integration

### 8.1 UI helpers

All ApenCore GTK3 applications link `desktop/apencore_ui.c` and call these helpers from [desktop/apencore_ui.h](https://github.com/duhaoze2007/ApenCoreOS/blob/main/desktop/apencore_ui.h):

| Function | Purpose |
| --- | --- |
| `void apencore_ui_init(void)` | Loads the shared `/usr/share/apencore/apencore.css` theme and dark settings. Call after `gtk_init()`, before creating widgets. |
| `void apencore_ui_add_css(const char *css)` | Adds application-specific CSS with `GTK_STYLE_PROVIDER_PRIORITY_APPLICATION`. |
| `GtkWidget *apencore_ui_header(const char *title, const char *subtitle)` | Creates a themed `GtkHeaderBar` with a close button. `subtitle` may be `NULL`. |
| `void apencore_ui_window(GtkWindow *window, const char *title, int width, int height)` | Sets title, default size, center position and icon. |
| `void apencore_ui_launch(const char *command_line)` | Spawns a program asynchronously using the inherited `DISPLAY`. |
| `void apencore_ui_class(GtkWidget *widget, const char *css_class)` | Adds a CSS class to a widget. |

The shared theme defines dark backgrounds, neon accents, panel/card/tile classes and common widget styling. The full selector list lives in [desktop/apencore.css](https://github.com/duhaoze2007/ApenCoreOS/blob/main/desktop/apencore.css). Useful classes include `card`, `section-title`, `dim`, `heading`, `accent`, `error`, `success`, `mono`, `panel`, `app-tile`, `tile-title`, `tile-desc`.

A minimal application:

```c
#include <gtk/gtk.h>
#include "apencore_ui.h"

int main(int argc, char **argv)
{
    gtk_init(&argc, &argv);
    apencore_ui_init();

    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    apencore_ui_window(GTK_WINDOW(win), "My ApenCore App", 800, 560);
    gtk_window_set_titlebar(GTK_WINDOW(win),
                            apencore_ui_header("My App", "ApenCoreOS"));
    g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    gtk_container_add(GTK_CONTAINER(win), gtk_label_new("Hello ApenCoreOS"));
    gtk_widget_show_all(win);
    gtk_main();
    return 0;
}
```

### 8.2 Adding a desktop app

1. Create `desktop/apps/apencore-<name>.c` using GTK3 and, if it needs system data, `libapencore_ipc` (see section 7).
2. Add `apencore-<name>` to `GTK_APPS` in the top-level [Makefile](https://github.com/duhaoze2007/ApenCoreOS/blob/main/Makefile) and to the install command. The pattern rule `$(BUILD)/apencore-%` builds it and links `apencore_ui`, `libapencore`, GTK3 and libm. If the app needs an extra library (like VTE for `apencore-terminal`), add an explicit rule modelled on the terminal target.
3. Add an entry to the `apps[]` table in `desktop/apencore-desktop.c`. Each entry is `{ title, description, icon, command }`; icons are Adwaita names (for example `system-file-manager`, `utilities-terminal`, `accessories-calculator`). The command is passed to `g_spawn_command_line_async()`.
4. Rebuild in the rootfs and reinstall; the launcher tile appears automatically. The panel quick-launch buttons are separate static entries in `build_panel()` and need their own edit if you want a permanent panel shortcut.

Existing apps: `apencore-files`, `apencore-terminal`, `apencore-monitor`, `apencore-settings`, `apencore-editor`, `apencore-calc`, `apencore-paint`, `apencore-clock`, `apencore-services`. The launcher also carries a Quick Guide tile that runs `apencore-editor /usr/share/apencore/QUICKSTART.md`.

### 8.3 Launcher and session behaviour

- The session runs Xorg on `vt7` with Openbox (`/etc/apencore/openbox/rc.xml`, top margin 46 px for the DOCK panel) and `apencore-desktop`.
- `apencore-desktop` owns the wallpaper window, the top panel and the launcher overlay. The launcher is toggled by the panel brand button or by sending `SIGUSR1` to the process (`kill -USR1 $(pgrep -x apencore-deskto)`).
- All apps inherit `DISPLAY=:0`. Xorg runs without XAUTHORITY cookies and clients run as root in the live prototype.
- `apencore-terminal` is the only app with a VTE dependency; the other apps need only GTK3.

## 9. ARK monitor

ARK is a separate kernel, not a Linux subsystem. Its `kernel_main()` and `run_command()` in [kernel/ark/kernel.c](https://github.com/duhaoze2007/ApenCoreOS/blob/main/kernel/ark/kernel.c) form a tiny monitor. Current commands are `help`, `sysinfo`, `mem`, `heap`, `heaptest`, `ticks`, `echo`, `clear`, `test`, `reboot`, `halt` and `version`.

To add a command:

1. Implement a `static void cmd_<name>(void)` in `kernel/ark/kernel.c` using `kprintf()`/`console_puts()`.
2. Add an `else if (strcmp(cmd, "<name>") == 0)` branch in `run_command()`.
3. Add it to `cmd_help()` and, if useful, to the `test` routine.
4. Build with `make -C kernel/ark`, then `make -C kernel/ark clean` in the rootfs build if you rebuild the ISO. There is no stable ARK shell ABI; the monitor is a development interface. The C interfaces available to kernel code are the PMM (`pmm_alloc_page`, `pmm_free_page`), `kmalloc`/`kfree`, `fb_*` console helpers, `serial_putc_raw`, and `input_push`. See [docs/ARK.md](https://github.com/duhaoze2007/ApenCoreOS/blob/main/docs/ARK.md).

## 10. Build, test and contribute

### 10.1 Build

```sh
make -j4                         # userspace: init, daemons, ctl, desktop + 9 apps
make -C kernel/apencore_core KDIR=/lib/modules/$(uname -r)/build
make -C kernel/ark
```

Inside a prepared rootfs the full command is `make -C /usr/src/apencoreos -j$(nproc)`. ISO construction is described in [docs/BUILD.md](https://github.com/duhaoze2007/ApenCoreOS/blob/main/docs/BUILD.md); the one-shot path is `sudo scripts/build-all.sh`.

If you change the kernel module ABI structures, bump `APENCORE_ABI_VERSION` and update both `lib/apencore_ioctl.h` and the module. If you add a new service or app, add a smoke check where practical.

### 10.2 Test

Run the in-system smoke test on BIOS and UEFI:

```sh
sh /usr/share/apencore/tests/smoke.sh
```

It checks the init/daemon/module, `/dev/apencore`, sysfs, X11, service logs, the watchdog arm/heartbeat/disarm cycle and launches every GUI app. The current release passes 22/22 on both firmware paths. Use `scripts/run-qemu.sh bios|uefi` for a local VM; screenshots and logs are under [docs/screenshots](https://github.com/duhaoze2007/ApenCoreOS/tree/main/docs/screenshots) and [docs/logs](https://github.com/duhaoze2007/ApenCoreOS/tree/main/docs/logs).

### 10.3 Contributor checklist

- Put `// SPDX-License-Identifier: GPL-3.0-or-later` at the top of new C files; the project is GPL-3.0-or-later.
- Keep existing request names and response keys. Additive changes are preferred; clients ignore unknown keys.
- Validate all strings that reach root helpers (interfaces, timezones, hostnames, file paths, shell arguments). Prefer `fork`/`execvp` over shell construction.
- Update this guide and its Chinese version when the interface changes; then regenerate the website API pages with `scripts/render-site-api.py`.
- Test on BIOS and UEFI, and include the smoke-test result in the pull request.
- Do not commit secrets, tokens or machine-specific paths. Delete scratch files and backups before pushing.

## Security model

The 0.1.0 prototype is a single-user live system: PID 1, the daemons, Xorg, the desktop and every app run as root, and the control sockets are root-only. There is no user separation, polkit, SELinux/AppArmor, Secure Boot or signed modules. `/dev/apencore` is currently mode `0666` (see section 5.5). Treat these interfaces as local root interfaces; do not expose the sockets or device to untrusted processes. For a production design, move privileged operations behind a narrowed daemon, restrict file modes, add authentication, and enable Secure Boot/module signing.

## License

ApenCoreOS is licensed under the GNU General Public License v3.0 or later. See [LICENSE](https://github.com/duhaoze2007/ApenCoreOS/blob/main/LICENSE). The ARK 8×8 font is public domain; Ubuntu packages in the ISO retain their own licenses.
