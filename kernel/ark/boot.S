/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * ApenCore Research Kernel (ARK) - Multiboot2 boot stub.
 *
 * GRUB enters _start in 32-bit protected mode with paging disabled.
 * This file saves the Multiboot2 magic/info pointer, clears BSS, builds
 * 4-level page tables that identity-map the first 4 GiB with 2 MiB
 * pages, enters long mode and calls kernel_main().
 */
.set MB2_MAGIC, 0xE85250D6

.section .multiboot_header, "a"
.align 8
mb2_start:
    .long MB2_MAGIC
    .long 0                          /* architecture: i386 */
    .long mb2_end - mb2_start
    .long -(MB2_MAGIC + 0 + (mb2_end - mb2_start))
    /* Ask the loader for a 1024x768x32 linear framebuffer.  GRUB then
     * sets the video mode and passes a Multiboot2 framebuffer tag. */
    .align 8
    .short 5
    .short 0
    .long 20
    .long 1024
    .long 768
    .long 32
    .align 8
    .short 0                         /* end tag */
    .short 0
    .long 8
mb2_end:

.macro SERIAL_CHAR c
    movw $0x3F8, %dx
    movb $\c, %al
    outb %al, %dx
.endm

.section .bss
.align 4096
.global pml4
pml4:
    .skip 4096
.align 4096
pdpt:
    .skip 4096
.align 4096
pd_tables:
    .skip 4096 * 4

.align 16
kernel_stack:
    .skip 32768
.global kernel_stack_top
kernel_stack_top:

.section .data
.align 8
mb_magic:
    .long 0
mb_info:
    .long 0
.align 16
gdt64:
    .quad 0
    .quad 0x00AF9A000000FFFF      /* 64-bit code, ring 0 */
    .quad 0x00CF92000000FFFF      /* data */
gdt64_end:
gdt32_desc:
    .word gdt64_end - gdt64 - 1
    .long gdt64
gdt64_desc:
    .word gdt64_end - gdt64 - 1
    .quad gdt64

.section .text
.code32
.global _start
.type _start, @function
_start:
    cli
    movl $kernel_stack_top, %esp
    movl %eax, %esi                  /* Multiboot2 magic */
    movl %ebx, %ebp                  /* Multiboot2 info pointer */

    /* Early COM1 (16550) setup so boot progress is visible on serial. */
    movw $0x3F9, %dx
    xorl %eax, %eax
    outb %al, %dx
    movw $0x3FB, %dx
    movb $0x80, %al
    outb %al, %dx
    movw $0x3F8, %dx
    movb $0x01, %al
    outb %al, %dx
    movw $0x3F9, %dx
    xorl %eax, %eax
    outb %al, %dx
    movw $0x3FB, %dx
    movb $0x03, %al
    outb %al, %dx
    movw $0x3FA, %dx
    movb $0xC7, %al
    outb %al, %dx
    movw $0x3FC, %dx
    movb $0x0B, %al
    outb %al, %dx
    SERIAL_CHAR 0x41                 /* 'A' */

    /* Clear BSS (including page tables and stack storage).  We keep the
     * magic/info pointer in esi/ebp; nothing is called before this. */
    movl $__bss_start, %edi
    movl $__bss_end, %ecx
    subl %edi, %ecx
    xorl %eax, %eax
    cld
    rep stosb
    movl %esi, mb_magic
    movl %ebp, mb_info
    SERIAL_CHAR 0x42                 /* 'B' */

    /* PML4[0] -> PDPT */
    movl $pdpt, %eax
    orl $0x03, %eax
    movl %eax, pml4
    movl $0, pml4 + 4

    /* PDPT[0..3] -> PD tables 0..3 */
    xorl %ecx, %ecx
1:
    movl %ecx, %edx
    shll $12, %edx
    addl $pd_tables, %edx
    orl $0x03, %edx
    movl %edx, pdpt(,%ecx,8)
    movl $0, pdpt + 4(,%ecx,8)
    incl %ecx
    cmpl $4, %ecx
    jb 1b

    /* 2048 x 2 MiB identity pages = first 4 GiB */
    xorl %ecx, %ecx
    xorl %eax, %eax
2:
    movl %eax, %edx
    orl $0x83, %edx                  /* present + writable + PS */
    movl %edx, pd_tables(,%ecx,8)
    movl $0, pd_tables + 4(,%ecx,8)
    addl $0x200000, %eax
    incl %ecx
    cmpl $2048, %ecx
    jb 2b

    /* CR4.PAE = 1 */
    movl %cr4, %eax
    orl $0x20, %eax
    movl %eax, %cr4

    /* CR3 = PML4 */
    movl $pml4, %eax
    movl %eax, %cr3

    /* EFER.LME = 1 (MSR 0xC0000080, bit 8) */
    movl $0xC0000080, %ecx
    rdmsr
    orl $0x100, %eax
    wrmsr

    lgdt gdt32_desc

    /* CR0.PG = 1 and CR0.PE = 1 */
    movl %cr0, %eax
    orl $0x80000001, %eax
    movl %eax, %cr0

    SERIAL_CHAR 0x43                 /* 'C' */

    ljmp $0x08, $long_mode

.code64
long_mode:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movq $kernel_stack_top, %rsp
    andq $-16, %rsp
    lgdt gdt64_desc
    SERIAL_CHAR 0x44                 /* 'D' */

    movl mb_magic(%rip), %edi
    movl mb_info(%rip), %esi
    call kernel_main

1:
    hlt
    jmp 1b

.section .note.GNU-stack,"",@progbits
