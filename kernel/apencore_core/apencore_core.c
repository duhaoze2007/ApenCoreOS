// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * ApenCoreOS core runtime module (apencore_core).
 *
 * This module is the kernel half of ApenCoreOS' core runtime.  It exposes
 * a misc character device (/dev/apencore) and a /sys/kernel/apencore
 * directory.  Through it, userspace can read kernel-side telemetry
 * (uptime, memory, process count, CPU count, heartbeat statistics) and can
 * arm a software heartbeat watchdog.  When the watchdog is armed and
 * userspace fails to ping it before the deadline, the kernel restarts the
 * machine (or, if reboot_on_timeout=0, logs and disarms).
 *
 * The watchdog is deliberately disarmed after every boot: industrial
 * integrators have to opt in explicitly (apencore-ctl watchdog arm N).
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/uaccess.h>
#include <linux/kthread.h>
#include <linux/delay.h>
#include <linux/jiffies.h>
#include <linux/spinlock.h>
#include <linux/reboot.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/mm.h>
#include <linux/sysinfo.h>
#include <linux/cpu.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/version.h>
#include <linux/utsname.h>
#include <linux/string.h>
#include <linux/capability.h>

#include "apencore_ioctl.h"

#define APENCORE_MODULE_VERSION "0.1.0"
#define APENCORE_DEFAULT_TIMEOUT_SEC 30

static bool reboot_on_timeout = true;
module_param(reboot_on_timeout, bool, 0644);
MODULE_PARM_DESC(reboot_on_timeout,
                 "Restart the machine when an armed heartbeat expires (default: true)");

static unsigned int default_timeout_sec = APENCORE_DEFAULT_TIMEOUT_SEC;
module_param(default_timeout_sec, uint, 0644);
MODULE_PARM_DESC(default_timeout_sec, "Default heartbeat timeout in seconds (default: 30)");

static struct task_struct *watchdog_task;
static struct kobject *apencore_kobj;

static DEFINE_SPINLOCK(watchdog_lock);
static bool watchdog_armed;
static unsigned long last_ping_jiffies;
static unsigned long timeout_jiffies;
static atomic64_t heartbeat_count = ATOMIC64_INIT(0);

static void update_snapshot(struct apencore_info *info)
{
    struct sysinfo si;
    struct task_struct *p;
    unsigned long flags;
    unsigned int procs = 0;

    memset(info, 0, sizeof(*info));
    si_meminfo(&si);
    rcu_read_lock();
    for_each_process(p)
        procs++;
    rcu_read_unlock();

    info->version = APENCORE_ABI_VERSION;
    info->uptime_ms = div_u64(ktime_get_boottime_ns(), 1000000);
    info->mem_total_kb = (u64)si.totalram << (PAGE_SHIFT - 10);
    info->mem_free_kb = (u64)si.freeram << (PAGE_SHIFT - 10);
    info->procs = procs;
    info->cpus = num_online_cpus();

    spin_lock_irqsave(&watchdog_lock, flags);
    if (watchdog_armed)
        info->state |= 1;
    if (reboot_on_timeout)
        info->state |= 2;
    info->timeout_ms = jiffies_to_msecs(timeout_jiffies);
    spin_unlock_irqrestore(&watchdog_lock, flags);

    info->heartbeat_count = (u64)atomic64_read(&heartbeat_count);
}

static void do_ping(void)
{
    unsigned long flags;

    spin_lock_irqsave(&watchdog_lock, flags);
    last_ping_jiffies = jiffies;
    spin_unlock_irqrestore(&watchdog_lock, flags);
    atomic64_inc(&heartbeat_count);
}

static int arm_watchdog(unsigned int timeout_sec)
{
    unsigned long flags;

    if (timeout_sec == 0)
        timeout_sec = default_timeout_sec;
    if (timeout_sec < 2)
        timeout_sec = 2;
    if (timeout_sec > 86400)
        timeout_sec = 86400;

    spin_lock_irqsave(&watchdog_lock, flags);
    timeout_jiffies = msecs_to_jiffies((u64)timeout_sec * 1000);
    last_ping_jiffies = jiffies;
    watchdog_armed = true;
    spin_unlock_irqrestore(&watchdog_lock, flags);
    pr_info("apencore: heartbeat watchdog armed for %u seconds\n", timeout_sec);
    return 0;
}

static void disarm_watchdog(const char *why)
{
    unsigned long flags;

    spin_lock_irqsave(&watchdog_lock, flags);
    watchdog_armed = false;
    spin_unlock_irqrestore(&watchdog_lock, flags);
    pr_info("apencore: heartbeat watchdog disarmed (%s)\n", why);
}

static int apencore_watchdog_thread(void *data)
{
    (void)data;

    while (!kthread_should_stop()) {
        unsigned long flags;
        bool expired = false;

        msleep_interruptible(250);

        spin_lock_irqsave(&watchdog_lock, flags);
        if (watchdog_armed &&
            time_after_eq(jiffies, last_ping_jiffies + timeout_jiffies))
            expired = true;
        spin_unlock_irqrestore(&watchdog_lock, flags);

        if (!expired)
            continue;

        if (reboot_on_timeout) {
            pr_emerg("apencore: heartbeat watchdog expired, restarting machine\n");
            watchdog_armed = false;
            kernel_restart(NULL);
            /* kernel_restart() does not return in practice; keep the
             * thread alive and disarmed if it somehow does. */
            disarm_watchdog("restart did not happen");
        } else {
            pr_err("apencore: heartbeat watchdog expired (reboot disabled)\n");
            disarm_watchdog("timeout, reboot_on_timeout=0");
        }
    }
    return 0;
}

/* ---- character device ------------------------------------------------- */

static ssize_t apencore_write(struct file *file, const char __user *buf,
                              size_t len, loff_t *off)
{
    char cmd[64];
    size_t n = min(len, sizeof(cmd) - 1);
    (void)file;
    (void)off;

    if (copy_from_user(cmd, buf, n))
        return -EFAULT;
    cmd[n] = '\0';
    while (n > 0 && (cmd[n - 1] == '\n' || cmd[n - 1] == '\r' ||
                     cmd[n - 1] == ' ' || cmd[n - 1] == '\t'))
        cmd[--n] = '\0';

    if (strcmp(cmd, "PING") == 0) {
        do_ping();
        return len;
    }
    if (strcmp(cmd, "DISARM") == 0) {
        disarm_watchdog("userspace request");
        return len;
    }
    if (strncmp(cmd, "ARM", 3) == 0) {
        unsigned int sec = default_timeout_sec;
        if (cmd[3] == ' ' && kstrtouint(cmd + 4, 10, &sec) != 0)
            sec = default_timeout_sec;
        arm_watchdog(sec);
        return len;
    }
    return -EINVAL;
}

static long apencore_ioctl(struct file *file, unsigned int cmd,
                           unsigned long arg)
{
    (void)file;

    switch (cmd) {
    case APENCORE_IOC_GET_INFO: {
        struct apencore_info info;
        update_snapshot(&info);
        if (copy_to_user((void __user *)arg, &info, sizeof(info)))
            return -EFAULT;
        return 0;
    }
    case APENCORE_IOC_PING:
        do_ping();
        return 0;
    case APENCORE_IOC_ARM: {
        struct apencore_timeout t;
        if (!capable(CAP_SYS_ADMIN))
            return -EPERM;
        if (copy_from_user(&t, (void __user *)arg, sizeof(t)))
            return -EFAULT;
        return arm_watchdog(t.timeout_sec);
    }
    case APENCORE_IOC_DISARM:
        if (!capable(CAP_SYS_ADMIN))
            return -EPERM;
        disarm_watchdog("userspace request");
        return 0;
    default:
        return -ENOTTY;
    }
}

static int apencore_open(struct inode *inode, struct file *file)
{
    (void)inode;
    (void)file;
    return 0;
}

static const struct file_operations apencore_fops = {
    .owner = THIS_MODULE,
    .open = apencore_open,
    .write = apencore_write,
    .unlocked_ioctl = apencore_ioctl,
#ifdef CONFIG_COMPAT
    .compat_ioctl = apencore_ioctl,
#endif
    .llseek = no_llseek,
};

static struct miscdevice apencore_misc = {
    .minor = MISC_DYNAMIC_MINOR,
    .name = "apencore",
    .fops = &apencore_fops,
    .mode = 0666,
};

/* ---- sysfs ------------------------------------------------------------ */

static ssize_t version_show(struct kobject *kobj, struct kobj_attribute *attr,
                            char *buf)
{
    (void)kobj;
    (void)attr;
    return sysfs_emit(buf, "%s\n", APENCORE_MODULE_VERSION);
}

static ssize_t armed_show(struct kobject *kobj, struct kobj_attribute *attr,
                          char *buf)
{
    unsigned long flags;
    bool armed;
    (void)kobj;
    (void)attr;

    spin_lock_irqsave(&watchdog_lock, flags);
    armed = watchdog_armed;
    spin_unlock_irqrestore(&watchdog_lock, flags);
    return sysfs_emit(buf, "%d\n", armed ? 1 : 0);
}

static ssize_t timeout_ms_show(struct kobject *kobj,
                               struct kobj_attribute *attr, char *buf)
{
    unsigned long flags;
    unsigned int ms;
    (void)kobj;
    (void)attr;

    spin_lock_irqsave(&watchdog_lock, flags);
    ms = jiffies_to_msecs(timeout_jiffies);
    spin_unlock_irqrestore(&watchdog_lock, flags);
    return sysfs_emit(buf, "%u\n", ms);
}

static ssize_t last_ping_ms_show(struct kobject *kobj,
                                 struct kobj_attribute *attr, char *buf)
{
    unsigned long flags;
    unsigned long last;
    (void)kobj;
    (void)attr;

    spin_lock_irqsave(&watchdog_lock, flags);
    last = last_ping_jiffies;
    spin_unlock_irqrestore(&watchdog_lock, flags);
    if (!last)
        return sysfs_emit(buf, "0\n");
    return sysfs_emit(buf, "%u\n",
                      jiffies_to_msecs(jiffies - last));
}

static ssize_t heartbeat_count_show(struct kobject *kobj,
                                    struct kobj_attribute *attr, char *buf)
{
    (void)kobj;
    (void)attr;
    return sysfs_emit(buf, "%lld\n",
                      (long long)atomic64_read(&heartbeat_count));
}

static ssize_t reboot_on_timeout_show(struct kobject *kobj,
                                      struct kobj_attribute *attr, char *buf)
{
    (void)kobj;
    (void)attr;
    return sysfs_emit(buf, "%d\n", reboot_on_timeout ? 1 : 0);
}

static struct kobj_attribute apencore_version_attr =
    __ATTR_RO(version);
static struct kobj_attribute apencore_armed_attr =
    __ATTR_RO(armed);
static struct kobj_attribute apencore_timeout_attr =
    __ATTR_RO(timeout_ms);
static struct kobj_attribute apencore_last_ping_attr =
    __ATTR_RO(last_ping_ms);
static struct kobj_attribute apencore_heartbeat_attr =
    __ATTR_RO(heartbeat_count);
static struct kobj_attribute apencore_reboot_attr =
    __ATTR_RO(reboot_on_timeout);

static struct attribute *apencore_attrs[] = {
    &apencore_version_attr.attr,
    &apencore_armed_attr.attr,
    &apencore_timeout_attr.attr,
    &apencore_last_ping_attr.attr,
    &apencore_heartbeat_attr.attr,
    &apencore_reboot_attr.attr,
    NULL,
};

static const struct attribute_group apencore_attr_group = {
    .attrs = apencore_attrs,
};

/* ---- init / exit ------------------------------------------------------ */

static int __init apencore_core_init(void)
{
    int ret;

    pr_info("apencore: core runtime module %s loading (kernel %s)\n",
            APENCORE_MODULE_VERSION, utsname()->release);

    timeout_jiffies = msecs_to_jiffies((u64)default_timeout_sec * 1000);
    last_ping_jiffies = jiffies;
    watchdog_armed = false;

    ret = misc_register(&apencore_misc);
    if (ret) {
        pr_err("apencore: misc_register failed: %d\n", ret);
        return ret;
    }

    apencore_kobj = kobject_create_and_add("apencore", kernel_kobj);
    if (!apencore_kobj) {
        pr_err("apencore: could not create /sys/kernel/apencore\n");
        misc_deregister(&apencore_misc);
        return -ENOMEM;
    }
    ret = sysfs_create_group(apencore_kobj, &apencore_attr_group);
    if (ret) {
        pr_err("apencore: sysfs_create_group failed: %d\n", ret);
        kobject_put(apencore_kobj);
        apencore_kobj = NULL;
        misc_deregister(&apencore_misc);
        return ret;
    }

    watchdog_task = kthread_run(apencore_watchdog_thread, NULL,
                                "apencore-watchdog");
    if (IS_ERR(watchdog_task)) {
        ret = PTR_ERR(watchdog_task);
        watchdog_task = NULL;
        pr_err("apencore: could not start watchdog thread: %d\n", ret);
        sysfs_remove_group(apencore_kobj, &apencore_attr_group);
        kobject_put(apencore_kobj);
        apencore_kobj = NULL;
        misc_deregister(&apencore_misc);
        return ret;
    }

    pr_info("apencore: /dev/apencore and /sys/kernel/apencore ready\n");
    return 0;
}

static void __exit apencore_core_exit(void)
{
    if (watchdog_task) {
        kthread_stop(watchdog_task);
        watchdog_task = NULL;
    }
    disarm_watchdog("module unloaded");
    if (apencore_kobj) {
        sysfs_remove_group(apencore_kobj, &apencore_attr_group);
        kobject_put(apencore_kobj);
        apencore_kobj = NULL;
    }
    misc_deregister(&apencore_misc);
    pr_info("apencore: core runtime module unloaded\n");
}

module_init(apencore_core_init);
module_exit(apencore_core_exit);

MODULE_AUTHOR("ApenCoreOS contributors");
MODULE_DESCRIPTION("ApenCoreOS core runtime: telemetry and heartbeat watchdog");
MODULE_LICENSE("GPL");
MODULE_VERSION(APENCORE_MODULE_VERSION);
