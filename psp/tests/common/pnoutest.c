#include "pnoutest.h"

#include <pspiofilemgr.h>
#include <pspkernel.h>
#include <pspnet.h>
#include <pspnet_apctl.h>
#include <pspnet_inet.h>
#include <psputility.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

pt_config pt_cfg = { "127.0.0.1", 7000, 0 };

static char g_out[16384];
static int g_outLen;
static int g_failures;
static int g_checks;
static const char *g_test = "";
/* TEST-11: the folder of pnou_test.cfg, and of the result files. In a NATIVE run (AGT-60) there is
 * no host0:, and the harness puts the files in the runner folder. */
static const char *const kDirs[] = { "host0:/", "ms0:/PSP/GAME/PNOURUN/" };
static const char *g_dir = "host0:/";

static SceUID open_in_dir(const char *dir, const char *name, int flags) {
	char path[96];
	snprintf(path, sizeof(path), "%s%s", dir, name);
	return sceIoOpen(path, flags, 0777);
}

static void emit(const char *s) {
	const int n = (int)strlen(s);
	if (g_outLen + n < (int)sizeof(g_out)) {
		memcpy(g_out + g_outLen, s, n);
		g_outLen += n;
	}
	printf("%s", s);
}

void pt_init(const char *module) {
	SceUID fd = -1;
	for (unsigned i = 0; i < sizeof(kDirs) / sizeof(kDirs[0]) && fd < 0; i++) {
		fd = open_in_dir(kDirs[i], "pnou_test.cfg", PSP_O_RDONLY);
		if (fd >= 0) g_dir = kDirs[i];
	}
	if (fd >= 0) {
		char buf[512];
		const int n = sceIoRead(fd, buf, sizeof(buf) - 1);
		sceIoClose(fd);
		buf[n > 0 ? n : 0] = 0;
		for (char *line = strtok(buf, "\r\n"); line; line = strtok(NULL, "\r\n")) {
			if (strncmp(line, "peer=", 5) == 0) {
				strncpy(pt_cfg.peer, line + 5, sizeof(pt_cfg.peer) - 1);
			} else if (strncmp(line, "base=", 5) == 0) {
				pt_cfg.base = atoi(line + 5);
			} else if (strncmp(line, "utility=", 8) == 0) {
				pt_cfg.utility = atoi(line + 8);
			}
		}
	}
	if (pt_cfg.utility) {
		/* Load the network libraries before any call: cap_pure uses them without net_up(). The
		 * kernel links the imports of this module when the libraries register. With Component A,
		 * these loads go to usbnet.prx (SHIM-06). */
		sceUtilityLoadNetModule(PSP_NET_MODULE_COMMON);
		sceUtilityLoadNetModule(PSP_NET_MODULE_INET);
	}
	char line[96];
	snprintf(line, sizeof(line), "[MODULE] %s\n", module);
	emit(line);
}

void pt_test(const char *name, const char *req) {
	char line[160];
	g_test = name;
	snprintf(line, sizeof(line), "[TEST] %s %s\n", name, req);
	emit(line);
}

void pt_result(const char *fmt, ...) {
	char line[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line) - 1, fmt, ap);
	va_end(ap);
	strcat(line, "\n");
	emit(line);
}

static const char *base_name(const char *path) {
	const char *s = strrchr(path, '/');
	return s ? s + 1 : path;
}

void pt_check(int ok, const char *file, int line, const char *expr) {
	g_checks++;
	if (!ok) {
		char buf[256];
		g_failures++;
		snprintf(buf, sizeof(buf), "[FAIL] %s %s:%d %s\n", g_test, base_name(file), line, expr);
		emit(buf);
	}
}

void pt_check_eq(long a, long b, const char *file, int line, const char *ea, const char *eb) {
	g_checks++;
	if (a != b) {
		char buf[320];
		g_failures++;
		snprintf(buf, sizeof(buf), "[FAIL] %s %s:%d %s == %s (%ld vs %ld, 0x%08lx vs 0x%08lx)\n",
			g_test, base_name(file), line, ea, eb, a, b, (unsigned long)a, (unsigned long)b);
		emit(buf);
	}
}

int pt_finish(void) {
	char line[96];
	snprintf(line, sizeof(line), "[DONE] %d checks, %d failed\n", g_checks, g_failures);
	emit(line);
	SceUID fd = open_in_dir(g_dir, "__testoutput.txt", PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC);
	if (fd >= 0) {
		sceIoWrite(fd, g_out, g_outLen);
		sceIoClose(fd);
	}
	fd = open_in_dir(g_dir, "__testfinish.txt", PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC);
	if (fd >= 0) {
		sceIoWrite(fd, "1", 1);
		sceIoClose(fd);
	}
	if (pt_cfg.utility) {
		sceUtilityUnloadNetModule(PSP_NET_MODULE_INET);
		sceUtilityUnloadNetModule(PSP_NET_MODULE_COMMON);
	}
	return g_failures;
}

int net_up(int timeout_ms) {
	sceNetInit(0x20000, 0x20, 0x1000, 0x20, 0x1000);
	sceNetInetInit();
	sceNetApctlInit(0x1600, 42);
	sceNetApctlConnect(1);
	for (int t = 0; t < timeout_ms; t += 50) {
		int state = 0;
		if (sceNetApctlGetState(&state) == 0 && state == 4) {
			return 0;
		}
		sceKernelDelayThread(50000);
	}
	return -1;
}

void net_down(void) {
	sceNetApctlDisconnect();
	sceKernelDelayThread(100000);
	sceNetApctlTerm();
	sceNetInetTerm();
	sceNetTerm();
}

void pt_peer_addr(void *sockaddr16, int offset) {
	u8 *sa = sockaddr16;
	memset(sa, 0, 16);
	sa[0] = 16;
	sa[1] = 2;  /* AF_INET */
	const u16 port = (u16)(pt_cfg.base + offset);
	sa[2] = (u8)(port >> 8);
	sa[3] = (u8)port;
	sceNetInetInetAton(pt_cfg.peer, (void *)(sa + 4));
}
