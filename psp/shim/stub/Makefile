TARGET = usbnet_stub
OBJS = stub.o
CFLAGS = -Os -G0 -Wall -Werror
BUILD_PRX = 1
LDFLAGS = -nostartfiles -nostdlib
LIBS = -lpspuser -lpspmodinfo
PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
