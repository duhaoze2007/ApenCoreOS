# ApenCoreOS 0.1.0 Prototype — Quick Guide / 快速指南

ApenCoreOS is a small industrial micro-OS prototype. It combines a
custom PID 1 (`apencore-init`), a root configuration daemon
(`apencored`), a core kernel module (`apencore_core`), a GTK3 desktop
shell and a set of self-written utilities. The live image boots from
CD-ROM or USB on both BIOS and UEFI machines (GRUB2 hybrid ISO).

## First steps

* The desktop starts automatically on VT7. Console logins are available
  on tty1 and on ttyS0 (115200 8N1), auto-logged in as root.
* The top panel has **Applications** (brand button), **Files**,
  **Terminal**, **Monitor**, **Settings**, a live CPU/MEM readout, the
  clock and the **Power** menu.
* The application launcher contains ten entries: Files, Terminal,
  System Monitor, Settings, Text Editor, Calculator, Paint, Clock,
  Services and the Quick Guide.
* Everything runs from RAM (squashfs + overlayfs); changes disappear
  after reboot unless you copy files elsewhere.

## Command line

```
apencore-ctl info                 # full system overview
apencore-ctl health               # init + daemon + core module
apencore-ctl hw                   # CPU / firmware / DMI inventory
apencore-ctl service list         # supervised services
apencore-ctl service logs 50-x11  # last 80 lines of a service log
apencore-ctl net list             # interfaces (eth0 gets DHCP at boot)
apencore-ctl hostname             # show hostname
apencore-ctl hostname line7-gw    # change hostname (apencored)
apencore-ctl timezone             # show timezone
apencore-ctl timezone Asia/Shanghai
apencore-ctl watchdog status
apencore-ctl watchdog arm 30      # arm the kernel heartbeat watchdog
apencore-ctl watchdog ping
apencore-ctl watchdog disarm
apencore-ctl poweroff | reboot
```

Services are described in `/etc/apencore/services/*.service`
(executed in filename order) and tracked by `apencore-init`.  The
control sockets are `/run/apencore/init.sock` and
`/run/apencore/ctl.sock` (root only in this prototype).

## Kernel module and watchdog

`apencore_core` provides `/dev/apencore` and `/sys/kernel/apencore/`.
It reports uptime, free memory, process count and heartbeat counters.
When armed with `apencore-ctl watchdog arm N`, the kernel restarts the
machine if it receives no ping for N seconds (minimum 2). The
`apencore-heartbeat` service pings it every 500 ms.  Arming is **not**
persistent: every boot starts disarmed.  If you arm a short timeout and
kill the heartbeat service, the machine will restart.

## Utilities (all self-written, no Windows binaries)

| Utility | Purpose |
|---|---|
| Files | GIO file browser: open, new folder, rename, delete |
| Terminal | VTE terminal running bash |
| System Monitor | CPU / memory, process table, End Task / Force Kill |
| Settings | hostname, timezone, clock, network, watchdog, hardware |
| Text Editor | UTF-8 notepad-style editor with open/save |
| Calculator | standard four-function/keyboard calculator |
| Paint | brush drawing, open image, save PNG |
| Clock | analog + digital clock, calendar, stopwatch |
| Services | start/stop/restart services and read their logs |

## Research kernel (ARK)

The ISO also carries an optional from-scratch x86-64 kernel
(`kernel/ark`, entered from the GRUB menu).  It is a small research
kernel with its own boot path, physical memory manager, paging, heap,
timer/keyboard interrupts and a kernel monitor; see
`docs/ARK.md`.  It is separate from the GTK3 desktop system.

## Files and source

* Source tree in the live system: `/usr/src/apencoreos`
* Theme: `/usr/share/apencore/apencore.css`
* Service configuration: `/etc/apencore/services`
* Logs: `/run/apencore/init.log`, `/run/apencore/log/<service>.log`
* Project: https://github.com/duhaoze2007/ApenCoreOS (GPL-3.0-or-later)

简体中文：ApenCoreOS 是面向工业设备的微型操作系统原型：自研 PID 1
初始化与服务监管器、系统配置守护进程、内核心跳/遥测模块、GTK3
桌面外壳与 9 个自研桌面小工具；ISO 支持 BIOS 与 UEFI 启动。桌面在
VT7 自动启动，串口/ttys0 与 tty1 自动登录 root。所有设置仅本次
启动有效（squashfs + overlayfs 内存根文件系统）。
