// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * ApenCore Research Kernel (ARK) - 0.1.0
 *
 * A from-scratch, uniprocessor x86-64 prototype kernel.  It is booted by
 * GRUB2 through Multiboot2 on both BIOS and UEFI machines and provides:
 *
 *   - 4-level paging with an identity map of the first 4 GiB
 *   - a frame allocator driven by the Multiboot2 memory map
 *   - a small first-fit kernel heap with coalescing free
 *   - GDT/IDT/8259A PIC/PIT based timer and PS/2 keyboard interrupts
 *   - a serial (COM1) + framebuffer (or VGA text) console
 *   - an interactive monitor with resource and self-test commands
 *
 * It is intentionally small and readable.  It has no scheduler, no user
 * mode and no block/network drivers; those are out of scope for ARK 0.1.
 * The Linux-based ApenCoreOS live system on the same ISO is the GTK3
 * prototype, while ARK explores ApenCore's own core mechanisms.
 */
#include <stdarg.h>

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef signed char i8;
typedef short i16;
typedef int i32;
typedef long long i64;
typedef u64 size_t;
typedef u64 uintptr_t;
typedef _Bool bool;

#define true 1
#define false 0
#define NULL ((void *)0)
#define PACKED __attribute__((packed))
#define UNUSED(x) ((void)(x))

#define ARK_VERSION "0.1.0"
#define MB2_BOOTLOADER_MAGIC 0x36D76289u
#define PAGE_SIZE 4096ULL
#define MAX_PHYS 0x100000000ULL /* 4 GiB identity-mapped */
#define MAX_PAGES (MAX_PHYS / PAGE_SIZE)
#define HEAP_SIZE (512 * 1024)
#define HEAP_MAGIC 0xA9E4C0DEu

/* ---- freestanding libc subset ---------------------------------------- */

void *memcpy(void *dst, const void *src, size_t n)
{
    u8 *d = dst;
    const u8 *s = src;
    while (n--)
        *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    u8 *d = dst;
    const u8 *s = src;
    if (d < s) {
        while (n--)
            *d++ = *s++;
    } else if (d > s) {
        d += n;
        s += n;
        while (n--)
            *--d = *--s;
    }
    return dst;
}

void *memset(void *dst, int c, size_t n)
{
    u8 *d = dst;
    while (n--)
        *d++ = (u8)c;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const u8 *x = a, *y = b;
    while (n--) {
        if (*x != *y)
            return (int)*x - (int)*y;
        x++;
        y++;
    }
    return 0;
}

size_t strlen(const char *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    return n;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (int)(u8)*a - (int)(u8)*b;
}

int strncmp(const char *a, const char *b, size_t n)
{
    while (n && *a && *a == *b) {
        a++;
        b++;
        n--;
    }
    return n ? (int)(u8)*a - (int)(u8)*b : 0;
}

char *strncpy(char *dst, const char *src, size_t n)
{
    size_t i = 0;
    for (; i < n && src[i]; i++)
        dst[i] = src[i];
    for (; i < n; i++)
        dst[i] = '\0';
    return dst;
}

/* ---- port I/O --------------------------------------------------------- */

static inline void outb(u16 port, u8 value)
{
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline u8 inb(u16 port)
{
    u8 ret;
    __asm__ volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

static inline void io_wait(void)
{
    outb(0x80, 0);
}

static inline void cpu_hlt(void)
{
    __asm__ volatile("hlt");
}

static inline void cpu_cli(void)
{
    __asm__ volatile("cli");
}

static inline void cpu_sti(void)
{
    __asm__ volatile("sti");
}

/* ---- serial COM1 ------------------------------------------------------ */

#define COM1 0x3F8

static void serial_init(void)
{
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x80);
    outb(COM1 + 0, 0x01); /* 115200 baud */
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);
    outb(COM1 + 2, 0xC7);
    outb(COM1 + 4, 0x0B);
}

static void serial_putc_raw(char c)
{
    while (!(inb(COM1 + 5) & 0x20))
        ;
    outb(COM1, (u8)c);
}

static int serial_getc(void)
{
    if (inb(COM1 + 5) & 0x01)
        return (int)inb(COM1);
    return -1;
}

/* ---- Multiboot2 tags -------------------------------------------------- */

struct mb2_info {
    u32 total_size;
    u32 reserved;
} PACKED;

struct mb2_tag {
    u32 type;
    u32 size;
} PACKED;

struct mb2_tag_string {
    u32 type;
    u32 size;
    char string[];
} PACKED;

struct mb2_mmap_entry {
    u64 base_addr;
    u64 length;
    u32 type;
    u32 reserved;
} PACKED;

struct mb2_tag_mmap {
    u32 type;
    u32 size;
    u32 entry_size;
    u32 entry_version;
    struct mb2_mmap_entry entries[];
} PACKED;

struct mb2_tag_fb {
    u32 type;
    u32 size;
    u64 addr;
    u32 pitch;
    u32 width;
    u32 height;
    u8 bpp;
    u8 fb_type;
    u16 reserved;
    u8 red_pos, red_size;
    u8 green_pos, green_size;
    u8 blue_pos, blue_size;
} PACKED;

struct mb2_tag_module {
    u32 type;
    u32 size;
    u32 mod_start;
    u32 mod_end;
    char cmdline[];
} PACKED;

/* ---- framebuffer / VGA text console ----------------------------------- */

#define HEADER_ROWS 3
#define CH_W 16
#define CH_H 16

static struct {
    bool present;
    u64 addr;
    u32 pitch;
    u32 width;
    u32 height;
    u32 cols;       /* characters per row */
    u32 rows;       /* console rows (excluding header) */
    u32 col, row;
    u8 bpp;
    u8 rpos, rsize, gpos, gsize, bpos, bsize;
    bool cursor_shown;
    u32 bg, fg, header_bg, accent, dim;
} fb;

static bool fb_mode;
static u32 vga_row, vga_col;
static volatile u16 *const vga_mem = (volatile u16 *)0xB8000;

#include "font8x8_basic.h"

static u32 fb_pack(u32 r, u32 g, u32 b)
{
    u32 v = 0;
    if (fb.rsize)
        v |= ((r >> (8 - fb.rsize)) & ((1u << fb.rsize) - 1)) << fb.rpos;
    if (fb.gsize)
        v |= ((g >> (8 - fb.gsize)) & ((1u << fb.gsize) - 1)) << fb.gpos;
    if (fb.bsize)
        v |= ((b >> (8 - fb.bsize)) & ((1u << fb.bsize) - 1)) << fb.bpos;
    return v;
}

static inline void fb_pixel(u32 x, u32 y, u32 color)
{
    if (x >= fb.width || y >= fb.height)
        return;
    u8 *p = (u8 *)(fb.addr + (u64)y * fb.pitch + (u64)x * (fb.bpp / 8));
    if (fb.bpp == 32) {
        *(volatile u32 *)p = color;
    } else if (fb.bpp == 24) {
        p[0] = (u8)color;
        p[1] = (u8)(color >> 8);
        p[2] = (u8)(color >> 16);
    }
}

static void fb_fill_rect(u32 x, u32 y, u32 w, u32 h, u32 color)
{
    for (u32 yy = y; yy < y + h && yy < fb.height; yy++) {
        if (fb.bpp == 32) {
            volatile u32 *line = (volatile u32 *)(fb.addr + (u64)yy * fb.pitch);
            for (u32 xx = x; xx < x + w && xx < fb.width; xx++)
                line[xx] = color;
        } else {
            for (u32 xx = x; xx < x + w && xx < fb.width; xx++)
                fb_pixel(xx, yy, color);
        }
    }
}

/* Draw an 8x8 glyph scaled by `scale` at pixel (px, py). */
static void fb_glyph(u32 px, u32 py, u32 color, unsigned char ch, u32 scale)
{
    if (ch < 32 || ch > 126)
        ch = '?';
    const unsigned char *g = (const unsigned char *)font8x8_basic[ch];
    for (u32 gy = 0; gy < 8; gy++) {
        u8 bits = g[gy];
        for (u32 gx = 0; gx < 8; gx++) {
            if (bits & (1u << gx)) {
                for (u32 sy = 0; sy < scale; sy++)
                    for (u32 sx = 0; sx < scale; sx++)
                        fb_pixel(px + gx * scale + sx, py + gy * scale + sy, color);
            }
        }
    }
}

static void fb_draw_header(void)
{
    fb_fill_rect(0, 0, fb.width, 48, fb.header_bg);
    fb_fill_rect(0, 47, fb.width, 1, fb.accent);
    const char *title = "APENCORE RESEARCH KERNEL";
    u32 x = 14;
    for (const char *p = title; *p; p++, x += 12)
        fb_glyph(x, 14, fb.accent, (unsigned char)*p, 1);
    const char *sub = "ARK 0.1.0  /  x86-64  /  Multiboot2";
    u32 sublen = (u32)strlen(sub);
    u32 sx = fb.width > sublen * 8 + 16 ? fb.width - sublen * 8 - 16 : 0;
    for (const char *p = sub; *p; p++, sx += 8)
        fb_glyph(sx, 18, fb.dim, (unsigned char)*p, 1);
}

static void fb_cursor_off(void)
{
    if (!fb.cursor_shown)
        return;
    fb_fill_rect(fb.col * CH_W + 2, HEADER_ROWS * CH_H + fb.row * CH_H + 13,
                 12, 2, fb.bg);
    fb.cursor_shown = false;
}

static void fb_cursor_on(void)
{
    fb_fill_rect(fb.col * CH_W + 2, HEADER_ROWS * CH_H + fb.row * CH_H + 13,
                 12, 2, fb.accent);
    fb.cursor_shown = true;
}

static void fb_scroll(void)
{
    fb_cursor_off();
    u64 top = (u64)(HEADER_ROWS * CH_H) * fb.pitch;
    u64 bytes = (u64)(fb.rows - 1) * CH_H * fb.pitch;
    memmove((void *)(fb.addr + top), (void *)(fb.addr + top + (u64)CH_H * fb.pitch),
            bytes);
    fb_fill_rect(0, (HEADER_ROWS + fb.rows - 1) * CH_H, fb.width, CH_H, fb.bg);
}

static void fb_putc(char c)
{
    if (c == '\n') {
        fb_cursor_off();
        fb.col = 0;
        fb.row++;
        if (fb.row >= fb.rows) {
            fb_scroll();
            fb.row = fb.rows - 1;
        }
        fb_cursor_on();
        return;
    }
    if (c == '\b') {
        fb_cursor_off();
        if (fb.col > 0) {
            fb.col--;
            fb_fill_rect(fb.col * CH_W, HEADER_ROWS * CH_H + fb.row * CH_H,
                         CH_W, CH_H, fb.bg);
        }
        fb_cursor_on();
        return;
    }
    fb_cursor_off();
    fb_fill_rect(fb.col * CH_W, HEADER_ROWS * CH_H + fb.row * CH_H, CH_W, CH_H,
                 fb.bg);
    fb_glyph(fb.col * CH_W, HEADER_ROWS * CH_H + fb.row * CH_H, fb.fg,
             (unsigned char)c, 2);
    fb.col++;
    if (fb.col >= fb.cols) {
        fb.col = 0;
        fb.row++;
        if (fb.row >= fb.rows) {
            fb_scroll();
            fb.row = fb.rows - 1;
        }
    }
    fb_cursor_on();
}

static void vga_scroll(void)
{
    for (u32 i = 80; i < 25 * 80; i++)
        vga_mem[i - 80] = vga_mem[i];
    for (u32 i = 24 * 80; i < 25 * 80; i++)
        vga_mem[i] = 0x0720;
}

static void vga_putc(char c)
{
    if (c == '\n') {
        vga_col = 0;
        vga_row++;
    } else if (c == '\b') {
        if (vga_col > 0) {
            vga_col--;
            vga_mem[vga_row * 80 + vga_col] = 0x0720;
        }
    } else {
        vga_mem[vga_row * 80 + vga_col] = (u16)(0x0700 | (u8)c);
        vga_col++;
        if (vga_col >= 80) {
            vga_col = 0;
            vga_row++;
        }
    }
    if (vga_row >= 25) {
        vga_scroll();
        vga_row = 24;
    }
}

static bool fb_init(const struct mb2_tag_fb *tag)
{
    if (!tag || tag->addr == 0 || tag->addr >= MAX_PHYS)
        return false;
    /* Multiboot2 framebuffer_type: 0 = indexed, 1 = RGB, 2 = EGA text.
     * ARK only supports direct RGB framebuffers. */
    if (tag->fb_type != 1 || (tag->bpp != 32 && tag->bpp != 24))
        return false;
    if (!tag->width || !tag->height || !tag->pitch)
        return false;

    memset(&fb, 0, sizeof(fb));
    fb.present = true;
    fb.addr = tag->addr;
    fb.pitch = tag->pitch;
    fb.width = tag->width;
    fb.height = tag->height;
    fb.bpp = tag->bpp;
    fb.rpos = tag->red_pos;
    fb.rsize = tag->red_size;
    fb.gpos = tag->green_pos;
    fb.gsize = tag->green_size;
    fb.bpos = tag->blue_pos;
    fb.bsize = tag->blue_size;
    if (fb.rsize == 0 || fb.gsize == 0 || fb.bsize == 0) {
        fb.rpos = 16; fb.rsize = 8;
        fb.gpos = 8;  fb.gsize = 8;
        fb.bpos = 0;  fb.bsize = 8;
    }
    fb.bg = fb_pack(5, 10, 18);
    fb.fg = fb_pack(216, 226, 242);
    fb.header_bg = fb_pack(9, 19, 36);
    fb.accent = fb_pack(34, 211, 238);
    fb.dim = fb_pack(128, 150, 180);
    fb.cols = fb.width / CH_W;
    fb.rows = fb.height / CH_H - HEADER_ROWS;
    if (fb.cols < 20 || fb.rows < 8) {
        fb.present = false;
        return false;
    }
    fb.col = 0;
    fb.row = 0;
    fb_fill_rect(0, 0, fb.width, fb.height, fb.bg);
    fb_draw_header();
    fb_cursor_on();
    return true;
}

static void console_init(void)
{
    fb_mode = fb.present;
    if (!fb_mode) {
        for (u32 i = 0; i < 80 * 25; i++)
            vga_mem[i] = 0x0720;
        vga_row = vga_col = 0;
    }
}

static void console_putc(char c)
{
    if (c == '\n') {
        serial_putc_raw('\r');
        serial_putc_raw('\n');
        if (fb_mode)
            fb_putc('\n');
        else
            vga_putc('\n');
        return;
    }
    if (c == '\b') {
        serial_putc_raw('\b');
        serial_putc_raw(' ');
        serial_putc_raw('\b');
        if (fb_mode)
            fb_putc('\b');
        else
            vga_putc('\b');
        return;
    }
    serial_putc_raw(c);
    if (fb_mode)
        fb_putc(c);
    else
        vga_putc(c);
}

static void console_puts(const char *s)
{
    while (*s)
        console_putc(*s++);
}

static void console_clear(void)
{
    if (fb_mode) {
        fb_cursor_off();
        fb_fill_rect(0, HEADER_ROWS * CH_H, fb.width,
                     fb.height - HEADER_ROWS * CH_H, fb.bg);
        fb.col = fb.row = 0;
        fb_cursor_on();
    } else {
        for (u32 i = 0; i < 80 * 25; i++)
            vga_mem[i] = 0x0720;
        vga_row = vga_col = 0;
    }
}

/* ---- formatted output ------------------------------------------------- */

static void kvsnprintf(char *out, size_t n, const char *fmt, va_list ap)
{
    size_t pos = 0;
    if (n == 0)
        return;
#define EMIT(c) do { \
        if (pos + 1 < n) out[pos] = (char)(c); \
        pos++; \
    } while (0)
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            EMIT(*fmt);
            continue;
        }
        fmt++;
        bool zero = false;
        int width = 0;
        int longs = 0;
        if (*fmt == '0') {
            zero = true;
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (*fmt - '0');
            fmt++;
        }
        while (*fmt == 'l') {
            longs++;
            fmt++;
        }
        char tmp[32];
        int len = 0;
        if (*fmt == 'd' || *fmt == 'i') {
            i64 v = (longs >= 2) ? va_arg(ap, i64) :
                    (longs == 1) ? (i64)va_arg(ap, long) :
                                   (i64)va_arg(ap, int);
            u64 uv;
            bool neg = v < 0;
            uv = neg ? (u64)(-v) : (u64)v;
            if (uv == 0) {
                tmp[len++] = '0';
            } else {
                while (uv) {
                    tmp[len++] = (char)('0' + (uv % 10));
                    uv /= 10;
                }
            }
            if (neg)
                EMIT('-');
        } else if (*fmt == 'u' || *fmt == 'x' || *fmt == 'X') {
            u64 uv = (longs >= 2) ? va_arg(ap, u64) :
                     (longs == 1) ? (u64)va_arg(ap, unsigned long) :
                                    (u64)va_arg(ap, unsigned int);
            unsigned base = (*fmt == 'u') ? 10 : 16;
            const char *digits = (*fmt == 'X') ? "0123456789ABCDEF" : "0123456789abcdef";
            if (uv == 0) {
                tmp[len++] = '0';
            } else {
                while (uv) {
                    tmp[len++] = digits[uv % base];
                    uv /= base;
                }
            }
        } else if (*fmt == 'p') {
            u64 uv = va_arg(ap, u64);
            const char *digits = "0123456789abcdef";
            while (uv) {
                tmp[len++] = digits[uv & 15];
                uv >>= 4;
            }
            if (len == 0)
                tmp[len++] = '0';
            EMIT('0');
            EMIT('x');
        } else if (*fmt == 's') {
            const char *s = va_arg(ap, const char *);
            if (!s)
                s = "(null)";
            while (*s)
                EMIT(*s++);
            continue;
        } else if (*fmt == 'c') {
            EMIT((char)va_arg(ap, int));
            continue;
        } else if (*fmt == '%') {
            EMIT('%');
            continue;
        } else {
            continue;
        }
        for (int i = len; i < width; i++)
            EMIT(zero ? '0' : ' ');
        while (len > 0)
            EMIT(tmp[--len]);
    }
    out[pos < n ? pos : n - 1] = '\0';
#undef EMIT
}

static void kprintf(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    kvsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    console_puts(buf);
}

/* ---- physical memory manager ------------------------------------------ */

static u8 pmm_bitmap[MAX_PAGES / 8];
static u64 pmm_total_pages;
static u64 pmm_free_pages;

static inline bool pmm_used(u64 page)
{
    return (pmm_bitmap[page >> 3] >> (page & 7)) & 1;
}

static inline void pmm_set_used(u64 page)
{
    pmm_bitmap[page >> 3] |= (u8)(1u << (page & 7));
}

static inline void pmm_set_free(u64 page)
{
    pmm_bitmap[page >> 3] &= (u8)~(1u << (page & 7));
}

static void pmm_reserve_range(u64 start, u64 len)
{
    if (start >= MAX_PHYS)
        return;
    u64 end = start + len;
    if (end < start || end > MAX_PHYS)
        end = MAX_PHYS;
    start &= ~(PAGE_SIZE - 1);
    end = (end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    for (u64 p = start / PAGE_SIZE; p < end / PAGE_SIZE; p++)
        pmm_set_used(p);
}

static void pmm_release_range(u64 start, u64 len)
{
    if (start >= MAX_PHYS)
        return;
    u64 end = start + len;
    if (end < start || end > MAX_PHYS)
        end = MAX_PHYS;
    start = (start + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    end &= ~(PAGE_SIZE - 1);
    for (u64 p = start / PAGE_SIZE; p < end / PAGE_SIZE; p++)
        pmm_set_free(p);
}

static void pmm_init(const struct mb2_tag_mmap *mmap, u64 mb_info,
                     u32 mb_size, const struct mb2_tag_fb *fbt)
{
    memset(pmm_bitmap, 0xFF, sizeof(pmm_bitmap)); /* everything used first */
    pmm_total_pages = 0;

    if (mmap) {
        u32 entry_size = mmap->entry_size;
        u64 off = sizeof(struct mb2_tag_mmap);
        while (off + entry_size <= mmap->size &&
               off + sizeof(struct mb2_mmap_entry) <= mmap->size) {
            const struct mb2_mmap_entry *e =
                (const struct mb2_mmap_entry *)((const u8 *)mmap + off);
            if (e->type == 1) {
                u64 start = e->base_addr;
                u64 end = e->base_addr + e->length;
                if (end < start || start >= MAX_PHYS)
                    goto next;
                if (end > MAX_PHYS)
                    end = MAX_PHYS;
                start = (start + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
                end &= ~(PAGE_SIZE - 1);
                if (end > start) {
                    pmm_release_range(start, end - start);
                    pmm_total_pages += (end - start) / PAGE_SIZE;
                }
            }
next:
            off += entry_size;
        }
    }

    /* Low memory (BIOS data, VGA, EBDA, real-mode trampolines). */
    pmm_reserve_range(0, 0x100000);
    /* Kernel image, stack, page tables, PMM bitmap and heap. */
    extern char __kernel_start[], __kernel_end[];
    pmm_reserve_range((u64)__kernel_start,
                      (u64)__kernel_end - (u64)__kernel_start);
    /* Multiboot2 information block itself. */
    if (mb_info)
        pmm_reserve_range(mb_info, mb_size ? mb_size : 4096);
    /* Framebuffer. */
    if (fbt && fbt->addr && fbt->addr < MAX_PHYS) {
        u64 size = (u64)fbt->pitch * fbt->height;
        pmm_reserve_range(fbt->addr, size);
    }

    pmm_free_pages = 0;
    for (u64 p = 0; p < MAX_PAGES; p++)
        if (!pmm_used(p))
            pmm_free_pages++;
}

static u64 pmm_alloc_page(void)
{
    for (u64 p = 0; p < MAX_PAGES; p++) {
        if (!pmm_used(p)) {
            pmm_set_used(p);
            if (pmm_free_pages)
                pmm_free_pages--;
            return p * PAGE_SIZE;
        }
    }
    return 0;
}

static bool pmm_free_page(u64 addr)
{
    if (!addr || (addr & (PAGE_SIZE - 1)) || addr >= MAX_PHYS)
        return false;
    u64 p = addr / PAGE_SIZE;
    if (!pmm_used(p))
        return false;
    pmm_set_free(p);
    pmm_free_pages++;
    return true;
}

/* ---- kernel heap ------------------------------------------------------ */

struct heap_block {
    u64 size;                  /* payload bytes */
    struct heap_block *next;
    u32 free;
    u32 magic;
} PACKED;

static u8 heap_area[HEAP_SIZE] __attribute__((aligned(16)));
static struct heap_block *heap_head;

static void heap_init(void)
{
    heap_head = (struct heap_block *)heap_area;
    heap_head->size = HEAP_SIZE - sizeof(struct heap_block);
    heap_head->next = NULL;
    heap_head->free = 1;
    heap_head->magic = HEAP_MAGIC;
}

static void *kmalloc(size_t size)
{
    if (size == 0)
        size = 1;
    size = (size + 7) & ~(size_t)7;
    for (struct heap_block *b = heap_head; b; b = b->next) {
        if (!b->free || b->size < size)
            continue;
        if (b->size >= size + sizeof(struct heap_block) + 8) {
            struct heap_block *nb =
                (struct heap_block *)((u8 *)(b + 1) + size);
            nb->size = b->size - size - sizeof(struct heap_block);
            nb->next = b->next;
            nb->free = 1;
            nb->magic = HEAP_MAGIC;
            b->next = nb;
            b->size = size;
        }
        b->free = 0;
        return (void *)(b + 1);
    }
    return NULL;
}

static void kfree(void *ptr)
{
    if (!ptr)
        return;
    struct heap_block *b = (struct heap_block *)ptr - 1;
    if (b->magic != HEAP_MAGIC)
        return;
    b->free = 1;
    /* coalesce with the following block */
    if (b->next && b->next->free && b->next->magic == HEAP_MAGIC) {
        b->size += sizeof(struct heap_block) + b->next->size;
        b->next = b->next->next;
    }
}

static void heap_stats(u64 *used, u64 *free_bytes, u32 *blocks)
{
    u64 u = 0, f = 0;
    u32 n = 0;
    for (struct heap_block *b = heap_head; b; b = b->next) {
        n++;
        if (b->free)
            f += b->size;
        else
            u += b->size;
    }
    *used = u;
    *free_bytes = f;
    *blocks = n;
}

/* ---- CPU / interrupts ------------------------------------------------- */

static char cpu_brand[49];

static void cpuid(u32 leaf, u32 subleaf, u32 *a, u32 *b, u32 *c, u32 *d)
{
    __asm__ volatile("cpuid"
                     : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d)
                     : "a"(leaf), "c"(subleaf));
}

static void cpu_detect(void)
{
    u32 a, b, c, d;
    cpuid(0x80000000u, 0, &a, &b, &c, &d);
    memset(cpu_brand, 0, sizeof(cpu_brand));
    if (a >= 0x80000004u) {
        u32 *dst = (u32 *)cpu_brand;
        for (u32 leaf = 0x80000002u; leaf <= 0x80000004u; leaf++) {
            cpuid(leaf, 0, &a, &b, &c, &d);
            dst[(leaf - 0x80000002u) * 4 + 0] = a;
            dst[(leaf - 0x80000002u) * 4 + 1] = b;
            dst[(leaf - 0x80000002u) * 4 + 2] = c;
            dst[(leaf - 0x80000002u) * 4 + 3] = d;
        }
    }
    if (!cpu_brand[0])
        strncpy(cpu_brand, "x86-64 compatible CPU", sizeof(cpu_brand) - 1);
}

struct idt_gate {
    u16 off_lo;
    u16 selector;
    u8 ist;
    u8 type_attr;
    u16 off_mid;
    u32 off_hi;
    u32 zero;
} PACKED;

struct idt_ptr {
    u16 limit;
    u64 base;
} PACKED;

static struct idt_gate idt[256];
static struct idt_ptr idt_pointer;
extern void (*isr_stub_table[48])(void);
static volatile u64 timer_ticks;

static void idt_set(u32 vector, u64 handler)
{
    idt[vector].off_lo = (u16)(handler & 0xFFFF);
    idt[vector].selector = 0x08;
    idt[vector].ist = 0;
    idt[vector].type_attr = 0x8E; /* present, DPL0, 64-bit interrupt gate */
    idt[vector].off_mid = (u16)((handler >> 16) & 0xFFFF);
    idt[vector].off_hi = (u32)(handler >> 32);
    idt[vector].zero = 0;
}

static void idt_init(void)
{
    memset(idt, 0, sizeof(idt));
    for (u32 i = 0; i < 48; i++)
        idt_set(i, (u64)isr_stub_table[i]);
    idt_pointer.limit = (u16)(sizeof(idt) - 1);
    idt_pointer.base = (u64)&idt[0];
    __asm__ volatile("lidt %0" : : "m"(idt_pointer));
}

static void pic_remap(void)
{
    outb(0x20, 0x11);
    io_wait();
    outb(0xA0, 0x11);
    io_wait();
    outb(0x21, 0x20); /* master vector offset 32 */
    io_wait();
    outb(0xA1, 0x28); /* slave vector offset 40 */
    io_wait();
    outb(0x21, 0x04);
    io_wait();
    outb(0xA1, 0x02);
    io_wait();
    outb(0x21, 0x01);
    io_wait();
    outb(0xA1, 0x01);
    io_wait();
    /* only IRQ0 (timer) and IRQ1 (keyboard) are enabled */
    outb(0x21, 0xFC);
    outb(0xA1, 0xFF);
}

static void pit_init(void)
{
    const u32 hz = 100;
    u32 divisor = 1193182 / hz;
    outb(0x43, 0x36);
    outb(0x40, (u8)(divisor & 0xFF));
    outb(0x40, (u8)((divisor >> 8) & 0xFF));
}

/* PS/2 keyboard (set 1) */
static bool kbd_shift;
static u8 input_ring[256];
static volatile u32 input_head, input_tail;

static const char kbd_map[128] = {
    0, 27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b',
    '\t', 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n',
    0, 'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0,
    '\\', 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', 0, '*', 0, ' ',
};

static const char kbd_map_shift[128] = {
    0, 27, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b',
    '\t', 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n',
    0, 'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0,
    '|', 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?', 0, '*', 0, ' ',
};

static void input_push(char c)
{
    u32 next = (input_head + 1) % sizeof(input_ring);
    if (next != input_tail) {
        input_ring[input_head] = (u8)c;
        input_head = next;
    }
}

static int input_pop(void)
{
    if (input_tail == input_head)
        return -1;
    char c = (char)input_ring[input_tail];
    input_tail = (input_tail + 1) % sizeof(input_ring);
    return (unsigned char)c;
}

static void keyboard_irq(void)
{
    u8 sc = inb(0x60);
    if (sc == 0x2A || sc == 0x36) {
        kbd_shift = true;
        return;
    }
    if (sc == 0xAA || sc == 0xB6) {
        kbd_shift = false;
        return;
    }
    if (sc & 0x80)
        return;
    char c = kbd_shift ? kbd_map_shift[sc & 0x7F] : kbd_map[sc & 0x7F];
    if (c)
        input_push(c);
}

static void poll_serial_input(void)
{
    for (;;) {
        int c = serial_getc();
        if (c < 0)
            break;
        if (c == '\r')
            c = '\n';
        else if (c == 0x7F)
            c = '\b';
        if (c)
            input_push((char)c);
    }
}

struct exception_frame {
    u64 gprs[15];
    u64 vector;
    u64 error;
    u64 rip;
    u64 cs;
    u64 rflags;
    u64 rsp;
    u64 ss;
};

static void machine_halt_forever(void)
{
    cpu_cli();
    for (;;)
        cpu_hlt();
}

void isr_dispatch(struct exception_frame *f)
{
    u64 vec = f->vector;
    if (vec < 32) {
        kprintf("\n!! CPU exception %llu  error=%llu  rip=%p  cs=%llu  rflags=%llu\n",
                vec, f->error, (void *)f->rip, f->cs, f->rflags);
        kprintf("ARK: fatal exception, system halted.\n");
        machine_halt_forever();
    }
    if (vec == 32) {
        timer_ticks++;
        outb(0x20, 0x20);
        return;
    }
    if (vec == 33) {
        keyboard_irq();
        outb(0x20, 0x20);
        return;
    }
    if (vec >= 32 && vec < 48) {
        if (vec >= 40)
            outb(0xA0, 0x20);
        outb(0x20, 0x20);
    }
}

/* ---- shell ------------------------------------------------------------ */

static char line[128];
static u32 line_len;

static void echo_puts(const char *s)
{
    console_puts(s);
}

static void prompt(void)
{
    console_puts("ark> ");
}

static void cmd_help(void)
{
    echo_puts("Commands:\n");
    echo_puts("  help       this list\n");
    echo_puts("  sysinfo    kernel, CPU, boot and display information\n");
    echo_puts("  mem        physical frame allocator state\n");
    echo_puts("  heap       kernel heap statistics\n");
    echo_puts("  heaptest   heap allocate/write/free self-test\n");
    echo_puts("  ticks      PIT tick counter and uptime\n");
    echo_puts("  echo TEXT  print TEXT\n");
    echo_puts("  clear      clear the console\n");
    echo_puts("  test       run PMM/heap/timer self-tests\n");
    echo_puts("  reboot     reset the machine\n");
    echo_puts("  halt       stop the CPU\n");
    echo_puts("  version    ARK version\n");
}

static void cmd_sysinfo(void)
{
    extern char __kernel_start[], __kernel_end[];
    kprintf("ApenCore Research Kernel %s (from-scratch x86-64 prototype)\n", ARK_VERSION);
    kprintf("CPU       : %s\n", cpu_brand);
    kprintf("Kernel    : %p .. %p (%llu KiB)\n", (void *)__kernel_start,
            (void *)__kernel_end,
            ((u64)__kernel_end - (u64)__kernel_start) / 1024);
    kprintf("Memory    : %llu MiB usable, %llu MiB free in frames\n",
            (pmm_total_pages * PAGE_SIZE) >> 20, (pmm_free_pages * PAGE_SIZE) >> 20);
    kprintf("Paging    : 4-level, 2 MiB pages, identity map 4 GiB\n");
    if (fb_mode)
        kprintf("Display   : %ux%u framebuffer, %u bpp, pitch %u\n",
                fb.width, fb.height, fb.bpp, fb.pitch);
    else
        kprintf("Display   : VGA text fallback (no usable framebuffer tag)\n");
    kprintf("Timer     : PIT 100 Hz, %llu ticks since boot\n", timer_ticks);
    kprintf("Input     : PS/2 keyboard IRQ1 + COM1 serial poll\n");
    kprintf("Build     : %s %s\n", __DATE__, __TIME__);
}

static void cmd_mem(void)
{
    kprintf("Physical frames : %llu total usable, %llu free (%llu MiB free)\n",
            pmm_total_pages, pmm_free_pages,
            (pmm_free_pages * PAGE_SIZE) >> 20);
    kprintf("Identity map    : 0x0000000000000000 .. 0x%llx (4 GiB, 2 MiB pages)\n",
            MAX_PHYS);
    u64 page = pmm_alloc_page();
    if (page) {
        volatile u64 *p = (volatile u64 *)page;
        p[0] = 0x4150454E434F5245ULL; /* "APENCORE" */
        kprintf("Alloc test      : page at %p -> readback %p, freeing\n",
                (void *)page, (void *)p[0]);
        pmm_free_page(page);
    } else {
        kprintf("Alloc test      : FAILED (no free frame)\n");
    }
    kprintf("Frames after    : %llu free\n", pmm_free_pages);
}

static void cmd_heap(void)
{
    u64 used, free_bytes;
    u32 blocks;
    heap_stats(&used, &free_bytes, &blocks);
    kprintf("Kernel heap     : %u KiB total, %llu bytes used, %llu bytes free, %u blocks\n",
            HEAP_SIZE / 1024, used, free_bytes, blocks);
}

static bool cmd_heaptest(void)
{
    const u32 sizes[3] = { 32, 300, 2048 };
    void *ptrs[3];
    bool ok = true;
    for (int i = 0; i < 3; i++) {
        ptrs[i] = kmalloc(sizes[i]);
        if (!ptrs[i]) {
            ok = false;
            kprintf("heaptest: allocation %u failed\n", sizes[i]);
        } else {
            memset(ptrs[i], (int)(0xA0 + i), sizes[i]);
        }
    }
    for (int i = 0; i < 3; i++) {
        if (ptrs[i]) {
            u8 *p = ptrs[i];
            if (p[0] != (u8)(0xA0 + i) || p[sizes[i] - 1] != (u8)(0xA0 + i))
                ok = false;
        }
    }
    for (int i = 0; i < 3; i++)
        if (ptrs[i])
            kfree(ptrs[i]);
    kprintf("heaptest: %s\n", ok ? "PASS" : "FAIL");
    return ok;
}

static bool cmd_test(void)
{
    bool ok = true;

    /* PMM: allocate two frames, verify they are distinct and writable. */
    u64 p1 = pmm_alloc_page();
    u64 p2 = pmm_alloc_page();
    if (!p1 || !p2 || p1 == p2) {
        kprintf("test pmm  : FAIL (allocation)\n");
        ok = false;
    } else {
        *(volatile u64 *)p1 = 0x1111111122222222ULL;
        *(volatile u64 *)p2 = 0x3333333344444444ULL;
        bool good = *(volatile u64 *)p1 == 0x1111111122222222ULL &&
                    *(volatile u64 *)p2 == 0x3333333344444444ULL;
        kprintf("test pmm  : %s (frames %p, %p)\n", good ? "PASS" : "FAIL",
                (void *)p1, (void *)p2);
        ok = ok && good;
        pmm_free_page(p1);
        pmm_free_page(p2);
    }

    ok = cmd_heaptest() && ok;

    u64 t0 = timer_ticks;
    u64 limit = t0 + 30; /* 0.3 s at 100 Hz */
    while (timer_ticks < limit)
        cpu_hlt();
    bool timer_ok = timer_ticks >= limit;
    kprintf("test timer: %s (%llu -> %llu ticks)\n", timer_ok ? "PASS" : "FAIL",
            t0, timer_ticks);
    ok = ok && timer_ok;

    kprintf("ARK self-test: %s\n", ok ? "ALL PASS" : "FAILURES");
    return ok;
}

static void machine_reboot(void)
{
    kprintf("Rebooting...\n");
    cpu_cli();
    for (int i = 0; i < 100000 && (inb(0x64) & 0x02); i++)
        io_wait();
    outb(0x64, 0xFE); /* keyboard controller pulse reset */
    outb(0xCF9, 0x02);
    io_wait();
    outb(0xCF9, 0x06); /* QEMU / chipset reset */
    struct idt_ptr null_idt = { 0, 0 };
    __asm__ volatile("lidt %0" : : "m"(null_idt));
    __asm__ volatile("int $3");
    machine_halt_forever();
}

static void run_command(char *cmd)
{
    while (*cmd == ' ')
        cmd++;
    if (!*cmd)
        return;
    if (strcmp(cmd, "help") == 0) {
        cmd_help();
    } else if (strcmp(cmd, "sysinfo") == 0 || strcmp(cmd, "about") == 0) {
        cmd_sysinfo();
    } else if (strcmp(cmd, "mem") == 0 || strcmp(cmd, "pmm") == 0) {
        cmd_mem();
    } else if (strcmp(cmd, "heap") == 0) {
        cmd_heap();
    } else if (strcmp(cmd, "heaptest") == 0) {
        cmd_heaptest();
    } else if (strcmp(cmd, "ticks") == 0 || strcmp(cmd, "uptime") == 0) {
        kprintf("ticks=%llu  uptime=%llu.%02llu s\n", timer_ticks,
                timer_ticks / 100, timer_ticks % 100);
    } else if (strcmp(cmd, "clear") == 0) {
        console_clear();
    } else if (strcmp(cmd, "test") == 0) {
        cmd_test();
    } else if (strcmp(cmd, "reboot") == 0) {
        machine_reboot();
    } else if (strcmp(cmd, "halt") == 0) {
        kprintf("System halted.  You can power off the machine now.\n");
        machine_halt_forever();
    } else if (strcmp(cmd, "version") == 0) {
        kprintf("ApenCore Research Kernel %s\n", ARK_VERSION);
    } else if (strncmp(cmd, "echo", 4) == 0 && (cmd[4] == '\0' || cmd[4] == ' ')) {
        console_puts(cmd[4] == ' ' ? cmd + 5 : "");
        console_putc('\n');
    } else {
        kprintf("unknown command: %s (try 'help')\n", cmd);
    }
}

static void shell_char(char c)
{
    if (c == '\n') {
        console_putc('\n');
        line[line_len] = '\0';
        run_command(line);
        line_len = 0;
        prompt();
    } else if (c == '\b' || c == 127) {
        if (line_len > 0) {
            line_len--;
            console_putc('\b');
        }
    } else if (c >= 32 && c < 127) {
        if (line_len + 1 < sizeof(line)) {
            line[line_len++] = c;
            console_putc(c);
        }
    }
}

/* ---- entry ------------------------------------------------------------ */

void kernel_main(u32 magic, u64 info_addr)
{
    serial_init();
    if (magic != MB2_BOOTLOADER_MAGIC) {
        serial_putc_raw('\r');
        serial_putc_raw('\n');
        console_puts("ARK: not booted by a Multiboot2 loader (magic mismatch)\n");
        machine_halt_forever();
    }

    const struct mb2_info *info = (const struct mb2_info *)info_addr;
    u32 total_size = info->total_size;
    const struct mb2_tag_mmap *mmap = NULL;
    const struct mb2_tag_fb *fbt = NULL;
    const struct mb2_tag_string *bootloader = NULL;
    const struct mb2_tag_string *cmdline = NULL;

    u64 off = 8;
    while (off + sizeof(struct mb2_tag) <= total_size) {
        const struct mb2_tag *tag = (const struct mb2_tag *)(info_addr + off);
        if (tag->size < sizeof(struct mb2_tag) || off + tag->size > total_size)
            break;
        if (tag->type == 6)
            mmap = (const struct mb2_tag_mmap *)tag;
        else if (tag->type == 8)
            fbt = (const struct mb2_tag_fb *)tag;
        else if (tag->type == 2)
            bootloader = (const struct mb2_tag_string *)tag;
        else if (tag->type == 1)
            cmdline = (const struct mb2_tag_string *)tag;
        off += (tag->size + 7) & ~(u64)7;
    }

    memset(&fb, 0, sizeof(fb));
    fb_init(fbt);
    console_init();

    /* Banner */
    kprintf("\n");
    kprintf("ApenCore Research Kernel (ARK) %s\n", ARK_VERSION);
    kprintf("from-scratch x86-64 core: Multiboot2 boot, 4-level paging, frame allocator,\n");
    kprintf("heap, PIC/PIT, PS/2 keyboard and serial monitor.  GPL-3.0-or-later.\n\n");
    if (bootloader)
        kprintf("Bootloader : %s\n", bootloader->string);
    kprintf("Multiboot2 : magic %p, info at %p, %u bytes\n",
            (void *)(u64)magic, (void *)info_addr, total_size);
    if (cmdline && cmdline->string[0])
        kprintf("Cmdline    : %s\n", cmdline->string);

    pmm_init(mmap, info_addr, total_size, fbt);
    heap_init();
    cpu_detect();
    if (fb_mode)
        kprintf("Display    : %ux%u framebuffer, %u bpp\n", fb.width, fb.height, fb.bpp);
    else
        kprintf("Display    : VGA text fallback\n");
    kprintf("CPU        : %s\n", cpu_brand);
    kprintf("Memory     : %llu MiB usable, %llu MiB free after reservations\n",
            (pmm_total_pages * PAGE_SIZE) >> 20, (pmm_free_pages * PAGE_SIZE) >> 20);
    kprintf("Paging     : identity-mapped 0 .. 4 GiB, 2 MiB pages\n");

    idt_init();
    pic_remap();
    pit_init();
    cpu_sti();

    kprintf("\nType 'help' for commands, 'test' for the self-tests.\n\n");
    prompt();

    for (;;) {
        poll_serial_input();
        int c = input_pop();
        if (c >= 0) {
            shell_char((char)c);
            continue;
        }
        cpu_hlt();
    }
}
