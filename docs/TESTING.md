# 测试与验证记录（ApenCoreOS 0.1.0 Prototype）

测试日期：2026-12-29。被测镜像：

```text
apencoreos-0.1.0-x86_64.iso
size:   553 MiB
sha256: 4520e2d6a3e61725d305e879d85a49bffba4588098a28e850c9ac6ff89f1f736
```

## 1. 环境

- 构建与测试主机：Ubuntu 24.04.5，4 vCPU / 7.5 GiB RAM，**无 KVM**。
- QEMU 8.2.2，`-accel tcg,thread=multi`，`-vga std`，`-nic user,model=e1000`。
- UEFI：`-bios /usr/share/ovmf/OVMF.fd`（未启用 Secure Boot）。
- Linux 主系统：`-m 2048 -smp 2`；ARK：`-m 1024 -smp 1`。
- 串口日志：QEMU `-chardev socket,...,logfile=serial.log -serial chardev:ser`，
  并配合 `-monitor unix:...` 做 `screendump` 截图。GRUB 菜单同时输出到
  gfxterm 与串口（115200 8N1）；测试中通过串口输入方向键 + 回车选择 ARK。

## 2. 结果总览

| # | 测试 | BIOS | UEFI | 证据 |
|---|---|---|---|---|
| 1 | GRUB 菜单显示、默认项自动启动 | PASS | PASS | `docs/logs/boot-*.log` |
| 2 | initramfs 找到 live root 并 switch_root | PASS | PASS | `boot-bios.log` / `boot-uefi.log` 中 `ApenCoreOS initramfs: live root on /dev/sr0` |
| 3 | `apencore-init` PID 1 启动全部 8 个服务 | PASS | PASS | 启动日志（00-udev → … → 61-serial-getty） |
| 4 | `apencore_core.ko` 自动加载 | PASS | PASS | `loaded apencore_core.ko (kernel 6.8.0-163-generic)` |
| 5 | udev coldplug → bochs DRM / e1000 | PASS | PASS | `/dev/dri/card0`、`/dev/fb0`、`ens3` |
| 6 | Xorg + Openbox + `apencore-desktop` | PASS | PASS | 截图、`_NET_CLIENT_LIST`、`xdpyinfo`（1280×800） |
| 7 | 系统内 smoke test | **22/22 PASS** | **22/22 PASS** | `docs/logs/smoke-*.log` |
| 8 | 网络 DHCP（QEMU user net） | PASS（10.0.2.15/24） | PASS（同左） | `apencore-ctl net list`、`/etc/resolv.conf` |
| 9 | 看门狗超时由内核重启 | PASS | 未重复（同一内核路径） | `docs/logs/watchdog-timeout.log` |
| 10 | ARK 启动 + framebuffer + `test` | PASS（1024×768） | PASS（1024×768） | `docs/logs/ark-*.log`、截图 |
| 11 | 9 个 GTK 小工具启动 | PASS | PASS（smoke） | smoke test 的 `GUI launch` 行、截图 |

未覆盖：真实硬件、USB 介质启动、Secure Boot、音频、Wi-Fi、持久化、多显示器、
非 x86-64 架构、ARM/RISC-V。这些不属于 0.1.0 原型范围。

## 3. 系统内 smoke test

安装位置：`/usr/share/apencore/tests/smoke.sh`；源码 `tests/smoke.sh`。

```sh
sh /usr/share/apencore/tests/smoke.sh
```

检查项（22 项）：

- `apencore-init` + `apencored` + `apencore_core` 健康检查；
- `apencore-ctl info` 包含 `Core module … loaded`；
- `/dev/apencore` 存在，`/sys/kernel/apencore/version` = `0.1.0`，
  `heartbeat_count` 存在；
- `40-x11` 服务 running；服务日志可读；
- 硬件清单（`hw`）可读；网络接口列表包含以太网接口；
- 主机名写入/读回（`smoke-test`）并恢复；
- 时区写入/读回（`Asia/Shanghai`）并恢复；
- 看门狗 arm 10 s → 2 秒后 `armed=1` → PING → disarm → `armed=0`；
- `DISPLAY=:0 xdpyinfo` 有 dimensions；
- 9 个 GTK 应用逐一启动、3 秒后进程仍存活、再正常终止。

BIOS 与 UEFI 各跑一次，结果均为：

```text
ApenCoreOS smoke test: 22 passed, 0 failed
```

完整输出见 `docs/logs/smoke-bios.log` 与 `docs/logs/smoke-uefi.log`。
UEFI 运行时额外确认 `test -d /sys/firmware/efi` 成功（`EFI_BOOT_OK`）。

## 4. QEMU 手工复现

```bash
# BIOS
qemu-system-x86_64 -m 2048 -smp 2 -accel tcg,thread=multi \
  -cdrom apencoreos-0.1.0-x86_64.iso -boot d -vga std -nic user,model=e1000

# UEFI
qemu-system-x86_64 -m 2048 -smp 2 -accel tcg,thread=multi \
  -bios /usr/share/ovmf/OVMF.fd \
  -cdrom apencoreos-0.1.0-x86_64.iso -boot d -vga std -nic user,model=e1000
```

也可以用 `scripts/run-qemu.sh bios|uefi`（有 KVM 时自动 `-enable-kvm`）。

串口自动化（QEMU）：

```bash
qemu-system-x86_64 ... -display none \
  -chardev socket,id=ser,path=/tmp/apencore-serial.sock,server=on,wait=off \
  -serial chardev:ser \
  -monitor unix:/tmp/apencore-mon.sock,server=on,wait=off
```

系统启动后串口是 root 自动登录 shell；`apencore-ctl` 等命令可直接运行。
需要截图时向 monitor socket 发送 `screendump /tmp/screen.ppm`。

## 5. 看门狗超时测试（实测）

步骤（在 live 系统的串口 root shell 中）：

```sh
apencore-ctl service stop 30-heartbeat
apencore-ctl watchdog arm 5
# 不再发送 heartbeat，等待 5 秒
```

观测到的串口：

```text
[apencore-init 07:48:23] stopping 30-heartbeat (pid 144) -> SIGTERM
[apencore-init 07:48:23] 30-heartbeat stopped (status 0)
armed=1
timeout_sec=5
[   63.370215] apencore: heartbeat watchdog expired, restarting machine
[   63.683103] reboot: Restarting system
... GRUB 菜单 ...
[apencore-init 07:48:59] ApenCoreOS init starting (PID 1)
```

即：停止心跳服务后 arm 5 秒，内核模块在 5 秒后触发 `kernel_restart()`；
GRUB 重新出现并自动启动新系统。完整摘录：`docs/logs/watchdog-timeout.log`。
重启后看门狗恢复默认 disarmed（模块重新加载）。

## 6. ARK 测试

GRUB 菜单第三项 **ApenCore Research Kernel (ARK)**。可以使用串口菜单：

```text
↓ ↓ Enter
```

（GRUB 同时把菜单输出到串口；本测试在 QEMU 中通过串口发送 ANSI 方向键完成选择。）

启动后串口出现：

```text
ApenCore Research Kernel (ARK) 0.1.0
...
Display    : 1024x768 framebuffer, 32 bpp
Memory     : 1023 MiB usable, 1022 MiB free after reservations
...
ark>
```

运行 `test`：

```text
test pmm  : PASS (frames 0x1b4000, 0x1b5000)
heaptest: PASS
test timer: PASS (1392 -> 1422 ticks)
ARK self-test: ALL PASS
```

BIOS 与 UEFI 下均得到 `ALL PASS`，详见 `docs/logs/ark-bios.log` 与
`docs/logs/ark-uefi.log`。截图：`docs/screenshots/ark-bios.png`、
`docs/screenshots/ark-uefi.png`。

说明：ARK 的 `mem` 命令会分配一个真实物理页、写入测试值、读回并释放；
`test` 还会分配两个不同物理页并验证可写；`heaptest` 分配 32/300/2048 字节、
写入、校验并释放；定时器测试用 `hlt` 等 30 个 tick（100 Hz 下 0.3 秒）。

## 7. 网络验证

QEMU `-nic user,model=e1000`、`50-network` 服务在启动阶段执行
`busybox udhcpc -i ens3 -q -n -t 4 -T 2 -s /usr/lib/apencore/udhcpc.script`。
串口实测：

```text
udhcpc: lease of 10.0.2.15 obtained from 10.0.2.2, lease time 86400
$ ip -4 addr show ens3
    inet 10.0.2.15/24 brd 10.0.2.255 scope global ens3
$ cat /etc/resolv.conf
nameserver 10.0.2.3
$ ping -c 1 -W 2 10.0.2.2
1 packets transmitted, 1 received, 0% packet loss
```

`apencore-ctl net list` 输出：

```text
IFACE      STATE MAC                 IP/PREFIX          RX           TX
lo         up    00:00:00:00:00:00   127.0.0.1/8        0            0
ens3       up    52:54:00:12:34:56   10.0.2.15/24       1180         1040
```

## 8. 图形界面检查

逐项截图（1280×800）已保存到 `docs/screenshots/`：桌面、启动器、Files、
Monitor、Settings、Paint、Clock、Services、Terminal、Editor、Calculator、
UEFI 桌面与 ARK。`xwininfo` 确认桌面窗口为 1280×800、panel 为 1280×44、
应用窗口在顶部 46 px margin 之下，`xdpyinfo` 确认 X server 为 1280×800。
所有 GTK 应用由 smoke test 启动验证，并额外人工截图确认布局。

CSS 解析警告在开发过程中出现并被修复（例如无效的 `text-align` 属性）；
最终构建的 `50-x11` 日志中桌面不再报 CSS 错误，仅有可忽略的 AT-SPI 总线
提示（会话已设置 `NO_AT_BRIDGE=1` 以抑制它）。

## 9. 已知问题与限制

见 README「已知限制」与 BUILD.md。这里补充测试层面：

- 全部测试在 QEMU TCG（无 KVM）下完成；真实硬件和 GPU 组合未验证。
- 没有为 Secure Boot 签名；在开启 Secure Boot 的 UEFI 机器上需要关闭它。
- ISO 的 BIOS/UEFI 引导依赖 GRUB2；没有实现自研 bootloader。
- ARK 仅支持 Multiboot2 的 RGB framebuffer；如果引导器不给 framebuffer，
  会退回 VGA 文本（BIOS 下可见；UEFI 下应使用 gfxpayload/gfxterm，本项目
  GRUB 配置已确保提供）。
- 文件管理器删除非空目录会失败（原型只做单层删除），以免误删系统；可在终端
  里 `rm -rf`。
- 没有保存桌面会话/设置到持久存储；每次启动重置为默认配置。
- `/etc/hostname`、`/etc/timezone` 等修改写在内存 overlay 中，重启丢失；
  这符合 live 原型的预期。
- 看门狗 arm 状态不会持久化；重启后默认 disarmed。
