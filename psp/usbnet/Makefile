TARGET = usbnet
OBJS = core.o inet.o net.o apctl.o resolver.o mini.o gen_unimpl.o usbnet_link.o

INCDIR = ../include ../../proto
CFLAGS = -Os -G0 -Wall -Werror -std=gnu99 -fno-builtin -ffreestanding
ASFLAGS = $(CFLAGS)

BUILD_PRX = 1
PRX_EXPORTS = exports.exp

# No libc (mini.c) and no crt0: usbnet has its own module_start.
LDFLAGS = -nostartfiles -nostdlib
LIBS = -lpspwlan -lpspuser -lpspmodinfo -lgcc

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak

# Import stubs for the system calls of usbnet_link.prx (B-k).
usbnet_link.S: ../link/exports.exp
	psp-build-exports -s ../link/exports.exp
	rm -f usbnet_link_driver.S syslib.S

# exports.exp and gen_unimpl.c come from PPSSPP's HLE tables (DEC-11).
exports.exp gen_unimpl.c: core.c inet.c net.c apctl.c resolver.c ../../tools/gen_exports.py
	python3 ../../tools/gen_exports.py

EXTRA_CLEAN += usbnet_link.S
