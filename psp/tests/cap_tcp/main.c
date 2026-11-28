/*
 * CAP-06 and CAP-08: TCP client calls and blocking (TEST-22, TEST-23 on the PSP). Needs pnou-peer.
 */
#include <pspkernel.h>
#include <pspnet.h>
#include <pspnet_inet.h>
#include <psprtc.h>
#include <string.h>

#include "pnoutest.h"

PSP_MODULE_INFO("pnou_test_tcp", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER);
PSP_HEAP_SIZE_KB(512);

#define SOL_SOCKET_PSP 0xFFFF
#define SO_RCVTIMEO_PSP 0x1006

static int tcp_to(int offset) {
	unsigned char sa[16];
	pt_peer_addr(sa, offset);
	const int s = sceNetInetSocket(2, 1, 0);
	const int r = sceNetInetConnect(s, (struct sockaddr *)sa, 16);
	if (r < 0) {
		pt_result("connect to +%d failed: errno %d", offset, sceNetInetGetErrno());
	}
	return s;
}

static int recv_all(int s, void *buf, int n) {
	int got = 0;
	while (got < n) {
		const int r = (int)sceNetInetRecv(s, (char *)buf + got, n - got, 0);
		if (r <= 0) break;
		got += r;
	}
	return got;
}

static unsigned char g_big[100000];

int main(int argc, char *argv[]) {
	pt_init("cap_tcp");
	if (net_up(10000) < 0) {
		pt_result("net_up failed");
		PT_EXIT(pt_finish());
	}

	TEST("echo", "TEST-22");
	int s = tcp_to(0);
	CHECK_EQ((int)sceNetInetSend(s, "hello psp", 9, 0), 9);
	char buf[32] = { 0 };
	CHECK_EQ(recv_all(s, buf, 9), 9);
	pt_result("echo = %s", buf);
	CHECK_EQ(sceNetInetClose(s), 0);

	TEST("source_100k", "WIRE-51 UNET-32");
	s = tcp_to(1);
	const unsigned int n = sizeof(g_big);
	sceNetInetSend(s, &n, 4, 0);
	const int got = recv_all(s, g_big, sizeof(g_big));
	unsigned int sum = 0;
	for (int i = 0; i < got; i++) sum = sum * 31 + g_big[i];
	pt_result("got %d bytes, sum 0x%08x", got, sum);
	CHECK_EQ((int)sceNetInetRecv(s, buf, 1, 0), 0);  /* EOF */
	sceNetInetClose(s);

	TEST("sink_60k", "UNET-31 HOST-46");
	s = tcp_to(2);
	memset(g_big, 'z', 60000);
	pt_result("send = %d", (int)sceNetInetSend(s, g_big, 60000, 0));
	sceNetInetShutdown(s, 1);
	unsigned int count[2] = { 0, 0 };
	recv_all(s, count, 8);
	pt_result("sink counted %u", count[0]);
	sceNetInetClose(s);

	TEST("refused", "XLAT-50");
	unsigned char sa[16];
	pt_peer_addr(sa, 99);  /* No service on base + 99 */
	s = sceNetInetSocket(2, 1, 0);
	const int rc = sceNetInetConnect(s, (struct sockaddr *)sa, 16);
	pt_result("connect = %d errno %d", rc, sceNetInetGetErrno());  /* Two statements: C does not fix the order of arguments. */
	sceNetInetClose(s);

	TEST("rcvtimeo", "TEST-23 XLAT-44");
	s = tcp_to(0);
	unsigned int tmo = 250000;
	CHECK_EQ(sceNetInetSetsockopt(s, SOL_SOCKET_PSP, SO_RCVTIMEO_PSP, &tmo, 4), 0);
	unsigned int ticks = 0;
	socklen_t len = 4;
	sceNetInetGetsockopt(s, SOL_SOCKET_PSP, SO_RCVTIMEO_PSP, &ticks, &len);
	pt_result("rcvtimeo reads %u", ticks);
	u64 t0, t1;
	sceRtcGetCurrentTick(&t0);
	const int r = (int)sceNetInetRecv(s, buf, 10, 0);
	const int e = sceNetInetGetErrno();
	sceRtcGetCurrentTick(&t1);
	const int ms = (int)((t1 - t0) / 1000);
	pt_result("recv = %d errno %d, time in 230..400 ms = %d", r, e, ms >= 230 && ms <= 400);
	sceNetInetClose(s);

	net_down();
	PT_EXIT(pt_finish() ? 1 : 0);
}
