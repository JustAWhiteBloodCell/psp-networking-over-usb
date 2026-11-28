/*
 * CAP-20: speed (TEST-47, RISK-09, Q-11). Needs pnou-peer.
 * The speed values change from run to run: they are on "speed:" lines, which
 * tests/expected/cap_speed.permitted removes from the compare (TEST-08).
 */
#include <pspkernel.h>
#include <pspnet.h>
#include <pspnet_inet.h>
#include <psprtc.h>
#include <string.h>

#include "pnoutest.h"

PSP_MODULE_INFO("pnou_test_speed", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER);
PSP_HEAP_SIZE_KB(512);

#define RECV_BYTES (50u << 20)  /* TEST-47: 50 MiB */
#define SEND_BYTES (10u << 20)
#define PINGS      200

static unsigned char g_buf[65536];

static int tcp_to(int offset) {
	unsigned char sa[16];
	pt_peer_addr(sa, offset);
	const int s = sceNetInetSocket(2, 1, 0);
	if (sceNetInetConnect(s, (struct sockaddr *)sa, 16) < 0) {
		pt_result("connect to +%d failed: errno %d", offset, sceNetInetGetErrno());
	}
	return s;
}

static u64 now_us(void) {
	u64 t;
	sceRtcGetCurrentTick(&t);  /* 1 tick = 1 us */
	return t;
}

/* KiB/s with no 64-bit division by a big value in printf. */
static unsigned kib_s(u32 bytes, u64 us) {
	return us ? (unsigned)(((u64)bytes * 1000000u / 1024u) / us) : 0;
}

int main(int argc, char *argv[]) {
	pt_init("cap_speed");
	if (net_up(10000) < 0) {
		pt_result("net_up failed");
		PT_EXIT(pt_finish());
	}

	TEST("recv_50m", "TEST-47");
	int s = tcp_to(1);  /* tcp-source: byte k of the stream is k & 0xFF */
	const u32 n = RECV_BYTES;
	sceNetInetSend(s, &n, 4, 0);
	u32 got = 0, bad = 0;
	const u64 t0 = now_us();
	while (got < n) {
		const int r = (int)sceNetInetRecv(s, g_buf, sizeof(g_buf), 0);
		if (r <= 0) break;
		for (int i = 0; i < r; i++) bad += g_buf[i] != (unsigned char)(got + i);
		got += r;
	}
	const u64 t1 = now_us();
	pt_result("got %u of %u bytes, %u bad", (unsigned)got, (unsigned)n, (unsigned)bad);
	CHECK_EQ(got, n);
	CHECK_EQ(bad, 0);
	pt_result("speed: recv %u KiB/s in %u ms", kib_s(got, t1 - t0), (unsigned)((t1 - t0) / 1000));
	sceNetInetClose(s);

	TEST("send_10m", "TEST-47");
	s = tcp_to(2);  /* tcp-sink: counts, then sends the count when the PSP shuts down */
	memset(g_buf, 'z', sizeof(g_buf));
	u32 sent = 0;
	const u64 t2 = now_us();
	while (sent < SEND_BYTES) {
		const int r = (int)sceNetInetSend(s, g_buf, sizeof(g_buf), 0);
		if (r <= 0) break;
		sent += r;
	}
	sceNetInetShutdown(s, 1);
	unsigned int count[2] = { 0, 0 };
	int cg = 0;
	while (cg < 8) {
		const int r = (int)sceNetInetRecv(s, (char *)count + cg, 8 - cg, 0);
		if (r <= 0) break;
		cg += r;
	}
	const u64 t3 = now_us();
	pt_result("sent %u, sink counted %u", (unsigned)sent, count[0]);
	CHECK_EQ(count[0], SEND_BYTES);
	pt_result("speed: send %u KiB/s in %u ms", kib_s(sent, t3 - t2), (unsigned)((t3 - t2) / 1000));
	sceNetInetClose(s);

	TEST("ping_pong", "RISK-09");
	s = tcp_to(0);  /* tcp-echo */
	int ok = 0;
	u32 worst = 0;
	const u64 t4 = now_us();
	for (int i = 0; i < PINGS; i++) {
		const u64 a = now_us();
		char c = (char)i, e = 0;
		if (sceNetInetSend(s, &c, 1, 0) != 1 || sceNetInetRecv(s, &e, 1, 0) != 1) break;
		const u32 d = (u32)(now_us() - a);
		if (d > worst) worst = d;
		ok += e == c;
	}
	const u64 t5 = now_us();
	pt_result("%d of %d echoes", ok, PINGS);
	CHECK_EQ(ok, PINGS);
	pt_result("speed: round trip avg %u us, worst %u us", (unsigned)((t5 - t4) / PINGS), (unsigned)worst);
	sceNetInetClose(s);

	net_down();
	PT_EXIT(pt_finish() ? 1 : 0);
}
