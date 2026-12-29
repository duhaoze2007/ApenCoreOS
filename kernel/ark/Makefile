# SPDX-License-Identifier: GPL-3.0-or-later
# ApenCore Research Kernel (ARK) - freestanding x86-64 Multiboot2 build.
CC      ?= gcc
CFLAGS  ?= -O2 -g
CFLAGS  += -std=gnu11 -Wall -Wextra -Wno-unused-parameter -ffreestanding \
           -fno-builtin -fno-stack-protector -mno-red-zone -mno-mmx -mno-sse \
           -mno-sse2 -mcmodel=small -fno-pic -fno-pie -fno-asynchronous-unwind-tables \
           -fno-unwind-tables
LDFLAGS := -nostdlib -static -no-pie -Wl,-T,linker.ld -Wl,--build-id=none \
           -Wl,-z,max-page-size=0x1000
OBJS    := boot.o isr.o kernel.o

all: ark.elf

boot.o: boot.S
	$(CC) -c $< -o $@
isr.o: isr.S
	$(CC) -c $< -o $@
kernel.o: kernel.c font8x8_basic.h
	$(CC) $(CFLAGS) -c $< -o $@
ark.elf: $(OBJS) linker.ld
	$(CC) $(LDFLAGS) -o $@ $(OBJS) -lgcc
	@echo "ARK kernel built: $@ ($$(stat -c %s $@) bytes)"

clean:
	rm -f $(OBJS) ark.elf

.PHONY: all clean
