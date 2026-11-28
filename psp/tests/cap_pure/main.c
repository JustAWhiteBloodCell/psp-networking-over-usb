/*
 * CAP-17: pure local functions (UNET-30, DEC-08). No network needed: this module runs on all
 * three targets (DOC-60 section 3). Cases from PPSSPP's InetParseAton and pspautotests net/inet/addr.
 *
 * The firmware pton and ntop fail with errno 0x80410101 before sceNetInetInit (psp-wlan,
 * 2026-11-27). So the module initializes the libraries, but does not connect.
 */
#include <pspkernel.h>
#include <pspnet.h>
#include <pspnet_inet.h>
#include <string.h>

#include "pnoutest.h"

PSP_MODULE_INFO("pnou_test_pure", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER);
PSP_HEAP_SIZE_KB(256);

static void aton(const char *s) {
	unsigned char b[4] = { 0xEE, 0xEE, 0xEE, 0xEE };
	const int r = sceNetInetInetAton(s, b);
	pt_result("aton(\"%s\") = %d %u.%u.%u.%u", s, r, b[0], b[1], b[2], b[3]);
}

int main(int argc, char *argv[]) {
	pt_init("cap_pure");
	sceNetInit(0x20000, 0x20, 0x1000, 0x20, 0x1000);
	sceNetInetInit();

	TEST("aton_forms", "UNET-30");
	aton("1.2.3.4");
	aton("1.2.3.4 ");
	aton("1.2.3");
	aton("16909060");
	aton("0x7f.1");
	aton("010.0.0.1");
	aton("256.1.1.1");
	aton("1.2.3.4.5");
	aton("");
	aton("abc");

	TEST("inet_addr", "UNET-30");
	pt_result("addr(\"10.0.0.1\") = 0x%08x", (unsigned)sceNetInetInetAddr("10.0.0.1"));
	pt_result("addr(\"bad\") = 0x%08x", (unsigned)sceNetInetInetAddr("bad"));

	TEST("pton", "UNET-30");
	unsigned char b[4] = { 0 };
	pt_result("pton(\"192.168.1.20\") = %d", sceNetInetInetPton(2, "192.168.1.20", b));
	pt_result("bytes %u.%u.%u.%u", b[0], b[1], b[2], b[3]);
	pt_result("pton(\"01.2.3.4\") = %d", sceNetInetInetPton(2, "01.2.3.4", b));
	pt_result("pton(\"1.2.3\") = %d", sceNetInetInetPton(2, "1.2.3", b));
	const int r6 = sceNetInetInetPton(24, "::1", b);
	pt_result("pton(AF_INET6) = %d errno %d", r6, sceNetInetGetErrno());

	TEST("ntop", "UNET-30");
	const unsigned char src[4] = { 10, 200, 3, 4 };
	char out[16];
	memset(out, 'x', sizeof(out));
	const char *p = sceNetInetInetNtop(2, src, out, sizeof(out));
	pt_result("ntop = %s %s", p == out ? "dst" : "0", p ? out : "");
	p = sceNetInetInetNtop(2, src, out, 5);
	pt_result("ntop small = %s errno %d", p ? "dst" : "0", sceNetInetGetErrno());

	TEST("ether", "UNET-30");
	const unsigned char mac[6] = { 0x00, 0x1a, 0x2b, 0xc3, 0xd4, 0xff };
	char macs[18];
	sceNetEtherNtostr((unsigned char *)mac, macs);
	pt_result("ntostr = %s", macs);
	unsigned char back[6] = { 0 };
	sceNetEtherStrton(macs, back);
	CHECK(memcmp(mac, back, 6) == 0);

	sceNetInetTerm();
	sceNetTerm();
	PT_EXIT(pt_finish() ? 1 : 0);
}
