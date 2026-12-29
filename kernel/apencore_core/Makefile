# SPDX-License-Identifier: GPL-3.0-or-later
# Build the ApenCoreOS core runtime module against the target kernel.
obj-m += apencore_core.o
ccflags-y += -I$(src)/../../lib

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD  := $(shell pwd)

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean

install: all
	install -D -m 644 apencore_core.ko $(DESTDIR)/lib/modules/$(shell uname -r)/extra/apencore_core.ko
