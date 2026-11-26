/*
 * PSPLINK backend (B1p, DOC-65 section 3): the psp-nou byte stream on usbhostfs async channel 5.
 * usbhostfs_pc forwards channel N to TCP port 10000 + N, where psp-nou-host connects (DEV-08).
 *
 * The usbhostfs functions are found at run time (DEV-04): B-k loads and runs without PSPLINK.
 * Their NIDs are the SHA-1 NIDs that psp-build-exports makes from the names in usbhostfs/exports.exp.
 */
#include <pspkernel.h>
#include <string.h>
#include <systemctrl.h>

#include "backend.h"
#include "pnou_proto.h"

/* psplinkusb usbhostfs/usbasync.h */
#define MAX_ASYNC_BUFFER 4096
struct AsyncEndpoint {
	unsigned char buffer[MAX_ASYNC_BUFFER];
	int read_pos;
	int write_pos;
	int size;
};

#define NID_usbAsyncRegister        0x75246D41
#define NID_usbAsyncUnregister      0x587DDEDA
#define NID_usbAsyncReadWithTimeout 0xE4C00162
#define NID_usbAsyncWrite           0x5D1F19A0
#define NID_usbAsyncFlush           0x89D91015

static int (*p_register)(unsigned int chan, struct AsyncEndpoint *endp);
static int (*p_unregister)(unsigned int chan);
static int (*p_read)(unsigned int chan, unsigned char *data, int len, int timeout);
static int (*p_write)(unsigned int chan, const void *data, int len);
static void (*p_flush)(unsigned int chan);

/* usbhostfs keeps a pointer to the endpoint: it must live as long as the registration. */
static struct AsyncEndpoint g_endpoint;
static int g_registered;

static u32 find(u32 nid) {
	return sctrlHENFindFunction("USBHostFS", "USBHostFS_driver", nid);
}

int pnou_psplink_present(void) {
	return find(NID_usbAsyncWrite) != 0;
}

static int psplink_open(void) {
	p_register = (void *)find(NID_usbAsyncRegister);
	p_unregister = (void *)find(NID_usbAsyncUnregister);
	p_read = (void *)find(NID_usbAsyncReadWithTimeout);
	p_write = (void *)find(NID_usbAsyncWrite);
	p_flush = (void *)find(NID_usbAsyncFlush);
	if (!p_register || !p_unregister || !p_read || !p_write || !p_flush) {
		return -1;
	}
	memset(&g_endpoint, 0, sizeof(g_endpoint));
	if (p_register(PNOU_PSPLINK_CHANNEL, &g_endpoint) != PNOU_PSPLINK_CHANNEL) {
		return -2;  /* Channel 5 is in use (DEV-05). */
	}
	g_registered = 1;
	p_flush(PNOU_PSPLINK_CHANNEL);
	return 0;
}

static void psplink_close(void) {
	if (g_registered) {
		p_unregister(PNOU_PSPLINK_CHANNEL);  /* DEV-24 */
		g_registered = 0;
	}
}

static int psplink_write(const void *data, int len) {
	/* usbAsyncWrite blocks until each 504-byte chunk is sent. It returns -1 if the PC is not
	 * connected. The caller holds the send lock: chunks of two messages must not mix. */
	const u8 *p = data;
	while (len > 0) {
		int n = p_write(PNOU_PSPLINK_CHANNEL, p, len);
		if (n <= 0) {
			return -1;
		}
		p += n;
		len -= n;
	}
	return 0;
}

static int psplink_read(void *buf, int max, int timeout_us) {
	/* Returns -1 on timeout and on error. Both mean "no data now" here: a stopped link is found
	 * by the PING timer (DEV-09). */
	int n = p_read(PNOU_PSPLINK_CHANNEL, buf, max, timeout_us);
	return n > 0 ? n : 0;
}

const pnou_backend pnou_backend_psplink = {
	"psplink", 1, PNOU_PSPLINK_PAYLOAD, 1,
	psplink_open, psplink_close, psplink_write, psplink_read,
};
