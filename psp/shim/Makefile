TARGET = usbnet_shim
OBJS = main.o hook.o

INCDIR = ../include ../../proto
CFLAGS = -Os -G0 -Wall -Werror -fno-pic -std=gnu99
ASFLAGS = $(CFLAGS)

BUILD_PRX = 1
USE_KERNEL_LIBS = 1
LIBS = -lpspsystemctrl_kernel

EXTRA_TARGETS = stub/usbnet_stub.prx

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak

stub/usbnet_stub.prx: stub/stub.c stub/Makefile
	$(MAKE) -C stub
