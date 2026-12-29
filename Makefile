# SPDX-License-Identifier: GPL-3.0-or-later
#
# ApenCoreOS userspace build.  The kernel module is built separately:
#   make -C kernel/apencore_core KDIR=/lib/modules/$(uname -r)/build
#
# Typical use inside the prepared rootfs:
#   make -j$(nproc)
#   make install DESTDIR=/
#
CC        ?= gcc
AR        ?= ar
PKG_CONFIG ?= pkg-config
BUILD     ?= build

CFLAGS    ?= -O2 -g
CFLAGS    += -std=gnu11 -Wall -Wextra -Wno-unused-parameter \
             -Wno-deprecated-declarations -D_GNU_SOURCE -Idesktop -Ilib
GTK_CFLAGS := $(shell $(PKG_CONFIG) --cflags gtk+-3.0)
GTK_LIBS   := $(shell $(PKG_CONFIG) --libs gtk+-3.0)
VTE_CFLAGS := $(shell $(PKG_CONFIG) --cflags vte-2.91 2>/dev/null)
VTE_LIBS   := $(shell $(PKG_CONFIG) --libs vte-2.91 2>/dev/null)

CORE_BINS := apencore-init apencore-ctl apencore-heartbeat apencored
GTK_APPS  := apencore-desktop apencore-settings apencore-monitor apencore-files \
             apencore-editor apencore-calc apencore-clock apencore-paint \
             apencore-services
TERMINAL  := apencore-terminal

CORE_OUT  := $(addprefix $(BUILD)/,$(CORE_BINS))
GTK_OUT   := $(addprefix $(BUILD)/,$(GTK_APPS))
TERM_OUT  := $(addprefix $(BUILD)/,$(TERMINAL))
ALL_OUT   := $(CORE_OUT) $(GTK_OUT) $(TERM_OUT)

.PHONY: all clean install ark module
all: $(ALL_OUT)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/apencore_ipc.o: lib/apencore_ipc.c lib/apencore_ipc.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/libapencore.a: $(BUILD)/apencore_ipc.o
	$(AR) rcs $@ $^

# ---- core: no GTK ------------------------------------------------------
$(BUILD)/apencore-init: init/apencore-init.c $(BUILD)/libapencore.a
	$(CC) $(CFLAGS) $< $(BUILD)/libapencore.a -o $@

$(BUILD)/apencore-ctl: init/apencore-ctl.c $(BUILD)/libapencore.a
	$(CC) $(CFLAGS) $< $(BUILD)/libapencore.a -o $@

$(BUILD)/apencore-heartbeat: init/apencore-heartbeat.c
	$(CC) $(CFLAGS) $< -o $@

$(BUILD)/apencored: daemon/apencored.c $(BUILD)/libapencore.a
	$(CC) $(CFLAGS) $< $(BUILD)/libapencore.a -o $@

# ---- GTK3 applications ------------------------------------------------
$(BUILD)/apencore_ui.o: desktop/apencore_ui.c desktop/apencore_ui.h | $(BUILD)
	$(CC) $(CFLAGS) $(GTK_CFLAGS) -c $< -o $@

$(BUILD)/apencore-desktop: desktop/apencore-desktop.c $(BUILD)/apencore_ui.o $(BUILD)/libapencore.a
	$(CC) $(CFLAGS) $(GTK_CFLAGS) $< $(BUILD)/apencore_ui.o $(BUILD)/libapencore.a $(GTK_LIBS) -lm -o $@

$(BUILD)/apencore-%: desktop/apps/apencore-%.c $(BUILD)/apencore_ui.o $(BUILD)/libapencore.a
	$(CC) $(CFLAGS) $(GTK_CFLAGS) $< $(BUILD)/apencore_ui.o $(BUILD)/libapencore.a $(GTK_LIBS) -lm -o $@

$(BUILD)/apencore-terminal: desktop/apps/apencore-terminal.c $(BUILD)/apencore_ui.o $(BUILD)/libapencore.a
	$(CC) $(CFLAGS) $(GTK_CFLAGS) $(VTE_CFLAGS) $< $(BUILD)/apencore_ui.o $(BUILD)/libapencore.a $(GTK_LIBS) $(VTE_LIBS) -o $@

# ---- install -----------------------------------------------------------
# Set DESTDIR to populate a live root filesystem (defaults to staging dir).
STAGE ?= /usr/src/apencoreos/stage
install: all
	install -d $(DESTDIR)/usr/bin $(DESTDIR)/usr/sbin $(DESTDIR)/sbin \
	           $(DESTDIR)/usr/lib/apencore $(DESTDIR)/usr/share/apencore \
	           $(DESTDIR)/usr/share/apencore/themes
	install -m 0755 $(BUILD)/apencore-init $(DESTDIR)/sbin/apencore-init
	ln -sf apencore-init $(DESTDIR)/sbin/init
	install -m 0755 $(BUILD)/apencore-ctl $(BUILD)/apencore-heartbeat \
	                $(BUILD)/apencore-desktop $(BUILD)/apencore-settings \
	                $(BUILD)/apencore-monitor $(BUILD)/apencore-files \
	                $(BUILD)/apencore-editor $(BUILD)/apencore-calc \
	                $(BUILD)/apencore-clock $(BUILD)/apencore-paint \
	                $(BUILD)/apencore-services $(BUILD)/apencore-terminal \
	                $(DESTDIR)/usr/bin/
	install -m 0755 $(BUILD)/apencored $(DESTDIR)/usr/lib/apencore/apencored
	install -m 0644 desktop/apencore.css $(DESTDIR)/usr/share/apencore/apencore.css

# Build the from-scratch research kernel (requires gcc/binutils, no libc).
ark:
	$(MAKE) -C kernel/ark

# Build the core module against the running host's kernel headers.
module:
	$(MAKE) -C kernel/apencore_core

clean:
	rm -rf $(BUILD)
	$(MAKE) -C kernel/ark clean
