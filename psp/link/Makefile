TARGET = usbnet_link
OBJS = main.o ctl.o backend_psplink.o backend_native.o backend_agent.o

INCDIR = ../include ../../proto
CFLAGS = -Os -G0 -Wall -Werror -fno-pic -std=gnu99

# Restart commands (DOC-10 section 10, WIRE-90). CTL=0 for a release build: no restart code.
# One op at a time: make CTL_FLAGS="-DPNOU_ENABLE_CTL_COLD_RESET=0"
CTL ?= 1
CFLAGS += -DPNOU_ENABLE_CTL=$(CTL) $(CTL_FLAGS)
ASFLAGS = $(CFLAGS)

BUILD_PRX = 1
PRX_EXPORTS = exports.exp

USE_KERNEL_LIBS = 1
LIBS = -lpspsystemctrl_kernel -lpspwlan -lpspusb_driver -lpspusbbus_driver

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak


# Stubs for usbnet.prx (B-u) to import "usbnet_link".
stubs: exports.exp
	psp-build-exports -s exports.exp
