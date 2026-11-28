# pnou_cp.prx - component K: one file copy, for the dev loop (DOC-65 section 7, DEV-40).
TARGET = pnou_cp
OBJS = main.o

CFLAGS = -Os -G0 -Wall -Werror -std=gnu99
ASFLAGS = $(CFLAGS)
BUILD_PRX = 1

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
