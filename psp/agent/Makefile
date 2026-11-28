# pnou_agent.prx - component G, the dev agent (DOC-66).
TARGET = pnou_agent
OBJS = main.o io.o cmd.o chan.o backend_native.o ctl.o

INCDIR = ../include ../../proto ../link
CFLAGS = -Os -G0 -Wall -Werror -fno-pic -std=gnu99
# AGT-02: the B1n driver with the agent PID and driver name.
CFLAGS += -DPNOU_NATIVE_PID=PNOU_AGENT_PID -DPNOU_NATIVE_DRIVER='"PnouAgentDriver"' -include pnou_agent.h
ASFLAGS = $(CFLAGS)

BUILD_PRX = 1
PRX_EXPORTS = exports.exp

USE_KERNEL_LIBC = 1
USE_KERNEL_LIBS = 1
LIBS = -lpspsystemctrl_kernel -lpspusb_driver -lpspusbbus_driver -lpspctrl_driver

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak

backend_native.o: ../link/backend_native.c
	$(CC) $(CFLAGS) $(addprefix -I,$(INCDIR)) -I$(PSPSDK)/include -c -o $@ $<

# AGT-41: the CTL operations of B-k. CTL=0 removes them, as in B-k (WIRE-90).
CTL ?= 1
ctl.o: ../link/ctl.c
	$(CC) $(CFLAGS) -DPNOU_ENABLE_CTL=$(CTL) $(addprefix -I,$(INCDIR)) -I$(PSPSDK)/include -c -o $@ $<
