# ApenCoreOS 架构说明（0.1.0 Prototype）

本文描述 ApenCoreOS 0.1.0 的实际实现，而不是概念愿景。主系统（Linux
6.8 LTS 硬件层 + ApenCore 自研核心用户态）与 ARK（自研研究内核）共享同一个
GRUB 混合 ISO，但彼此独立启动。

## 1. 启动链路

```
UEFI 固件 / BIOS
        │
        └── GRUB2（/boot/grub/grub.cfg，ISO 混合引导）
              │
              ├── 菜单 1/2： Linux 6.8.0-163-generic + initramfs
              │       │
              │       └── initramfs /init (busybox sh)
              │              1. devtmpfs/proc/sys 挂载
              │              2. insmod：overlay / isofs / xhci / usb-storage / uas
              │              3. 在 /dev/sr0、/dev/sd*、/dev/vd* 中寻找含
              │                 /apencore/filesystem.squashfs 的设备
              │              4. squashfs 只读挂到 /lower
              │              5. tmpfs + overlay 组成可写 /overlay/merged
              │              6. switch_root → /sbin/init
              │
              └── 菜单 3： ARK（/boot/apencore/ark.elf，Multiboot2）
```

### 1.1 initramfs

`scripts/mkinitramfs.sh` 生成一个很小的 initramfs：

- 静态 busybox（`/bin/busybox` + `sh/mount/umount/mkdir/switch_root/insmod/...` 符号链接）
- 6 个解压后的模块：`overlay.ko`、`isofs.ko`、`xhci-pci-renesas.ko`、
  `xhci-pci.ko`、`usb-storage.ko`、`uas.ko`
- 自写 `/init`（见脚本生成内容）

这个 Ubuntu 6.8 内核把 squashfs、loop、sr_mod、cdrom、ata_piix、ahci、
virtio_blk、virtio_scsi、sd_mod 等都编进了内核，因此 initramfs 无需带它们。
initramfs 为只读根加 tmpfs overlay，这是 live 系统的核心：所有写操作落在
RAM 中，重启恢复。

### 1.2 GRUB

`iso/boot/grub/grub.cfg`：

- 同时启用 `gfxterm`（framebuffer 菜单）与串口终端（115200 8N1）；菜单可在
  VGA/EFI 控制台与串口上交互，`terminal_input console serial` 同时接受两路输入。
- `gfxmode=1024x768x32`、`gfxpayload=1024x768x32`。
- 第 1 项正常 live，第 2 项 `nomodeset` 安全视频，第 3 项 ARK（Multiboot2），
  第 4 项重启。
- 字体来自 `grub-mkrescue` 使用的 `/usr/share/grub/unicode.pf2`，由
  `scripts/build-iso.sh` 复制进 `/boot/grub/fonts/`。

### 1.3 ISO 布局

```
/EFI/BOOT/...                    GRUB EFI 引导（由 grub-mkrescue 生成）
/boot/grub/grub.cfg
/boot/grub/fonts/unicode.pf2
/boot/apencore/vmlinuz           6.8.0-163-generic
/boot/apencore/initrd.img        ApenCore initramfs
/boot/apencore/ark.elf           ARK Multiboot2 ELF
/apencore/filesystem.squashfs    live root（zstd, 256K block）
/apencore/filesystem.size
```

`scripts/build-iso.sh` 用 `grub-mkrescue` 生成 BIOS+UEFI 双启动 ISO；卷标
`APENCORE_ISO`。

## 2. 用户态核心

### 2.1 apencore-init（PID 1）

源码：`init/apencore-init.c`，安装为 `/sbin/apencore-init`，`/sbin/init` 为
符号链接。它是 initramfs switch_root 后内核启动的第一个进程。

启动顺序：

1. 建立 `/proc`、`/sys`、devtmpfs `/dev`、devpts、`/dev/shm`、tmpfs `/run`、
   tmpfs `/tmp`；创建 `/run/apencore`、`/run/apencore/log`、`/run/dbus`、
   `/run/user/0`。
2. 从 `/etc/hostname` 读取主机名并 `sethostname()`。
3. 用 `finit_module` 插入 `/lib/modules/$(uname -r)/extra/apencore_core.ko`。
4. 扫描 `/etc/apencore/services/*.service`（按文件名排序）并解析：
   `Name`、`Description`、`Exec`、`Type=simple|oneshot`、`Restart=always|no`。
5. 建立 `/run/apencore/init.sock`（AF_UNIX，流式，0600）。
6. 按顺序启动服务；**oneshot 服务在启动阶段等待完成**（最长 30 秒），然后
   继续下一个；simple 服务异步启动。
7. 主循环：`poll(init.sock, 100ms)` + `waitpid(-1, WNOHANG)` 回收子进程 +
   定时器（服务自动重启、SIGTERM 后 3 秒 SIGKILL）。

子进程：`setsid()` 成为进程组组长、stdin `/dev/null`、stdout/stderr 追加到
`/run/apencore/log/<name>.log`、清空信号屏蔽/重置处理、设置 PATH/HOME/TERM/
LANG/DISPLAY、`exec /bin/sh -c <Exec>`。服务用 `exec` 前缀替换 shell，因此
PID 即真实程序（`agetty`、`xinit` 等除外，它们本来就是长期进程）。

控制协议（一行请求，一行或多行响应；首行 `OK` 或 `ERR <msg>`）：

| 请求 | 说明 |
|---|---|
| `LIST` | 每行 `SERVICE\t<name>\t<state>\t<pid>\t<restarts>\t<desc>` |
| `STATUS <name>` | `key=value`：state/pid/restarts/last_exit/last_start/type/restart/exec |
| `START <name>` / `STOP <name>` / `RESTART <name>` | 启停/重启 |
| `LOGS <name> [N]` | 日志尾部（最多 128 KiB，可截最后 N 行） |
| `SHUTDOWN poweroff|reboot` | 关闭所有服务、sync、`reboot(2)` |

### 2.2 服务清单

| 文件 | 类型 | 内容 |
|---|---|---|
| `00-udev.service` | oneshot | `/usr/lib/apencore/udev-start`：启动 `systemd-udevd`、`udevadm trigger --action=add`、`settle`（加载 bochs DRM、e1000、输入设备等） |
| `10-dbus.service` | simple | `dbus-daemon --system --nofork --nopidfile` |
| `20-apencored.service` | simple | ApenCore 配置/遥测守护进程 |
| `30-heartbeat.service` | simple | `apencore-heartbeat --interval-ms 500` |
| `40-x11.service` | simple | `/usr/lib/apencore/start-x11`：等 `/dev/dri/card0` 或 `/dev/fb0`，再 `xinit apencore-session -- :0 vt7 -nolisten tcp` |
| `50-network.service` | oneshot | `network-up`：`udevadm settle`、`lo up`、对每个非 lo 接口执行 `busybox udhcpc -s apencore/udhcpc.script` |
| `60-console.service` | simple | `agetty --autologin root --noclear tty1 linux` |
| `61-serial-getty.service` | simple | `agetty --autologin root --noclear 115200 ttyS0 vt100` |

`00-udev` 必须先于网络/X11 完成，因此是 oneshot 并放在最前；`50-network`
同为 oneshot，但位于 X11 之后，因此它最多只会推迟控制台 getty，不会挡住桌面。

### 2.3 apencored

源码：`daemon/apencored.c`，以 root 运行，控制 socket 为
`/run/apencore/ctl.sock`（0600）。协议同样是“一行请求 / `OK` 或 `ERR`”。

| 请求 | 说明 |
|---|---|
| `INFO` | 主机名、内核、uptime、MemTotal/MemAvailable、CPU 数、时区、日期、loadavg、进程数、模块/看门狗状态、心跳计数 |
| `HWINFO` | CPU 型号、核心数、内存、架构、内核、DMI vendor/product/BIOS |
| `SET_HOSTNAME <name>` | 校验 `[A-Za-z0-9.-]{1,63}`、写 `/etc/hostname`、`sethostname()` |
| `SET_TIMEZONE <zone>` | 路径穿越校验 + `/usr/share/zoneinfo` 存在性校验，重写 `/etc/localtime` 与 `/etc/timezone` |
| `SET_TIME <unix-epoch>` | `clock_settime(CLOCK_REALTIME)`，范围 2000–2100 |
| `NET_LIST` | 每个接口一行 `IF\tname\tstate\tmac\tipv4/prefix\trx\ttx` |
| `NET_DHCP <iface>` | `ip link set up` + `busybox udhcpc ... -s /usr/lib/apencore/udhcpc.script` |
| `NET_STATIC <iface> <cidr> [gw]` | `ip addr flush/add`、`ip link set up`、可选默认路由 |
| `WATCHDOG ARM <sec>|PING|DISARM|STATUS` | 通过 ioctl 操作 `apencore_core` |
| `MODULE_INFO` | `apencore_core` 完整遥测 |

`apencored` 单线程处理连接。命令中的接口名/IP 都做字符与存在性校验；外部命令
用 `fork`+`execvp` 执行（不经过 shell 拼接）。DHCP 通过 `udhcpc.script` 在
`bound/renew/deconfig` 时用 busybox ifconfig、iproute2 与 `/etc/resolv.conf`
生效地址/路由/DNS。

### 2.4 apencore_core（内核模块）

源码：`kernel/apencore_core/apencore_core.c`，ABI 头：`lib/apencore_ioctl.h`。

- misc 设备 `/dev/apencore`（0666），`/sys/kernel/apencore/`：
  `version`、`armed`、`timeout_ms`、`last_ping_ms`、`heartbeat_count`、
  `reboot_on_timeout`。
- ioctl：`APENCORE_IOC_GET_INFO`、`_PING`、`_ARM`、`_DISARM`
  （ARM/DISARM 需要 `CAP_SYS_ADMIN`）。
- 持有自旋锁的看门狗状态：`armed`、`last_ping_jiffies`、`timeout_jiffies`。
- `apencore-watchdog` kthread 每 250 ms 检查一次；若超时且
  `reboot_on_timeout=1`（默认），`pr_emerg` 后调用 `kernel_restart(NULL)`；
  若为 0，只记录错误并 disarm。**每次启动默认 disarmed**。
- `update_snapshot()` 在内核内遍历 `for_each_process()` 计数，并读取
  `si_meminfo()`、`num_online_cpus()`、`ktime_get_boottime_ns()`；不依赖
  `/proc` 轮询即可给 GUI/CLI 提供核心遥测。
- 模块参数：`timeout_default`（默认 30 s）、`reboot_on_timeout`（默认 true）。

`apencore-heartbeat` 每 500 ms 读取一次 `GET_INFO`，仅当 `state & 1` 时发
`PING`；它不会自行 arm，arm 只能由管理员通过 ctl/GUI/`/dev/apencore` 触发。
这使“谁有权启用看门狗”和“谁负责喂狗”职责分离。

### 2.5 桌面会话

```
/sbin/init
  └─ 40-x11 → /usr/lib/apencore/start-x11
       └─ xinit /usr/lib/apencore/apencore-session -- :0 vt7 -nolisten tcp
            └─ apencore-session:
               openbox --config-file /etc/apencore/openbox/rc.xml &
               exec /usr/bin/apencore-desktop
```

- Xorg 用 modesetting（bochs DRM 提供 `/dev/dri/card0`）驱动，1280×800 等
  可用分辨率由 DRM 决定；输入用 libinput/evdev。
- Openbox：`rc.xml` 定制了顶部 46 px 的 `<margins>` 给 DOCK panel 留空间，
  根菜单指向 `/etc/apencore/openbox/menu.xml`。
- `apencore-desktop` 三个窗口：
  - DESKTOP 类型全屏壁纸窗口（cairo 渐变、科技网格、星点与品牌文字）；
  - DOCK 类型顶部 panel：品牌按钮（打开启动器）、Files/Terminal/Monitor/
    Settings 快捷按钮、CPU/MEM 实时值（`/proc/stat` 差分、`/proc/meminfo`）、
    时钟、电源菜单（确认后向 init 发 `SHUTDOWN poweroff|reboot`）；
  - 启动器浮层：10 个应用瓦片（9 个工具 + Quick Guide 文档）。
  - `kill -USR1 $(pgrep -x apencore-deskto)` 可切换启动器（`SIGUSR1` 处理）。
- 样式：`/usr/share/apencore/apencore.css`（深空蓝 + 青/紫强调色），由
  `apencore_ui_init()` 以 `GTK_STYLE_PROVIDER_PRIORITY_USER` 加载，各应用
  继承；`/etc/gtk-3.0/settings.ini` 使用 Adwaita 深色与 Noto Sans CJK SC 字体。

### 2.6 应用与工具

所有 GTK 应用共享 `desktop/apencore_ui.c`（主题加载、headerbar、窗口默认值、
`g_spawn` 启动）。应用之间不直接链接彼此，只通过控制 socket 或文件系统交互，
因此可以单独替换/扩展。IPC 公共代码在 `lib/apencore_ipc.c`：连接、发送一行、
读取到 EOF、解析 `OK/ERR` 与 `key=value`。

桌面小工具与 CLI 的完整列表见 README。`apencore-ctl` 与 `apencored`/
`apencore-init` 共用同一协议，可脚本化；`apencore-monitor` 直接读 `/proc`
（不依赖 libgtop），`apencore-files` 基于 GIO，`apencore-terminal` 基于 VTE。

## 3. 权限与信任模型

这是单用户 live 原型：

- 桌面、GUI 工具与 root 控制台均以 root 身份运行；`/run/apencore/init.sock`
  与 `/run/apencore/ctl.sock` 为 0600，只有 root 进程可以控制服务/系统配置。
- 任何拿到 root 控制台或 root 桌面会话的人都拥有完全控制权。不要将此原型
  直接暴露给不可信用户或网络；看门狗 arm 也属于特权操作。
- 没有登录管理器、用户隔离、SELinux/AppArmor、代码签名或 Secure Boot。

这些是 Prototype 阶段的已知取舍，后续生产化需要加入：非 root 桌面用户 +
polkit 风格特权代理、只读/可验证启动、Secure Boot 签名、持久化存储与
安装器。

## 4. 可扩展点

- **新服务**：在 `/etc/apencore/services/` 增加 `.service` 文件，使用
  `apencore-ctl service start NAME` 即可；`apencore-services` GUI 会自动列出。
- **新桌面应用**：在 `desktop/apps/` 加一个 C 文件，链接 `apencore_ui` 与
  `libapencore`，在 `desktop/apencore-desktop.c` 的 `apps[]` 表里加瓦片，
  `make install` 后即可从启动器拉起。
- **新控制接口**：在 `apencored.c` 的 `process_request()` 加命令，CLI/GUI
  用同一行协议；二进制依赖变更时应同步 `lib/apencore_ioctl.h` 的 ABI 版本。
- **内核侧功能**：`apencore_core` 已有 misc 设备、sysfs 和 ioctl 框架，可扩
  展为更多工业遥测/看门狗源；ARK 的 `kernel.c` 提供 PMM/heap/中断/控制台
  基础，可继续加调度器、virtio、用户态等。
- **主题**：修改 `desktop/apencore.css` 后 `make install` 并重启会话。

## 5. ARK 与主系统的关系

ARK 与 Linux 主系统共享 GRUB 和 ISO，但不存在运行时依赖：ARK 从 GRUB
Multiboot2 直接进入 32 位保护模式 stub，自行切长模式、建页表、接管控制台。
它用于证明 ApenCore 具备独立内核能力，也是主系统核心结构（帧管理、堆、
中断、控制台）的“白盒参考实现”；GTK 桌面与工业小工具则运行在 Linux
内核之上的主系统中。ARK 的详细实现见 [ARK.md](ARK.md)。
