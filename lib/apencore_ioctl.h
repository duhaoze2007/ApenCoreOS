/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * ApenCoreOS core runtime module - userspace ABI.
 *
 * /dev/apencore is a misc character device that provides a small,
 * stable window into the ApenCore core module: system telemetry gathered
 * inside the kernel, plus an optional software heartbeat watchdog.
 */
#ifndef APENCORE_IOCTL_H
#define APENCORE_IOCTL_H

#ifdef __KERNEL__
#include <linux/ioctl.h>
#include <linux/types.h>
#else
#include <linux/ioctl.h>
#include <linux/types.h>
#endif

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

#endif /* APENCORE_IOCTL_H */
