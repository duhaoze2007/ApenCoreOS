# ApenCore Research Kernel (ARK) 0.1.0

ARK 是 ApenCoreOS ISO 上第三个 GRUB 菜单项对应的**从零编写的 x86-64 内核**。
它不是 Linux，也不运行 GTK/用户态程序。目标是给 ApenCore 的核心机制一个
可审计、可自测的最小实现：引导、长模式、分页、物理页管理、堆、中断、定时、
输入/输出控制台和一个 shell。

源码：`kernel/ark/`。二进制：`/boot/apencore/ark.elf`（约 75 KiB），
BIOS 与 UEFI 均通过 GRUB2 的 Multiboot2 协议启动。

## 1. 启动流程

`boot.S` 中的 Multiboot2 header 位于镜像开头，包含：

- magic `0xE85250D6`、架构 0（i386）、header 长度和校验和；
- **framebuffer request tag（type 5）**：请求 1024×768×32，使 GRUB 在 BIOS
  文本模式与 UEFI 下都设置图形模式并传入 Multiboot2 framebuffer tag；
- end tag。

GRUB 以 32 位保护模式、分页关闭、中断关闭的状态跳入 `_start`（`eax` =
Multiboot2 magic，`ebx` = boot info 指针）。`boot.S` 随后：

1. 设置临时栈（`.bss` 中 32 KiB `kernel_stack`）。
2. 初始化 COM1，并输出 `A`/`B`/`C`/`D` 调试标记（串口日志中可见，随后被
   内核 banner 覆盖）。
3. 把 magic/info 暂存到通用寄存器，清零 `.bss`（页表、PMM 位图、堆、栈都在
   `.bss` 中，之后重新建立）。
4. 建立 4 级页表：
   - `pml4[0]` → `pdpt`；
   - `pdpt[0..3]` → 4 个页目录；
   - 4 × 512 个 2 MiB 大页，identity-map 前 **4 GiB**（`0x83` = present +
     writable + PS）。
5. 打开 PAE（CR4.PAE）、CR3 = PML4、EFER.LME（MSR 0xC0000080 bit 8）、
   CR0.PG|PE，加载 32 位 GDT 描述符，`ljmp $0x08, $long_mode`。
6. 64 位代码设置数据段、切换到 32 KiB 内核栈、重新用 64 位 GDT 描述符加载
   GDT，然后调用 `kernel_main(magic, info)`。

页表、栈、堆和 PMM 位图都位于内核镜像内，被 PMM 在启动时保留。

## 2. Multiboot2 信息解析

`kernel_main()` 遍历 boot info tags：

- type 1：命令行字符串
- type 2：bootloader 名称
- type 6：memory map（`kernel/ark/kernel.c` 中 `struct mb2_tag_mmap`）
- type 8：framebuffer（`struct mb2_tag_fb`）

`fb_type` 取值为 `1 = RGB` 时才使用 framebuffer；本版本的 QEMU/GRUB 会提供
32 bpp、pitch 4096、1024×768 的 RGB framebuffer。如果没有可用的 RGB
framebuffer，ARK 退回 VGA 文本控制台（0xB8000，80×25），串口输出不受影响。

## 3. 内存管理

### 3.1 物理页分配器（PMM）

- 覆盖范围：前 4 GiB，页大小 4 KiB；位图 `MAX_PAGES/8 = 128 KiB`。
- 初始全部标记为已用；按 memory map 中 `type == 1` 的可用区间清位，
  并累加 `pmm_total_pages`。
- 保留：低端 1 MiB；内核 `[__kernel_start, __kernel_end)`（含页表、栈、
  位图、堆）；Multiboot2 info 块；framebuffer 区域（`pitch × height`）。
- 提供 `pmm_alloc_page()`（first free frame）、`pmm_free_page()`，
  以及 `pmm_free_pages` 统计。shell 的 `mem` 会真的分配一页、写入
  `"APENCORE"` 魔数、读回、释放。

### 3.2 内核堆

- 512 KiB 静态堆 `heap_area`。
- `struct heap_block { u64 size; next; u32 free; u32 magic; }`，8 字节对齐。
- `kmalloc()` first-fit + 分裂；`kfree()` 标记空闲并与**后继**空闲块合并。
- shell：`heap` 显示总/已用/空闲/块数，`heaptest` 分配 32/300/2048 字节、
  写模式、验证、释放。
- 限制：不会与前一空闲块合并；没有锁（单核、中断处理中不使用堆）。

## 4. 中断与计时

- `isr.S` 为向量 0..47 生成汇编 stub（有 CPU error code 的异常用单独的
  macro，其余压入 dummy 0），统一保存 15 个通用寄存器后调用 `isr_dispatch`。
- `isr_dispatch()`：向量 < 32 视为 CPU 异常，打印 vector/error/RIP/CS/RFLAGS
  后 `cli; hlt`；向量 32 为 PIT（`timer_ticks++`）；33 为 PS/2 键盘；
  其他 IRQ 发 EOI 后忽略。
- 8259A 重映射：master 向量 32、slave 向量 40，只开放 IRQ0（PIT）和
  IRQ1（键盘）。
- PIT 100 Hz，`timer_ticks` 是 uptime 与 `test` 计时的基础。
- 异常时中断处于关闭状态；没有异常恢复路径（原型刻意简单）。

## 5. 输入与输出

### 5.1 串口

- COM1 初始化 115200 8N1；`serial_putc_raw()` 轮询发送。
- 输入：主循环每轮轮询 LSR bit0；`\r` 映射为 `\n`、0x7F 映射为退格后放入
  输入环形缓冲。这使测试可以通过 QEMU 的串口 socket 发送命令。
- 串口与 framebuffer/VGA **同时输出**（每个字符都会写到两边）。

### 5.2 Framebuffer 控制台

- 32/24 bpp RGB 直接写显存；通过 Multiboot2 的 RGB mask 位置/宽度拼像素
  （`fb_pack()`），无 RGB 信息时默认 BGRX。
- 使用公有领域 8×8 字体（`font8x8_basic.h`，Daniel Hepper / Marcel Sondaar），
  放大 2 倍，字符单元 16×16。
- 顶部 3 行（48 px）为固定标题栏：`APENCORE RESEARCH KERNEL` +
  `ARK 0.1.0 / x86-64 / Multiboot2`；下面是滚动文本区，带青色下划线光标。
- 支持 `\n`、`\b`、自动换行、整区上卷。`clear` 清空文本区但保留标题栏。

### 5.3 VGA 文本回退

- 80×25、属性 0x07（白字黑底）、软件滚动。
- 当没有可用 framebuffer 时使用；在 UEFI 下可能看不到，但串口仍可用。

### 5.4 键盘

- PS/2 set 1 scancode（IRQ1）；支持 Shift、数字/字母、标点、Enter、
  Backspace、空格；不处理 CapsLock、方向键和扩展键。
- 输入进入与串口共享的 256 字节环形缓冲；主循环 `input_pop()` 取字符。

## 6. Shell

命令表：

| 命令 | 行为 |
|---|---|
| `help` | 列出命令 |
| `sysinfo` / `about` | 版本、CPU brand、内核范围、PMM/Paging、显示、定时器、输入、构建日期 |
| `mem` / `pmm` | PMM 总量/空闲；执行一次物理页分配-写-读-释放测试 |
| `heap` | 堆用量统计 |
| `heaptest` | 堆分配/写入/校验/释放 |
| `ticks` / `uptime` | PIT tick 与秒数 |
| `echo TEXT` | 回显 |
| `clear` | 清屏 |
| `test` | PMM + 堆 + 定时器自检 |
| `reboot` | 键盘控制器脉冲复位 / 0xCF9 / 三重故障兜底 |
| `halt` | 关中断并永久 hlt |
| `version` | 版本 |

`test` 实测（BIOS 与 UEFI）：

```text
test pmm  : PASS (frames 0x1b4000, 0x1b5000)
heaptest: PASS
test timer: PASS (1392 -> 1422 ticks)
ARK self-test: ALL PASS
```

## 7. 构建与运行

```bash
make -C kernel/ark -j
# 生成 kernel/ark/ark.elf (Multiboot2 ELF64)

# 直接启动（GRUB 已集成在 ApenCoreOS ISO 中）
qemu-system-x86_64 -m 1024 -smp 1 -cdrom apencoreos-0.1.0-x86_64.iso -boot d
# GRUB 菜单选择第 3 项；可加 -serial stdio 观察/输入控制台
```

也可以把 `kernel/ark/ark.elf` 放进任意支持 Multiboot2 的 GRUB 配置：

```grub
insmod all_video
set gfxpayload=1024x768x32
multiboot2 /boot/apencore/ark.elf
boot
```

构建要求：GCC、GNU ld、libgcc（64 位除法 helper），无 libc。编译选项包括
`-ffreestanding -fno-builtin -fno-stack-protector -mno-red-zone -mno-mmx
-mno-sse -mno-sse2 -mcmodel=small -fno-pic -fno-pie`。链接脚本把镜像放在
`0x100000`，并将 `.multiboot_header` 放在 `.text` 最前。

## 8. 与真正“可用的内核”的差距

ARK 0.1 刻意不包含：

- 多任务/调度器与用户态（ring 3）/系统调用；
- 虚拟内存管理（VMA、按需分页、地址空间隔离、NX/W^X）；
- SMP、APIC、HPET、ACPI 解析；
- 块设备/文件系统/网络驱动；
- 动态链接、内核模块、崩溃转储、内核调试器。

这些是后续 ARK 迭代方向；当前 ARK 的定位是**可验证的核心机制原型**，
而不是日常可用的桌面内核。桌面与工业小工具由同一 ISO 的 Linux 主系统提供。
