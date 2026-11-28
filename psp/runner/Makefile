# PNOURUN - the runner EBOOT of the dev agent (G1, DOC-66 section 7, AGT-42).
# Install: tools/agent_install.py copies EBOOT.PBP to ms0:/PSP/GAME/PNOURUN/.
TARGET = pnourun
OBJS = main.o

CFLAGS = -Os -G0 -Wall -Werror -std=gnu99
ASFLAGS = $(CFLAGS)
LIBS = -lpspdebug -lpspdisplay -lpspctrl

BUILD_PRX = 1
EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = psp-nou runner
PSP_FW_VERSION = 660

PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
