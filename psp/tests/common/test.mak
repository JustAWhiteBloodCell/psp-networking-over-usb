# Shared make rules for L3 test modules (component L). A test Makefile sets TARGET and OBJS.
OBJS += ../common/pnoutest.o
INCDIR = ../common ../../include ../../../proto
CFLAGS = -O2 -G0 -Wall -Werror -std=gnu99
ASFLAGS = $(CFLAGS)
BUILD_PRX = 1
LIBS = -lpspnet_inet -lpspnet_resolver -lpspnet_apctl -lpspnet -lpsputility

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
