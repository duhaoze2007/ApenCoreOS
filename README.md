# ApenCoreOS 0.1.0 · Prototype

**面向工业设备的微型操作系统原型** / An industrial micro-OS prototype  
Target: **x86-64** · Boot: **BIOS + UEFI** · License: **GPL-3.0-or-later**

**Website:** [apencoreos.jackdu.cloud](https://apencoreos.jackdu.cloud) · **Release:** [v0.1.0](https://github.com/duhaoze2007/ApenCoreOS/releases/tag/v0.1.0)

**Developer & API docs:** [English](docs/api/README.md) · [简体中文](docs/api/README.zh-CN.md) · [Website API reference](https://apencoreos.jackdu.cloud/api/)

ApenCoreOS 是一个处于 **Prototype（原型）** 阶段的操作系统项目：用 C 编写自研的
PID 1 服务监管器、系统配置守护进程、内核心跳/遥测模块、GTK3 桌面外壳与一组
系统小工具，并打包成可直接启动的 x86-64 混合 ISO（BIOS 与 UEFI 都能启动）。

同一张 ISO 还有第二个菜单项 **ARK（ApenCore Research Kernel）**：一个从零编写的
x86-64 研究内核，用来验证 ApenCore 自己的引导、分页、物理页分配、内核堆、
中断/定时器与交互式监视器。

> 工程边界说明：主系统的底层硬件适配使用 **Linux 6.8.0-163-generic**（Ubuntu
> 24.04 LTS 内核包），ApenCore 的自研部分是 PID 1、服务监管、配置守护进程、
> 内核模块 `apencore_core`、initramfs、桌面与全部工具；ARK 是完全自研内核，
> 但只覆盖核心机制，不含 GTK、用户态或磁盘/网络驱动。两者不混称。

![ApenCoreOS desktop (BIOS)](docs/screenshots/desktop-bios.png)

## 系统截图

| 桌面（BIOS 启动） | 应用启动器 |
|---|---|
| ![Desktop](docs/screenshots/desktop-bios.png) | ![Launcher](docs/screenshots/launcher-bios.png) |
| **文件管理器** | **系统监视器** |
| ![Files](docs/screenshots/files.png) | ![Monitor](docs/screenshots/monitor.png) |
| **设置（控制面板）** | **画图** |
| ![Settings](docs/screenshots/settings.png) | ![Paint](docs/screenshots/paint.png) |
| **时钟 / 日历 / 秒表** | **服务监管器** |
| ![Clock](docs/screenshots/clock.png) | ![Services](docs/screenshots/services.png) |
| **终端** | **文本编辑器** |
| ![Terminal](docs/screenshots/terminal.png) | ![Editor](docs/screenshots/editor.png) |
| **计算器** | **UEFI 桌面** |
| ![Calculator](docs/screenshots/calc.png) | ![UEFI](docs/screenshots/desktop-uefi.png) |

研究内核 ARK（同一 ISO 的第三个 GRUB 菜单项）：

| ARK · BIOS | ARK · UEFI |
|---|---|
| ![ARK BIOS](docs/screenshots/ark-bios.png) | ![ARK UEFI](docs/screenshots/ark-uefi.png) |

## 主要特性

- **双固件启动**：GRUB2 混合 ISO，BIOS（El Torito）与 UEFI（EFI System
  Partition）使用同一个 ISO、同一套内核与 initramfs。
- **自研 initramfs 与 PID 1**：精简 busybox initramfs 负责找到 ISO 上的
  `filesystem.squashfs`、以 overlayfs + tmpfs 组成可写根，然后交给
  `apencore-init`（C）。根文件系统完全在内存中，重启即恢复原状。
- **服务监管**：`apencore-init` 读取 `/etc/apencore/services/*.service`，
  支持 `simple`/`oneshot`、自动重启、SIGTERM→SIGKILL 超时、日志、启停与重启。
- **配置守护进程**：`apencored` 通过 `/run/apencore/ctl.sock` 提供主机名、
  时区、系统时钟、网络（DHCP/静态 IPv4）、硬件清单和看门狗控制。
- **内核心跳/遥测模块**：`apencore_core.ko` 提供 `/dev/apencore` 与
  `/sys/kernel/apencore/`；可显式 arm 一个心跳看门狗，超时由内核重启机器。
- **GTK3 桌面**：Xorg + Openbox + 自研 `apencore-desktop` 外壳（壁纸、顶部
  panel、应用启动器、时钟、CPU/内存读数、电源菜单）。
- **9 个自研 GTK3 小工具**：文件、终端、系统监视器、设置、文本编辑器、
  计算器、画图、时钟、服务监管器；全部是自写 C 代码，没有引入 Windows 二进制。
- **命令行管理**：`apencore-ctl` 提供与 GUI 同一套控制能力；`apencore-heartbeat`
  是看门狗的用户态心跳伴侣。
- **ARK 研究内核**：自研 Multiboot2 引导、4 级页表、2 MiB 大页、物理页位图
  分配器、first-fit/合并内核堆、GDT/IDT、8259A PIC、PIT 100 Hz、PS/2 键盘、
  COM1 串口、framebuffer 控制台与 shell；`test` 命令可做 PMM/堆/定时器自检。
- **可扩展**：服务、主题、CSS 与完整应用源码都在 ISO 内（`/usr/src/apencoreos`）。

## 快速启动

下载/获取 ISO 后：

```bash
# 校验
sha256sum -c SHA256SUMS

# BIOS
qemu-system-x86_64 -m 2048 -smp 2 -cdrom apencoreos-0.1.0-x86_64.iso \
  -boot d -vga std -nic user,model=e1000

# UEFI（需要 OVMF）
qemu-system-x86_64 -m 2048 -smp 2 -cdrom apencoreos-0.1.0-x86_64.iso \
  -boot d -vga std -nic user,model=e1000 -bios /usr/share/ovmf/OVMF.fd
```

或者使用脚本：`scripts/run-qemu.sh bios|uefi`。

- GRUB 菜单默认 8 秒后进入 Linux 实时系统；第三项是 ARK；第四项可重启。
- 桌面自动启动在 **VT7**（Xorg + Openbox + `apencore-desktop`）。
- 控制台自动以 root 登录：`tty1` 与序列口 `ttyS0`（115200 8N1）。
- 系统是只读 squashfs + 内存 overlay，设置重启后恢复默认。
- 内存建议 ≥ 1.5 GiB；ARK 菜单项在 1 GiB 下也可运行。

### 交付物校验（SHA-256）

```text
4520e2d6a3e61725d305e879d85a49bffba4588098a28e850c9ac6ff89f1f736  apencoreos-0.1.0-x86_64.iso
```

ISO 大小约 553 MiB。仓库里提交了 `SHA256SUMS`；ISO 本体作为 Release 资产发布
（GitHub 单文件限制 100 MiB，因此不直接进入 Git 历史）。下载后执行
`sha256sum -c SHA256SUMS` 即可验证。

## 桌面与小工具

| 工具 | 实现要点 |
|---|---|
| `apencore-desktop` | 壁纸窗口（cairo 渐变/网格/星点）、顶部 DOCK panel、启动器、时钟、CPU/内存读数、电源菜单；`SIGUSR1` 可切换启动器 |
| `apencore-files` | GIO 文件浏览器：历史/上一级/位置栏、新建文件夹、重命名、删除、用编辑器打开文本文件或执行文件 |
| `apencore-terminal` | VTE 终端，启动 bash 登录 shell |
| `apencore-monitor` | `/proc` 进程表、CPU/内存、CPU 历史曲线、End Task / Force Kill、核心模块遥测 |
| `apencore-settings` | Hostname、时区、时钟、DHCP/静态 IPv4、看门狗、硬件信息 |
| `apencore-editor` | UTF-8 记事本式编辑器（新建/打开/保存/另存为，行列与字符统计） |
| `apencore-calc` | 四则/百分比计算器，支持键盘 |
| `apencore-paint` | 画笔、颜色、笔刷尺寸、打开图片、保存 PNG、清空画布 |
| `apencore-clock` | 指针+数字时钟、日历、秒表 |
| `apencore-services` | 服务列表、启停/重启、状态、日志查看（对接 `apencore-init`） |

`apencore-ctl`（命令行控制面板）：

```text
apencore-ctl info                        系统概览
apencore-ctl health                      init + daemon + core module 检查
apencore-ctl hw                          CPU / 固件 / DMI 清单
apencore-ctl service list               服务状态
apencore-ctl service logs 40-x11 100    最近 100 行服务日志
apencore-ctl service start|stop|restart NAME
apencore-ctl hostname [NAME]             查看/设置主机名
apencore-ctl timezone [ZONE]             查看/设置时区
apencore-ctl time [UNIX_EPOCH]           查看/设置时钟
apencore-ctl net list                   接口列表
apencore-ctl net dhcp IFACE              请求 DHCP（自动写入 IP/路由/DNS）
apencore-ctl net static IFACE CIDR [GW]  静态 IPv4
apencore-ctl watchdog status|arm SEC|ping|disarm
apencore-ctl module                     核心模块遥测（ABI、心跳计数等）
apencore-ctl poweroff | reboot
```

## 架构一览

```text
                         ┌──────────────────────────────┐
                         │        GRUB2 (BIOS/UEFI)     │
                         └──────────┬───────────┬───────┘
                                    │           │
                        Linux 6.8 + initramfs   └─────────► ARK (Multiboot2)
                                    │                         /boot/apencore/ark.elf
                        squashfs + overlayfs root
                                    │
                    ┌───────────────┴────────────────┐
                    │        apencore-init (PID 1)   │
                    │  services / logs / init.sock   │
                    └───┬──────────┬──────────┬──────┘
                        │          │          │
              00-udev───┘  20-apencored  40-x11 ──► Xorg + Openbox + apencore-desktop
                               │                    │
                         apencored (root)      GTK3 utilities
                         ctl.sock
                               │
                     apencore_core.ko  ◄── 30-heartbeat // apencore-ctl
                     /dev/apencore, /sys/kernel/apencore
```

详见 [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)。

### 服务文件

```ini
[Service]
Name=Graphical Session
Description=X11 + Openbox + ApenCore desktop shell
Exec=exec /usr/lib/apencore/start-x11
Type=simple
Restart=always
```

按文件名字典序启动；`oneshot` 服务在启动阶段完成后继续下一个（阻塞上限 30 秒）；
`simple` 服务持续监管。启动日志在 `/run/apencore/init.log` 与
`/run/apencore/log/<name>.log`。

### 看门狗

`apencore_core` 模块默认 **disarmed**。显式执行
`apencore-ctl watchdog arm 30` 后，`30-heartbeat` 每 500 ms PING 一次；
若心跳消失超过 30 秒，内核打印 `apencore: heartbeat watchdog expired` 并调用
`kernel_restart()`。已在 QEMU 中实测超时重启（见 `docs/logs/watchdog-timeout.log`）。

## ARK 研究内核

`ARK`（ApenCore Research Kernel，源码 `kernel/ark/`）是同一 ISO 上的
从零实现 x86-64 内核，GRUB Multiboot2 引导，BIOS/UEFI 均实测可启动并显示
1024×768 framebuffer 控制台。

- 32→64 位切长模式，自建 4 级页表，identity-map 前 4 GiB（2 MiB 大页）。
- 根据 Multiboot2 内存图建立帧分配器（位图），保留内核/低端内存/多引导信息/
  framebuffer。
- 512 KiB 内核堆：first-fit 分配、块分裂、与后继块合并；`heap`/`heaptest`。
- GDT/IDT、8259A PIC 重映射、PIT 100 Hz、PS/2 键盘 IRQ1、COM1 串口轮询。
- framebuffer 文本控制台（公有领域 8×8 字体放大 2×）与 VGA 文本回退。
- shell：`help`、`sysinfo`、`mem`、`heap`、`heaptest`、`ticks`、`echo`、`clear`、
  `test`、`reboot`、`halt`、`version`。`test` 实测 PMM/堆/定时器全部 PASS。

详见 [docs/ARK.md](docs/ARK.md)。

## 验证结果

| 项目 | 结果 |
|---|---|
| BIOS 启动（SeaBIOS + GRUB） | 通过；initramfs → overlayfs → `apencore-init` → Xorg/桌面 |
| UEFI 启动（OVMF + GRUB） | 通过；`/sys/firmware/efi` 存在；桌面正常 |
| BIOS/UEFI 系统冒烟测试 | **22/22 PASS**（各一次） |
| 网络 | QEMU e1000 + `udhcpc` 自动取得 10.0.2.15/24、默认路由、DNS |
| 看门狗超时 | 停止 heartbeat 后 arm 5 秒，内核 5 秒后重启，GRUB 重新启动成功 |
| ARK（BIOS） | framebuffer 1024×768；`test`：PMM/heap/timer ALL PASS |
| ARK（UEFI） | 同上，`ALL PASS` |
| 所有 GTK 小工具 | 逐个启动验证通过（smoke test 中检查进程存活并截图） |

原始证据见：

- [BIOS 启动日志](docs/logs/boot-bios.log) · [UEFI 启动日志](docs/logs/boot-uefi.log)
- [BIOS 冒烟结果](docs/logs/smoke-bios.log) · [UEFI 冒烟结果](docs/logs/smoke-uefi.log)
- [看门狗超时日志](docs/logs/watchdog-timeout.log)
- [ARK BIOS](docs/logs/ark-bios.log) · [ARK UEFI](docs/logs/ark-uefi.log)

测试方法、QEMU 配置与已知限制记录在 [docs/TESTING.md](docs/TESTING.md)。

## 源码结构

```text
init/                 apencore-init (PID 1)、apencore-ctl、apencore-heartbeat
daemon/               apencored 配置/遥测守护进程
kernel/apencore_core/ apencore_core.ko（/dev/apencore、sysfs、心跳看门狗）
kernel/ark/           ARK：boot.S、isr.S、kernel.c、linker.ld、公有领域字体
desktop/              apencore.css、apencore_ui.c、桌面外壳
desktop/apps/         9 个 GTK3 小工具
lib/                  IPC 行协议、ioctl ABI 头
config/               服务定义、Openbox 配置、GTK 设置、rootfs 配置文件
scripts/              apencore-session/start-x11/udev-start/network-up/udhcpc.script
                      build-rootfs.sh、build-iso.sh、build-all.sh、run-qemu.sh
iso/boot/grub/        GRUB 配置（BIOS+UEFI、serial、gfxterm、ARK 菜单）
tests/smoke.sh        系统内 22 项冒烟测试
docs/                 架构、构建、测试、ARK 文档、日志、截图
```

## 构建

完整步骤与依赖见 [docs/BUILD.md](docs/BUILD.md)。最小流程（Ubuntu 24.04 主机，root）：

```bash
sudo scripts/build-rootfs.sh /srv/apencore/rootfs   # debootstrap + 安装 + 编译
sudo scripts/build-iso.sh /srv/apencore/rootfs . dist/apencoreos-0.1.0-x86_64.iso
```

ISO 构建需要：`debootstrap rsync zstd squashfs-tools xorriso grub-pc-bin
grub-efi-amd64-bin mtools dosfstools busybox-static`（主机侧），以及 `QEMU`/`OVMF`
用于测试。主系统是 `noble` + `6.8.0-163-generic`（2026-12 构建时的 noble-updates
内核）；可通过 `KERNEL_VERSION` 覆盖。

## 已知限制（Prototype 阶段）

- 没有安装器、持久化存储或磁盘分区管理；每次重启回到初始 live 状态。
- 没有 Secure Boot 签名；UEFI 测试在 OVMF（未启用 Secure Boot）下完成。
- 控制 socket（`/run/apencore/*.sock`）为 root-only；桌面和工具均以 root 运行。
- 界面为英文；系统日志/更多工具为英文（README 与文档为中文）。
- 主系统使用 Linux 6.8 LTS 作为硬件适配层，并非从零重写 Linux 内核；
  从零内核是 ARK 研究内核，但 ARK 不含用户态/GTK/磁盘/网络驱动。
- ARK 是单核、无调度器、无用户态的原型内核。
- 网络只有接口、DHCP、静态 IPv4；没有 NetworkManager、防火墙或 Wi-Fi。
- 主系统没有 systemd；因此不兼容依赖 systemd 的软件包服务脚本。

## 许可

- 项目代码：**GNU General Public License v3.0 or later**（见 [LICENSE](LICENSE)；
  各文件带 SPDX 头 `GPL-3.0-or-later`）。
- `kernel/ark/font8x8_basic.h`：公有领域 8×8 字体（Daniel Hepper / Marcel
  Sondaar，见文件内声明）。
- ISO 内的 Ubuntu 24.04 软件包保留各自原有许可证；本项目只对自研部分授予
  GPL-3.0-or-later。

## English summary

ApenCoreOS is a prototype micro-OS for industrial devices. It boots on both
BIOS and UEFI from a single hybrid ISO, runs a custom PID 1 (`apencore-init`)
with a service supervisor, a root configuration daemon (`apencored`), a kernel
module (`apencore_core`) with telemetry and a heartbeat watchdog, and a GTK3
desktop shell plus nine self-written utilities. The same ISO also carries **ARK
(ApenCore Research Kernel)**, a small from-scratch x86-64 Multiboot2 kernel
with its own paging, physical page allocator, heap, IDT/PIC/PIT, keyboard,
serial and framebuffer monitor. On the prototype live system, Linux 6.8 LTS
provides hardware support; all ApenCore components listed above are original
C code under GPL-3.0-or-later.
