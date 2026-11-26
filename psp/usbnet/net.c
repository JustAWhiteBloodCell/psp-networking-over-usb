/* sceNet (DOC-30 section 5.3). All local, as PPSSPP sceNet.cpp does it. */
#include <pspkernel.h>
#include <pspwlan.h>

#include "mini.h"
#include "usbnet.h"

typedef struct SceNetMallocStat {
	u32 pool;
	u32 maximum;
	u32 free;
} SceNetMallocStat;

static int g_netInited;
static SceNetMallocStat g_mallocStat;

int sceNetInit(int poolSize, int calloutPri, int calloutStack, int netintrPri, int netintrStack) {
	if (poolSize == 0) {
		return (int)SCE_KERNEL_ERROR_ILLEGAL_MEMSIZE;
	}
	if (calloutPri < 0x08 || calloutPri > 0x77 || netintrPri < 0x08 || netintrPri > 0x77) {
		return (int)SCE_KERNEL_ERROR_ILLEGAL_PRIORITY;
	}
	/* 0x1FFE0 for a 0x20000 pool, as on the PSP (pspautotests net/inet/offline). */
	g_mallocStat.pool = (u32)poolSize - 0x20;
	g_mallocStat.maximum = 0x4050;
	g_mallocStat.free = g_mallocStat.pool;
	g_netInited = 1;
	return 0;
}

int sceNetTerm(void) {
	g_netInited = 0;
	return 0;
}

int sceNetFreeThreadinfo(int thid) {
	usbnet_clear_thread(thid);
	return 0;
}

int sceNetThreadAbort(int thid) {
	usbnet_clear_thread(thid);
	return 0;
}

void sceNetEtherNtostr(const u8 *mac, char *buf) {
	static const char hex[] = "0123456789abcdef";
	if (!usbnet_uptr(mac, 6) || !usbnet_uptr(buf, 18) || !mac || !buf) {
		return;
	}
	for (int i = 0; i < 6; i++) {
		buf[i * 3] = hex[mac[i] >> 4];
		buf[i * 3 + 1] = hex[mac[i] & 15];
		buf[i * 3 + 2] = i < 5 ? ':' : 0;
	}
}

static int hexdigit(int c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

void sceNetEtherStrton(const char *buf, u8 *mac) {
	if (!buf || !mac || !usbnet_uptr(mac, 6) || !usbnet_uptr(buf, 1)) {
		return;
	}
	/* As PPSSPP: six pairs of hex digits, one separator between pairs. It stops at the end of
	 * the string; PPSSPP can read past it there. */
	for (int i = 0; i < 6 && *buf; i++) {
		u8 value = 0;
		int c = hexdigit(*buf++);
		if (c >= 0) value |= c << 4;
		if (*buf) {
			c = hexdigit(*buf++);
			if (c >= 0) value |= c;
		}
		*mac++ = value;
		if (*buf == 0 || *buf++ == 0) break;
	}
}

int sceNetGetLocalEtherAddr(u8 *mac) {
	/* Fails until apctl has connected (pspautotests net/adhoc/apctlinit). */
	if (usbnet_apctl_state() < 4) {
		return (int)0x80410180;
	}
	if (!mac || !usbnet_uptr(mac, 6)) {
		return (int)0x80410103;
	}
	return sceWlanGetEtherAddr(mac);
}

int sceNetGetMallocStat(SceNetMallocStat *stat) {
	if (!stat || !usbnet_uptr(stat, sizeof(*stat))) {
		return (int)0x80410103;
	}
	*stat = g_mallocStat;
	return 0;
}
