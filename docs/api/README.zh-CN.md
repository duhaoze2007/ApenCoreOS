# ApenCoreOS 开发者与 API 指南

**版本：** 0.1.0 Prototype  
**读者：** 想添加服务、控制命令、桌面应用、内核模块功能或 ARK 命令的贡献者。  
**语言：** [English](https://github.com/duhaoze2007/ApenCoreOS/blob/main/docs/api/README.md) · **网站：** [apencoreos.jackdu.cloud](https://apencoreos.jackdu.cloud)

本文档记录 ApenCoreOS 0.1.0 实际对外提供的接口。所需代码量很小，基本都是仓库里的纯 C；下面的表格说明扩展点在哪里，以及哪些行为必须保持兼容。

0.1.0 实时系统以 root 运行，不是一个强隔离的多用户操作系统。在把这些接口暴露给不可信代码之前，请先阅读文末「安全模型」。

## 0. 文档范围

| 接口 | 方向 | 事实来源 |
| --- | --- | --- |
| 服务监管协议 | root 客户端 ↔ `apencore-init` | [init/apencore-init.c](https://github.com/duhaoze2007/ApenCoreOS/blob/main/init/apencore-init.c) |
| 配置 / 遥测协议 | root 客户端 ↔ `apencored` | [daemon/apencored.c](https://github.com/duhaoze2007/ApenCoreOS/blob/main/daemon/apencored.c) |
| 内核模块 ABI | 用户态 ↔ `apencore_core.ko` | [lib/apencore_ioctl.h](https://github.com/duhaoze2007/ApenCoreOS/blob/main/lib/apencore_ioctl.h) |
| 服务定义文件 | `/etc/apencore/services/*.service` | [init/apencore-init.c](https://github.com/duhaoze2007/ApenCoreOS/blob/main/init/apencore-init.c) |
| C 客户端辅助库 | 用户态 C 代码 | [lib/apencore_ipc.h](https://github.com/duhaoze2007/ApenCoreOS/blob/main/lib/apencore_ipc.h) |
| 桌面控件 / 主题辅助函数 | GTK3 应用 | [desktop/apencore_ui.h](https://github.com/duhaoze2007/ApenCoreOS/blob/main/desktop/apencore_ui.h) |
| 启动器条目 | 桌面外壳 | [desktop/apencore-desktop.c](https://github.com/duhaoze2007/ApenCoreOS/blob/main/desktop/apencore-desktop.c) |
| ARK 监视器命令 | 裸机 ARK shell | [kernel/ark/kernel.c](https://github.com/duhaoze2007/ApenCoreOS/blob/main/kernel/ark/kernel.c) |

Linux 实时系统使用 Linux 6.8 LTS 作为硬件适配层；ARK 是同一张 ISO 上独立的从零内核。这里的接口都属于 ApenCore 自身，而不是 Linux 内核 API。

## 1. 系统结构

```text
GRUB2 混合 ISO（BIOS + UEFI）
├── Linux 6.8 LTS + ApenCore initramfs
│   └── apencore-init（PID 1）→ /etc/apencore/services/ 中的服务
│       ├── 00-udev       udev coldplug / DRM / 网卡
│       ├── 10-dbus       系统总线
│       ├── 20-apencored  /run/apencore/ctl.sock
│       ├── 30-heartbeat  arm 期间向 /dev/apencore 发送心跳
│       ├── 40-x11        Xorg + Openbox + apencore-desktop + GTK3 应用
│       ├── 50-network    DHCP 网络启动
│       └── 60/61-*       tty1 与串口 root 控制台
└── ARK（Multiboot2）→ kernel/ark/ark.elf，监视器命令
```

socket 位于 `/run/apencore/`，权限 `0600`，属主 root。0.1.0 中服务、桌面应用与 GUI 小工具都以 root 运行。

## 2. 通用约定

### 2.1 控制 socket 协议

`apencore-init` 与 `apencored` 使用同一种极简行协议，底层是 `AF_UNIX`、`SOCK_STREAM`：

1. 客户端连接后发送**一行**请求，以 `\n` 结尾。
2. 服务端处理请求，返回零行或多行响应。
3. 响应第一行是 `OK` 或 `ERR <message>`。
4. 响应完成后服务端关闭连接。
5. 客户端读取到 EOF，或按自身的超时策略结束。

没有 JSON、没有长度前缀、没有会话状态。一个连接只处理一条请求。`lib/apencore_ipc.c` 中的 `apencore_rpc()` 已经完整实现了这套逻辑。

请求长度限制属于实现细节：`apencore-init` 为 4 KiB，`apencored` 为 2 KiB。请求应尽量短。响应体形态包括 `key=value` 行、制表符分隔的表格行，或原始日志文本。

不要让不可信输入参与拼接请求字符串。守护进程在调用特权辅助程序之前，会校验主机名、时区、接口名和地址。

### 2.2 稳定性与兼容性

- 在 0.1.x 系列内，socket 路径（`APENCORE_INIT_SOCK`、`APENCORE_CTL_SOCK`）与已有请求名应保持稳定。
- 可以新增响应字段。客户端必须忽略未知的 `key=value` 行。
- 可以新增命令。未知命令会收到 `ERR unknown command` 以及一行 `hint=`。
- `apencore_core` 有显式的 ABI 版本。使用 `struct apencore_info.version` 对照 `APENCORE_ABI_VERSION` 检查；任何结构体 / ioctl 变化都应提升版本号，并保留旧 ioctl 编号。
- 服务文件格式为版本 1。目前未知字段会被忽略；新字段应保持可选。
- 桌面主题的 CSS 类名是共享约定，不是二进制 ABI。不要依赖精确像素尺寸。

## 3. apencore-init：服务监管器

**socket：** `/run/apencore/init.sock`（权限 `0600`）。**PID 1** 是 `/sbin/apencore-init`。它还会写 `/run/apencore/init.log` 和控制台。

### 3.1 命令

| 请求 | 响应 | 说明 |
| --- | --- | --- |
| `PING` | `OK` + `pong=1` | 存活检查。 |
| `LIST` | `OK` + `SERVICE` 行 | 每个已注册服务一行。 |
| `STATUS <name>` | `OK` + `key=value` 字段 | 未知服务返回 `ERR service not found`。 |
| `START <name>` | `OK` + `pid=<pid>`，或 `already_running=1`；失败返回 `ERR` | 清除手动 STOP 状态。 |
| `STOP <name>` | `OK` | 发送 SIGTERM；3 秒后仍存活则 SIGKILL。 |
| `RESTART <name>` | `OK` | 停止后在进程退出时重新启动。 |
| `LOGS <name> [N]` | `OK` + 原始日志尾部 | `N` 默认 80，范围 1..2000；最多读取末尾 128 KiB。 |
| `SHUTDOWN poweroff` / `SHUTDOWN reboot` | 返回 `OK`，随后开始关机 | 除 `reboot` 外的参数都按 poweroff 处理。先向所有服务发 SIGTERM，再调用 `reboot(2)`。 |

`LIST` 行为制表符分隔：

```text
SERVICE<TAB>name<TAB>state<TAB>pid<TAB>restarts<TAB>description
```

`state` 取值为 `running`、`stopped` 或 `failed`。description 中的制表符与换行会替换成空格。description 优先取 `Description=`，否则取 `Name=`，再否则取服务 id。

`STATUS` 字段为 `service`、`state`、`pid`、`restarts`、`last_exit`、`last_start`（Unix 时间戳）、`type`（`simple`/`oneshot`）、`restart`（`always`/`no`）、`exec`（原始 `Exec=` 字符串）。

### 3.2 示例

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

CLI 是协议的一个参考客户端：

```sh
apencore-ctl service list
apencore-ctl service status 40-x11
apencore-ctl service logs 40-x11 120
apencore-ctl service restart 40-x11
```

### 3.3 生命周期语义

- 服务按文件名字典序启动。启动阶段会等待 `oneshot` 服务完成（每个最长 30 秒）；`simple` 服务不会被等待。
- 每个服务拥有自己的 session 与进程组。`STOP`/`RESTART` 向进程组发送信号，因此 shell 派生的子进程也会收到。
- `Type=simple` + `Restart=always` 在退出 1 秒后自动重启；重启次数超过 10 次后延迟变为 5 秒。`oneshot` 服务永远不会自动重启。
- 通过 `STOP` 显式停止的服务会保持停止，直到 `START` 或 `RESTART`。
- `apencore-init` 回收子进程；`SHUTDOWN` 时向所有服务发 SIGTERM，等待最长 3 秒，然后对存活进程发 SIGKILL。
- 服务的 stdout/stderr 追加到 `/run/apencore/log/<name>.log`。这些日志在 tmpfs 上，重启后消失。

## 4. apencored：系统配置守护进程

**socket：** `/run/apencore/ctl.sock`（权限 `0600`）。由 `apencore-init` 作为 `20-apencored.service` 启动。主机名、时区、时钟、网络与看门狗的特权写入都由它负责。

### 4.1 命令

| 请求 | 响应 |
| --- | --- |
| `INFO` | 身份、uptime、内存、CPU 数、时区、时钟、loadavg、模块 / 看门狗状态。 |
| `HWINFO` | CPU 型号、架构、内存、DMI 厂商 / 产品 / BIOS、主机名。 |
| `VERSION` | `version=0.1.0`、`edition=Prototype`。 |
| `SET_HOSTNAME <name>` | 校验并设置主机名；返回 `hostname=`。 |
| `SET_TIMEZONE <zone>` | 校验 zoneinfo 名称；重写 `/etc/localtime` 与 `/etc/timezone`。 |
| `SET_TIME <unix-epoch>` | 设置 `CLOCK_REALTIME`；接受 946684800..4102444800。 |
| `NET_LIST` | 每个接口一行 `IF` 行。 |
| `NET_DHCP <iface>` | 执行 `ip link set up` 和 BusyBox `udhcpc`（使用 ApenCore 脚本）。 |
| `NET_STATIC <iface> <cidr> [gateway]` | 清空接口地址，添加新地址与可选默认路由。 |
| `WATCHDOG STATUS` | 当前看门狗状态。 |
| `WATCHDOG ARM <seconds>` | arm 内核看门狗；2..86400 秒。 |
| `WATCHDOG PING` | 发送一次心跳。 |
| `WATCHDOG DISARM` | disarm。 |
| `MODULE_INFO` | 原始 `apencore_core` 遥测。 |

未知命令返回 `ERR unknown command` 以及一行 `hint=`。

### 4.2 字段参考

`INFO` 返回以下字段（模块未加载时，`module_*` / 看门狗 / procs 字段为零或 absent）：

| 字段 | 含义 |
| --- | --- |
| `version`、`edition` | `0.1.0`、`Prototype`。 |
| `hostname` | 当前主机名。 |
| `kernel` | 内核版本（`uname -r`）。 |
| `uptime` | 开机秒数。 |
| `mem_total_kb`、`mem_available_kb` | `/proc/meminfo` 的值。 |
| `cpus` | 在线 CPU 数。 |
| `timezone` | 从 `/etc/localtime` 或 `/etc/timezone` 解析的时区名。 |
| `datetime` | `YYYY-MM-DD HH:MM:SS` 本地时间。 |
| `loadavg` | `/proc/loadavg` 内容。 |
| `module`、`module_abi` | `loaded`/`absent`；加载时的 ABI 版本。 |
| `watchdog_armed`、`watchdog_timeout_ms`、`heartbeat_count` | 模块看门狗状态。 |
| `procs`、`kernel_uptime_ms` | 进程数与内核上报的 uptime。 |

`NET_LIST` 行为制表符分隔：

```text
IF<TAB>name<TAB>state<TAB>mac<TAB>ipv4/prefix<TAB>rx_bytes<TAB>tx_bytes
```

没有 IPv4 地址时 `ipv4/prefix` 为 `-/0`。`state` 为 `up` 或 `down`。

`WATCHDOG STATUS` 返回 `OK` 以及 `armed=0|1`、`timeout_ms`、`reboot_on_timeout=0|1`、`heartbeat_count`、`state`（bit 0 = armed，bit 1 = 超时重启）。`ARM` 返回 `armed=1` 与 `timeout_sec=`；`DISARM` 返回 `armed=0`。

`MODULE_INFO` 返回 `abi_version`、`module_version`、`uptime_ms`、`mem_total_kb`、`mem_free_kb`、`procs`、`cpus`、`watchdog_armed`、`reboot_on_timeout`、`watchdog_timeout_ms`、`heartbeat_count`。

### 4.3 校验与副作用

- 主机名：1–63 个字母、数字、`-` 或 `.`，不能以 `-` 开头或结尾。守护进程写 `/etc/hostname` 并调用 `sethostname(2)`。
- 时区：不能以 `/` 开头、不能包含 `..` 或反斜杠；文件必须存在于 `/usr/share/zoneinfo/`。`/etc/localtime` 会变成符号链接，`/etc/timezone` 会被重写。
- `NET_DHCP` 会阻塞直到 `udhcpc` 退出。它通过 `/usr/lib/apencore/udhcpc.script` 在 `bound`/`renew` 时设置 IPv4 地址、默认路由与 `/etc/resolv.conf`，在 `deconfig` 时清空地址。
- `NET_STATIC` 校验接口、CIDR（IPv4 前缀 1..32）与可选网关（IPv4 字面量）；命令通过 `fork`/`execvp` 执行，不经过 shell。
- 上述修改都落在 squashfs + tmpfs 实时 overlay 中，重启即丢失；下一次启动时主机名会重新从 squashfs 中未经修改的 `/etc/hostname` 读取，即 `apencore`。

## 5. apencore_core：内核模块 ABI

**源码：** [kernel/apencore_core/apencore_core.c](https://github.com/duhaoze2007/ApenCoreOS/blob/main/kernel/apencore_core/apencore_core.c)  
**用户态 ABI 头：** [lib/apencore_ioctl.h](https://github.com/duhaoze2007/ApenCoreOS/blob/main/lib/apencore_ioctl.h)  
**ABI 版本：** `APENCORE_ABI_VERSION` = 1

### 5.1 设备与 ioctl

`apencore_core` 是一个 misc 字符设备，位于 `/dev/apencore`，提供遥测与可选的软件心跳看门狗。0.1.0 中节点注册模式为 `0666`。

| ioctl | 参数 | 权限 | 结果 |
| --- | --- | --- | --- |
| `APENCORE_IOC_GET_INFO` | `struct apencore_info *` | 无 | 填充遥测快照。 |
| `APENCORE_IOC_PING` | 无 | 无 | 记录一次心跳。 |
| `APENCORE_IOC_ARM` | `struct apencore_timeout *` | `CAP_SYS_ADMIN` | arm 看门狗。 |
| `APENCORE_IOC_DISARM` | 无 | `CAP_SYS_ADMIN` | disarm。 |

ABI 结构体（来自 `lib/apencore_ioctl.h`）：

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

`APENCORE_IOC_ARM` 接受 0（使用模块默认超时），生效值限制在 2..86400 秒。`mem_free_kb` 来自 `sysinfo.freeram`（空闲帧，不是 `MemAvailable`）。

示例：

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

目录：`/sys/kernel/apencore/`

| 文件 | 含义 |
| --- | --- |
| `version` | 模块版本（`0.1.0`）。 |
| `armed` | 看门狗 arming 中为 `1`，否则 `0`。 |
| `timeout_ms` | 当前超时毫秒数。 |
| `last_ping_ms` | 距上次心跳的毫秒数；从未心跳则为 `0`。 |
| `heartbeat_count` | 模块加载以来的心跳总数。 |
| `reboot_on_timeout` | 超时重启为 `1`，否则 `0`。 |

所有文件只读（0444）。

### 5.3 /dev/apencore 写命令

设备也接受 `write(2)` 写入短文本命令：

| 写入 | 效果 |
| --- | --- |
| `PING\n` | 等价于 `APENCORE_IOC_PING`。 |
| `ARM\n` 或 `ARM <seconds>\n` | 使用默认或给定超时 arm（限制 2..86400）。 |
| `DISARM\n` | disarm。 |

尾部空白会被去除；命令缓冲区为 64 字节。未知命令返回 `-EINVAL`。

### 5.4 看门狗行为

- 每次模块加载 / 启动后看门狗默认 **disarmed**；arm 始终是显式动作。
- 内核线程 `apencore-watchdog` 每 250 ms 醒来一次。arming 时比较 `jiffies` 与上次心跳加超时。
- `reboot_on_timeout=1`（默认）时，超时会打印 `apencore: heartbeat watchdog expired`，清除 armed 并调用 `kernel_restart(NULL)`。
- `reboot_on_timeout=0` 时只记录错误并 disarm，系统继续运行。
- 模块参数：`default_timeout_sec`（默认 30）、`reboot_on_timeout`（默认 true）。镜像中的 init 以默认参数加载模块；要设置参数需要自行加载（例如在 `/etc/modprobe.d/` 添加配置后用 `modprobe`，或修改 init 的加载调用）。
- `apencore-heartbeat` 只在模块报告 armed 时发送 `PING`，从不自行 arm。

### 5.5 安全模型

在实时原型中，所有 ApenCore 进程都以 root 运行，`/dev/apencore` 权限为 `0666`；ioctl 的 `ARM`/`DISARM` 有 `CAP_SYS_ADMIN` 检查，而便捷的 `write()` 路径没有。不要把 `/dev/apencore` 或 root socket 暴露给不可信用户。生产版本应收紧节点权限（例如 `0600`），和 / 或让所有控制经过一个特权守护进程；0.1.0 的信任模型见 [docs/ARCHITECTURE.md](https://github.com/duhaoze2007/ApenCoreOS/blob/main/docs/ARCHITECTURE.md)。

## 6. 服务定义格式

服务文件位于 `/etc/apencore/services/`，必须以 `.service` 结尾。服务 id 是去掉 `.service` 的文件名。文件按字典序启动，最多加载 64 个服务。

### 6.1 字段

| 键 | 必需 | 含义 |
| --- | --- | --- |
| `Name` | 否 | 人类可读标题（默认使用 id）。 |
| `Description` | 否 | 显示在 `LIST`/`STATUS` 与 Services GUI 中。 |
| `Exec` | 是 | 传给 `/bin/sh -c` 的命令字符串。加 `exec` 前缀可替换 shell。 |
| `Type` | 否 | `simple`（默认）或 `oneshot`。 |
| `Restart` | 否 | `always` 或 `no`（默认）。只有 `simple` 服务会自动重启。 |

`[Service]` 节头会被忽略；`#` 和 `;` 行是注释；键名大小写不敏感；其他键忽略。

### 6.2 运行环境

每个服务以 `setsid()` 启动，stdin 为 `/dev/null`，stdout/stderr 追加到 `/run/apencore/log/<id>.log`，工作目录为 `/`。环境包含：

- `PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin`
- `HOME=/root`
- `TERM=linux`
- `LANG=en_US.UTF-8`
- `DISPLAY=:0`
- `APENCORE_SERVICE=<id>`

进程以 root 运行。`Exec=` 通过 `/bin/sh -c` 执行；若希望服务 PID 就是真实程序并直接收到进程组信号，请使用 `exec /path/to/program`。可以使用 shell 语法，但注意服务文件中的字符串是原样书写的。

### 6.3 添加服务

创建文件后，要么重启，要么通过监管器重新加载。监管器只在启动时读取服务文件；创建新文件后，对已有服务执行 `RESTART` 不会重新加载服务列表。实时系统中若要立即生效，请将服务加入镜像后重新启动。

示例 `/etc/apencore/services/70-hello.service`：

```ini
[Service]
Name=Hello Agent
Description=Example service for ApenCoreOS contributors
Exec=exec /usr/lib/apencore/hello-agent
Type=simple
Restart=always
```

然后构建 / 安装程序；如果它是默认镜像的一部分，请添加冒烟检查。0.1.0 没有逐服务的 `User=`、依赖图、socket 激活或资源限制；启动顺序用文件名控制，服务应保持小巧。

## 7. libapencore：C 客户端辅助库

`lib/apencore_ipc.h` 是 `apencore-ctl`、GUI 应用与桌面共用的客户端 API。链接 `lib/apencore_ipc.c`（顶层 `Makefile` 会生成 `build/libapencore.a`）。

| 函数 | 行为 |
| --- | --- |
| `char *apencore_rpc(const char *sock_path, const char *request, int timeout_ms)` | 连接、发送一行请求、读取到 EOF。返回 `malloc()` 的响应；无法连接时返回 `NULL`。 |
| `char *apencore_init_rpc(const char *request)` | 对 `/run/apencore/init.sock` 的封装，超时 5 秒。 |
| `char *apencore_ctl_rpc(const char *request)` | 对 `/run/apencore/ctl.sock` 的封装，超时 15 秒。 |
| `int apencore_rpc_ok(const char *response, char *err, size_t err_size)` | 响应以 `OK` 开头返回 1；否则把 `ERR ` 后的消息复制到 `err`，返回 0。 |
| `const char *apencore_kv(const char *response, const char *key, char *out, size_t out_size)` | 查找第一个 `key=value` 行。返回指向响应内部的指针，并可把值复制到 `out`。 |

调用方拥有返回的字符串，必须 `free()`。`apencore_kv()` 返回的是响应缓存内部的指针，不要单独释放。客户端侧响应上限为 1 MiB；未知行应被忽略。

示例：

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

## 8. 桌面集成

### 8.1 UI 辅助函数

所有 ApenCore GTK3 应用都会链接 `desktop/apencore_ui.c`，并使用 [desktop/apencore_ui.h](https://github.com/duhaoze2007/ApenCoreOS/blob/main/desktop/apencore_ui.h) 中的辅助函数：

| 函数 | 用途 |
| --- | --- |
| `void apencore_ui_init(void)` | 加载共享的 `/usr/share/apencore/apencore.css` 主题与深色设置。在 `gtk_init()` 之后、创建控件之前调用。 |
| `void apencore_ui_add_css(const char *css)` | 以 `GTK_STYLE_PROVIDER_PRIORITY_APPLICATION` 添加应用专属 CSS。 |
| `GtkWidget *apencore_ui_header(const char *title, const char *subtitle)` | 创建带关闭按钮的主题化 `GtkHeaderBar`；`subtitle` 可为 `NULL`。 |
| `void apencore_ui_window(GtkWindow *window, const char *title, int width, int height)` | 设置标题、默认尺寸、居中位置与图标。 |
| `void apencore_ui_launch(const char *command_line)` | 使用继承的 `DISPLAY` 异步启动程序。 |
| `void apencore_ui_class(GtkWidget *widget, const char *css_class)` | 给控件添加 CSS 类。 |

共享主题定义了深色背景、霓虹强调色、panel/card/tile 类与常见控件样式。完整选择器见 [desktop/apencore.css](https://github.com/duhaoze2007/ApenCoreOS/blob/main/desktop/apencore.css)。常用类有 `card`、`section-title`、`dim`、`heading`、`accent`、`error`、`success`、`mono`、`panel`、`app-tile`、`tile-title`、`tile-desc`。

最小应用：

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

### 8.2 添加桌面应用

1. 新建 `desktop/apps/apencore-<name>.c`，使用 GTK3；需要系统数据时使用 `libapencore_ipc`（见第 7 节）。
2. 在顶层 [Makefile](https://github.com/duhaoze2007/ApenCoreOS/blob/main/Makefile) 的 `GTK_APPS` 中加入 `apencore-<name>`，并加入 install 命令。模式规则 `$(BUILD)/apencore-%` 会构建它并链接 `apencore_ui`、`libapencore`、GTK3 与 libm。需要额外库时（如 `apencore-terminal` 的 VTE），仿照终端目标添加显式规则。
3. 在 `desktop/apencore-desktop.c` 的 `apps[]` 表中加入条目。每项为 `{ title, description, icon, command }`；图标是 Adwaita 名称（如 `system-file-manager`、`utilities-terminal`、`accessories-calculator`）。命令通过 `g_spawn_command_line_async()` 启动。
4. 在 rootfs 中重新构建并安装；启动器瓦片会自动出现。顶部 panel 的快捷按钮是 `build_panel()` 中的独立静态条目，若要永久加入 panel，需要单独修改。

现有应用：`apencore-files`、`apencore-terminal`、`apencore-monitor`、`apencore-settings`、`apencore-editor`、`apencore-calc`、`apencore-paint`、`apencore-clock`、`apencore-services`。启动器还有一个 Quick Guide 瓦片，运行 `apencore-editor /usr/share/apencore/QUICKSTART.md`。

### 8.3 启动器与会话行为

- 会话在 `vt7` 上运行 Xorg + Openbox（`/etc/apencore/openbox/rc.xml`，顶部 margin 46 px 留给 DOCK panel）和 `apencore-desktop`。
- `apencore-desktop` 拥有壁纸窗口、顶部 panel 与启动器浮层。点击 panel 品牌按钮，或向进程发送 `SIGUSR1`（`kill -USR1 $(pgrep -x apencore-deskto)`）可以切换启动器。
- 所有应用继承 `DISPLAY=:0`。实时原型中 Xorg 不使用 XAUTHORITY cookie，客户端以 root 运行。
- `apencore-terminal` 是唯一依赖 VTE 的应用；其余应用只需要 GTK3。

## 9. ARK 监视器

ARK 是独立内核，不是 Linux 的子系统。它用 [kernel/ark/kernel.c](https://github.com/duhaoze2007/ApenCoreOS/blob/main/kernel/ark/kernel.c) 中的 `kernel_main()` 与 `run_command()` 组成一个极小的监视器。当前命令有 `help`、`sysinfo`、`mem`、`heap`、`heaptest`、`ticks`、`echo`、`clear`、`test`、`reboot`、`halt`、`version`。

添加命令：

1. 在 `kernel/ark/kernel.c` 中实现 `static void cmd_<name>(void)`，使用 `kprintf()`/`console_puts()` 输出。
2. 在 `run_command()` 中加入 `else if (strcmp(cmd, "<name>") == 0)` 分支。
3. 在 `cmd_help()` 中补充命令；如有必要，也把它加入 `test`。
4. 用 `make -C kernel/ark` 构建；重新构建 ISO 时确保 rootfs 构建流程重新编译 ARK。ARK 监视器没有稳定的 shell ABI；它是开发接口。内核代码可用的 C 接口包括 PMM（`pmm_alloc_page`、`pmm_free_page`）、`kmalloc`/`kfree`、framebuffer 控制台辅助函数、`serial_putc_raw` 与 `input_push`。详见 [docs/ARK.md](https://github.com/duhaoze2007/ApenCoreOS/blob/main/docs/ARK.md)。

## 10. 构建、测试与贡献

### 10.1 构建

```sh
make -j4                         # 用户态：init、守护进程、ctl、桌面 + 9 个应用
make -C kernel/apencore_core KDIR=/lib/modules/$(uname -r)/build
make -C kernel/ark
```

在准备好的 rootfs 中，完整命令是 `make -C /usr/src/apencoreos -j$(nproc)`。ISO 构建见 [docs/BUILD.md](https://github.com/duhaoze2007/ApenCoreOS/blob/main/docs/BUILD.md)；一键脚本是 `sudo scripts/build-all.sh`。

如果修改了内核模块 ABI 结构体，请提升 `APENCORE_ABI_VERSION`，并同步更新 `lib/apencore_ioctl.h` 与模块。新增服务或应用时，尽量补一条冒烟检查。

### 10.2 测试

在 BIOS 与 UEFI 下运行系统内冒烟测试：

```sh
sh /usr/share/apencore/tests/smoke.sh
```

它检查 init/daemon/模块、`/dev/apencore`、sysfs、X11、服务日志、看门狗 arm/心跳/disarm 循环，并启动每个 GUI 应用。当前版本在两种固件下均 22/22 通过。本地虚拟机可用 `scripts/run-qemu.sh bios|uefi`；截图与日志在 [docs/screenshots](https://github.com/duhaoze2007/ApenCoreOS/tree/main/docs/screenshots) 与 [docs/logs](https://github.com/duhaoze2007/ApenCoreOS/tree/main/docs/logs)。

### 10.3 贡献清单

- 新的 C 文件顶部加入 `// SPDX-License-Identifier: GPL-3.0-or-later`；项目采用 GPL-3.0-or-later。
- 保留已有请求名与响应字段；优先做增量修改，客户端会忽略未知字段。
- 校验所有会进入 root 辅助程序的字符串（接口名、时区、主机名、文件路径、shell 参数）。优先使用 `fork`/`execvp`，不要拼接 shell 命令。
- 接口变化时同步更新本指南与英文版；然后运行 `scripts/render-site-api.py` 重新生成网站 API 页面。
- 在 BIOS 与 UEFI 下都测试，并在 PR 中附上冒烟测试结果。
- 不要提交密钥、token 或特定机器的路径；推送前清理临时文件与备份。

## 安全模型

0.1.0 原型是单用户实时系统：PID 1、守护进程、Xorg、桌面和所有应用都以 root 运行，控制 socket 仅 root 可访问。没有用户隔离、polkit、SELinux/AppArmor、Secure Boot 或模块签名。`/dev/apencore` 当前权限为 `0666`（见第 5.5 节）。请把这些接口视为本地 root 接口，不要把 socket 或设备暴露给不可信进程。生产设计应把特权操作收窄到一个权限受限的守护进程，限制文件权限，加入认证，并启用 Secure Boot / 模块签名。

## 许可证

ApenCoreOS 采用 GNU General Public License v3.0 or later 许可。详见 [LICENSE](https://github.com/duhaoze2007/ApenCoreOS/blob/main/LICENSE)。ARK 的 8×8 字体属于公有领域；ISO 内的 Ubuntu 软件包保留各自许可证。
