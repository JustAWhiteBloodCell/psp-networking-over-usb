TARGET = usbnet_link
OBJS = main.o backend_psplink.o backend_native.o

INCDIR = ../include ../../proto
CFLAGS = -Os -G0 -Wall -Werror -fno-pic -std=gnu99
ASFLAGS = $(CFLAGS)

BUILD_PRX = 1
PRX_EXPORTS = exports.exp

USE_KERNEL_LIBS = 1
LIBS = -lpspsystemctrl_kernel -lpspwlan

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak


# Stubs for usbnet.prx (B-u) to import "usbnet_link".
stubs: exports.exp
	psp-build-exports -s exports.exp
