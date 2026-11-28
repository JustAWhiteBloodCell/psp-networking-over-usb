/*
 * CAP-05: apctl state machine and info (TEST-42, UNET-50 to UNET-54, DOC-30 6.3).
 * On psp-wlan the event list has more entries (SCANNING, ...): see the permitted list (TEST-08).
 */
#include <pspkernel.h>
#include <pspnet.h>
#include <pspnet_apctl.h>
#include <pspnet_inet.h>
#include <string.h>

#include "pnoutest.h"

PSP_MODULE_INFO("pnou_test_apctl", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER);
PSP_HEAP_SIZE_KB(256);

static int g_events[32][4];
static volatile int g_count;

static void handler(int oldState, int newState, int event, int error, void *arg) {
	if (g_count < 32) {
		g_events[g_count][0] = oldState;
		g_events[g_count][1] = newState;
		g_events[g_count][2] = event;
		g_events[g_count][3] = error;
		g_count++;
	}
}

int main(int argc, char *argv[]) {
	pt_init("cap_apctl");
	sceNetInit(0x20000, 0x20, 0x1000, 0x20, 0x1000);
	sceNetInetInit();

	TEST("init_twice", "DOC-30 5.4");
	CHECK_EQ(sceNetApctlInit(0x1600, 42), 0);
	pt_result("second init = 0x%08x", (unsigned)sceNetApctlInit(0x1600, 42));

	TEST("handlers", "UNET-50");
	const int h1 = sceNetApctlAddHandler(handler, NULL);
	pt_result("add = %d", h1);
	pt_result("del bad id 100 = 0x%08x", (unsigned)sceNetApctlDelHandler(100));

	TEST("connect_sequence", "TEST-42");
	int state = -1;
	sceNetApctlGetState(&state);
	pt_result("state before = %d", state);
	CHECK_EQ(sceNetApctlConnect(1), 0);
	pt_result("connect again = 0x%08x", (unsigned)sceNetApctlConnect(1));
	for (int i = 0; i < 200 && state != 4; i++) {
		sceKernelDelayThread(50000);
		sceNetApctlGetState(&state);
	}
	pt_result("state after = %d", state);
	sceKernelDelayThread(100000);
	for (int i = 0; i < g_count; i++) {
		pt_result("event %d -> %d, event %d, error 0x%08x", g_events[i][0], g_events[i][1], g_events[i][2], (unsigned)g_events[i][3]);
	}

	TEST("info", "DOC-30 6.3");
	union SceNetApctlInfo info;
	memset(&info, 0, sizeof(info));
	CHECK_EQ(sceNetApctlGetInfo(PSP_NET_APCTL_INFO_IP, &info), 0);
	pt_result("ip has 3 dots = %d", (strchr(info.ip, '.') && strchr(strchr(strchr(info.ip, '.') + 1, '.') + 1, '.')) ? 1 : 0);
	memset(&info, 0, sizeof(info));
	CHECK_EQ(sceNetApctlGetInfo(PSP_NET_APCTL_INFO_SECURITY_TYPE, &info), 0);
	pt_result("bad code = 0x%08x", (unsigned)sceNetApctlGetInfo(99, &info));

	TEST("disconnect", "DOC-30 6.2");
	g_count = 0;
	CHECK_EQ(sceNetApctlDisconnect(), 0);
	for (int i = 0; i < 40 && state != 0; i++) {
		sceKernelDelayThread(50000);
		sceNetApctlGetState(&state);
	}
	sceKernelDelayThread(100000);
	pt_result("state = %d", state);
	for (int i = 0; i < g_count; i++) {
		pt_result("event %d -> %d, event %d", g_events[i][0], g_events[i][1], g_events[i][2]);
	}

	sceNetApctlDelHandler(h1);
	sceNetApctlTerm();
	pt_result("state after term = 0x%08x", (unsigned)sceNetApctlGetState(&state));
	sceNetInetTerm();
	sceNetTerm();
	PT_EXIT(pt_finish() ? 1 : 0);
}
