# 构建 ApenCoreOS 0.1.0 ISO

本项目在 **Ubuntu 24.04 (noble) x86-64** 上验证构建。目标机的内核版本必须与
模块构建头文件一致（本版：`6.8.0-163-generic`，来自 2026-12 的 noble-updates）。
如果你在别的日期构建，请先检查 `apt-cache policy linux-image-generic`，再设置
`KERNEL_VERSION`。

## 1. 构建宿主依赖（root）

```bash
sudo apt-get install -y \
  debootstrap rsync zstd squashfs-tools xorriso grub-pc-bin grub-efi-amd64-bin \
  grub-common mtools dosfstools cpio gzip build-essential \
  qemu-system-x86 qemu-utils ovmf
```

（`qemu-*` 与 `ovmf` 只在测试时需要；`grub-pc-bin` 用于 BIOS El Torito，
`grub-efi-amd64-bin` 用于 UEFI 引导。）

## 2. 一键构建

```bash
sudo scripts/build-all.sh
# 默认 rootfs: /srv/apencore/rootfs
# 默认输出:    ./dist/apencoreos-0.1.0-x86_64.iso (+ .sha256)
```

可用环境变量覆盖：`ROOTFS`、`OUT`、`KERNEL_VERSION`。`build-all.sh` 依次调用：

1. `scripts/build-rootfs.sh` — debootstrap noble、安装运行/构建依赖、编译并安装
   ApenCore 用户态、构建 `apencore_core.ko`、构建 ARK、复制配置与服务、清理缓存。
2. `make -C kernel/ark`（在宿主上再确认 ARK 产物）。
3. `scripts/build-iso.sh` — 生成 initramfs、mksquashfs、grub-mkrescue 混合 ISO，
   并写 `.sha256`。

## 3. 手动构建步骤

如果不想用脚本，等价流程如下（`R=/srv/apencore/rootfs`，`S=$PWD`）：

```bash
# 1. rootfs
sudo debootstrap --variant=minbase --arch=amd64 noble "$R" \
     http://archive.ubuntu.com/ubuntu
sudo mount --bind /dev "$R/dev"; sudo mount --bind /proc "$R/proc"; \
sudo mount --bind /sys "$R/sys"
sudo cp /etc/resolv.conf "$R/etc/resolv.conf"
# 写 sources.list（noble / noble-updates / noble-security + universe）
sudo chroot "$R" apt-get update
sudo chroot "$R" apt-get install -y --no-install-recommends \
  ca-certificates locales tzdata sudo kmod udev systemd-standalone-sysusers \
  dbus dbus-x11 dbus-bin dbus-daemon dbus-system-bus-common dbus-session-bus-common \
  busybox-static iproute2 iputils-ping procps pciutils usbutils file less nano \
  xdg-utils shared-mime-info \
  linux-image-6.8.0-163-generic linux-headers-6.8.0-163-generic \
  linux-modules-extra-6.8.0-163-generic \
  xserver-xorg-core xserver-xorg-input-libinput xserver-xorg-input-evdev \
  xserver-xorg-video-vesa xserver-xorg-video-fbdev xinit xauth \
  x11-xserver-utils x11-utils openbox adwaita-icon-theme librsvg2-common \
  fonts-dejavu-core fonts-noto-cjk \
  libgtk-3-0 libgtk-3-bin libvte-2.91-0 \
  build-essential pkg-config libgtk-3-dev libvte-2.91-dev

# 2. 用户态（在 chroot 里）
sudo rsync -a --delete --exclude .git --exclude build --exclude stage "$S/" \
     "$R/usr/src/apencoreos/"
sudo chroot "$R" make -C /usr/src/apencoreos -j4
sudo chroot "$R" make -C /usr/src/apencoreos install DESTDIR=/

# 3. 内核模块（在 chroot 里）
sudo chroot "$R" make -C /usr/src/apencoreos/kernel/apencore_core \
     KDIR=/lib/modules/6.8.0-163-generic/build
sudo install -D -m 644 \
     "$R/usr/src/apencoreos/kernel/apencore_core/apencore_core.ko" \
     "$R/lib/modules/6.8.0-163-generic/extra/apencore_core.ko"
sudo chroot "$R" depmod -a 6.8.0-163-generic

# 4. ARK
sudo chroot "$R" make -C /usr/src/apencoreos/kernel/ark -j4
sudo install -D -m 644 "$R/usr/src/apencoreos/kernel/ark/ark.elf" \
     "$R/boot/apencore/ark.elf"

# 5. 配置与服务
sudo install -m 644 config/services/*.service "$R/etc/apencore/services/"
sudo install -m 644 config/openbox/rc.xml config/openbox/menu.xml \
     "$R/etc/apencore/openbox/"
sudo install -m 755 scripts/{apencore-session,start-x11,network-up,udev-start,udhcpc.script} \
     "$R/usr/lib/apencore/"
sudo install -m 644 desktop/apencore.css "$R/usr/share/apencore/apencore.css"
sudo install -m 644 docs/QUICKSTART.md "$R/usr/share/apencore/QUICKSTART.md"
sudo install -D -m 755 tests/smoke.sh "$R/usr/share/apencore/tests/smoke.sh"
# identity/locale/theme 文件：见 scripts/build-rootfs.sh 第 5 节

# 6. 清理与卸载
sudo chroot "$R" apt-get clean
sudo rm -rf "$R/var/lib/apt/lists/"* "$R/usr/src/apencoreos/build" "$R/run/"*
sudo umount "$R/dev" "$R/proc" "$R/sys"

# 7. ISO
sudo scripts/build-iso.sh "$R" "$S" dist/apencoreos-0.1.0-x86_64.iso
```

> `scripts/build-rootfs.sh` 是权威版本；上面的手动步骤省略了 locale、hostname、
> `/etc/os-release`、GTK 设置等文件复制，请以脚本为准。

## 4. 组件构建

### 4.1 用户态（C）

顶层 `Makefile`：

```bash
make -j$(nproc)          # 生成 build/ 下 13 个二进制
make install DESTDIR=/   # 安装到 /sbin、/usr/bin、/usr/lib/apencore、/usr/share/apencore
make ark                 # 构建 ARK
make module              # 用当前运行内核头文件构建 apencore_core.ko
```

依赖：`gcc`、`make`、`pkg-config`、`gtk+-3.0`、`vte-2.91`。应用大量使用
GTK3 的 C API；没有 C++ 运行时依赖。

### 4.2 内核模块

`kernel/apencore_core/Makefile` 是标准 kbuild 外部模块：

```bash
make -C kernel/apencore_core KDIR=/lib/modules/6.8.0-163-generic/build
```

必须使用**目标内核的完整头文件**（`linux-headers-6.8.0-163-generic`），不能使用
宿主当前内核头文件去构建另一个版本的内核模块。模块未签名；在禁用 Secure Boot
的 UEFI/BIOS 下加载。

### 4.3 ARK

`kernel/ark/Makefile` 使用 `gcc -ffreestanding` 编译，不链接 libc，仅链接
libgcc 以提供必要的 64 位除法助手。产物是 75 KiB 左右的 ELF64 Multiboot2
镜像，入口 `_start`，链接地址 `0x100000`。详见 [ARK.md](ARK.md)。

### 4.4 initramfs

`scripts/mkinitramfs.sh ROOTFS OUTPUT [KVER]`：

- 从 rootfs 复制静态 `/bin/busybox`。
- 从 `/lib/modules/$KVER/kernel` 解压 6 个非内建模块（overlay/isofs/xhci/usb-storage/uas）。
- 写入自写 `/init`（见脚本）。
- `cpio --null -o --format=newc | gzip -9`。

## 5. 依赖包与版本说明

- 主系统的 Linux 内核包：`linux-image-6.8.0-163-generic`、
  `linux-headers-6.8.0-163-generic`、`linux-modules-extra-6.8.0-163-generic`。
  必须安装 `-extra`，因为 QEMU `stdvga` 的 `bochs.ko` 与部分网卡驱动位于
  `linux-modules-extra`；否则 Xorg 会退回 VESA、没有 bochs DRM。
- `systemd-standalone-sysusers` 用于满足 `udev` 的 sysusers 依赖，避免引入
  完整 systemd；主系统不运行 systemd。
- 构建过程中会安装 `build-essential`、`libgtk-3-dev`、`libvte-2.91-dev` 到
  live rootfs，以便用户/开发者能在 ISO 内直接编译扩展（源码在
  `/usr/src/apencoreos`）。
- ISO 中的 Ubuntu 包许可证仍归各自上游；ApenCore 原创部分为
  GPL-3.0-or-later（见 `LICENSE`）。

## 6. 构建结果与校验

```text
输出: dist/apencoreos-0.1.0-x86_64.iso   (~553 MiB)
sha256: 4520e2d6a3e61725d305e879d85a49bffba4588098a28e850c9ac6ff89f1f736
```

`build-iso.sh` 写 `dist/*.iso.sha256`；仓库根 `SHA256SUMS` 记录同一条目。
校验：

```bash
sha256sum -c SHA256SUMS
# 或
sha256sum apencoreos-0.1.0-x86_64.iso
```

因为 GitHub 限制单个 Git 对象 100 MiB，ISO 本身应作为 Release asset 上传，
不进入 Git 历史。

## 7. 构建与 QEMU 测试环境（本次）

- 构建机：Ubuntu 24.04.5，4 vCPU，7.5 GiB RAM，无 KVM（QEMU 使用 TCG）。
- QEMU 8.2.2；OVMF 来自 Ubuntu `ovmf` 包的 `/usr/share/ovmf/OVMF.fd`。
- 无 KVM 时启动较慢（约 20–30 秒到桌面）；有 KVM 时可用
  `scripts/run-qemu.sh` 自动加 `-enable-kvm`。
- 详细测试矩阵见 [TESTING.md](TESTING.md)。
