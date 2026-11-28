/*
 * NATIVE backend (B1n, DOC-30 section 3): the psp-nou USB bus driver.
 *
 * The model is the PSPLINK usbhostfs driver (DEC-09): a USB driver registered with sceUsbbdRegister,
 * one vendor interface with bulk IN 0x81 and bulk OUT 0x02 (WIRE-01, WIRE-02).
 *
 * One message is one transfer (WIRE-05). max_payload is 16 KiB, not 64 KiB, for kernel memory
 * (RISK-03): 2 DMA buffers of 16 KiB + 16, and B-k's own buffers.
 *
 * The completion callbacks set event flags. read() hands out the data of the last OUT transfer in
 * pieces, then posts the next receive. write() waits for its IN transfer.
 *
 * NOT RUN ON A PSP YET (RISK-15). The host side and the protocol are tested with dummy_hcd
 * (DOC-60 L2u); this file is not.
 */
#include "backend.h"
#include "pnou_proto.h"

#ifdef PNOU_SIM
/* The host simulation uses sim_backend.c. */
static int native_open(void) { return -1; }
static void native_close(void) {}
static int native_write(const void *data, int len) { (void)data; (void)len; return -1; }
static int native_read(void *buf, int max, int timeout_us) { (void)buf; (void)max; (void)timeout_us; return -1; }
#else

#include <pspkernel.h>
#include <pspusb.h>
#include <pspusbbus.h>
#include <string.h>

/* The dev agent (DOC-66, AGT-02) compiles this file with its own PID and driver name. */
#ifndef PNOU_NATIVE_PID
#define PNOU_NATIVE_PID     PNOU_USB_PID_DEFAULT
#endif
#ifndef PNOU_NATIVE_DRIVER
#define PNOU_NATIVE_DRIVER  "PnouUsbDriver"
#endif
#define DRIVER_NAME   PNOU_NATIVE_DRIVER
#define PACKET_FS     64
#define PACKET_HS     512
#define BUF_SIZE      (PNOU_HDR_SIZE + PNOU_NATIVE_PAYLOAD)
#define BUF_ALLOC     ((BUF_SIZE + 63) & ~63)
#define SEND_TIMEOUT  2000000   /* us: the host always has a read posted (WIRE section 1) */

#define EVF_ATTACH    0x01
#define EVF_DETACH    0x02
#define EVF_RECV      0x04
#define EVF_SEND      0x08

/* ---- descriptors (WIRE-01 to WIRE-04) ---- */

static struct DeviceDescriptor g_devHi = {
	18, 1, 0x0200, 0, 0, 0, 64, PNOU_USB_VID, PNOU_NATIVE_PID, 0x0100, 0, 0, 0, 1
};
static struct ConfigDescriptor g_confHi = { 9, 2, 9 + 9 + 2 * 7, 1, 1, 0, 0xC0, 0 };
static struct InterfaceDescriptor g_intf = { 9, 4, 0, 0, 2, 0xFF, 0x00, 0x00, 0 };
static struct EndpointDescriptor g_epHi[2] = {
	{ 7, 5, 0x81, 2, PACKET_HS, 0 },
	{ 7, 5, 0x02, 2, PACKET_HS, 0 },
};
static struct DeviceDescriptor g_devFs = {
	18, 1, 0x0200, 0, 0, 0, 64, PNOU_USB_VID, PNOU_NATIVE_PID, 0x0100, 0, 0, 0, 1
};
static struct ConfigDescriptor g_confFs = { 9, 2, 9 + 9 + 2 * 7, 1, 1, 0, 0xC0, 0 };
static struct EndpointDescriptor g_epFs[2] = {
	{ 7, 5, 0x81, 2, PACKET_FS, 0 },
	{ 7, 5, 0x02, 2, PACKET_FS, 0 },
};

/* usbhostfs: "padding is required otherwise the USB hardware crashes". 64-byte aligned. */
static struct UsbData g_usbdata[2] __attribute__((aligned(64)));
static struct StringDescriptor g_str = { 8, 3, { 'p', 'n', 'o' } };
static struct UsbEndpoint g_endp[3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 2, 0, 0 } };
static struct UsbInterface g_intp = { 0xFFFFFFFF, 0, 1 };

/* ---- state ---- */

static u8 g_rxBuf[BUF_ALLOC] __attribute__((aligned(64)));  /* UNET-10 */
static u8 g_txBuf[BUF_ALLOC] __attribute__((aligned(64)));
static u8 g_txTail[64] __attribute__((aligned(64)));  /* WIRE-06: the last byte of a 64-multiple */
static struct UsbdDeviceReq g_rxReq, g_txReq;
static SceUID g_evf = -1;
static volatile int g_attached;
static volatile int g_rxPosted;
static volatile int g_rxDone;  /* UNET-19: a completed transfer is in g_rxBuf, not taken yet */
static int g_rxLen, g_rxPos;   /* data of the last OUT transfer that read() has not given yet */
static int g_registered, g_busStarted, g_drvStarted, g_activated;
static u32 g_sendTimeouts, g_sendErrors, g_sendReqErrors, g_lastRetcode;  /* diagnostics */

static int on_recv(struct UsbdDeviceReq *req, int a, int b) {
	g_rxPosted = 0;
	g_rxDone = 1;  /* g_rxBuf holds a transfer that read() has not taken yet */
	sceKernelSetEventFlag(g_evf, EVF_RECV);
	return 0;
}

static int on_send(struct UsbdDeviceReq *req, int a, int b) {
	sceKernelSetEventFlag(g_evf, EVF_SEND);
	return 0;
}

/* UNET-13: one receive is posted while attached and read() has no data left. Not while a
 * completed transfer waits in g_rxBuf: a new receive into the same buffer would lose it (UNET-19). */
static void post_recv(void) {
	if (!g_attached || g_rxPosted || g_rxDone) return;
	sceKernelDcacheWritebackInvalidateRange(g_rxBuf, BUF_ALLOC);  /* UNET-11 */
	memset(&g_rxReq, 0, sizeof(g_rxReq));
	g_rxReq.endp = &g_endp[2];
	g_rxReq.data = g_rxBuf;
	g_rxReq.size = BUF_SIZE;
	g_rxReq.func = on_recv;
	sceKernelClearEventFlag(g_evf, ~EVF_RECV);
	g_rxPosted = 1;
	if (sceUsbbdReqRecv(&g_rxReq) < 0) {
		g_rxPosted = 0;
	}
}

static int usb_request(int arg1, int arg2, struct DeviceRequest *req) {
	return -1;  /* No class or vendor requests: stall. */
}

static int usb_unknown(int arg1, int arg2, int arg3) {
	return 0;
}

static int usb_attach(int speed, void *arg2, void *arg3) {
	g_attached = 1;
	g_rxLen = g_rxPos = 0;
	g_rxPosted = 0;
	g_rxDone = 0;
	sceKernelClearEventFlag(g_evf, ~(EVF_DETACH | EVF_RECV | EVF_SEND));
	sceKernelSetEventFlag(g_evf, EVF_ATTACH);
	return 0;
}

static int usb_detach(int arg1, int arg2, int arg3) {
	g_attached = 0;
	g_rxPosted = 0;
	g_rxDone = 0;
	sceKernelClearEventFlag(g_evf, ~EVF_ATTACH);
	sceKernelSetEventFlag(g_evf, EVF_DETACH);  /* UNET-15 */
	return 0;
}

static void fill_usbdata(struct UsbData *u, const struct DeviceDescriptor *dev, const struct ConfigDescriptor *conf,
	const struct EndpointDescriptor *ep) {
	memset(u, 0, sizeof(*u));
	memcpy(u->devdesc, dev, sizeof(*dev));
	u->config.pconfdesc = &u->confdesc;
	u->config.pinterfaces = &u->interfaces;
	u->config.pinterdesc = &u->interdesc;
	u->config.pendp = u->endp;
	memcpy(u->confdesc.desc, conf, sizeof(*conf));
	u->confdesc.pinterfaces = &u->interfaces;
	u->interfaces.pinterdesc[0] = &u->interdesc;
	u->interfaces.intcount = 1;
	memcpy(u->interdesc.desc, &g_intf, sizeof(g_intf));
	u->interdesc.pendp = u->endp;
	memcpy(u->endp[0].desc, &ep[0], sizeof(ep[0]));
	memcpy(u->endp[1].desc, &ep[1], sizeof(ep[1]));
}

static int usb_start(int size, void *args) {
	fill_usbdata(&g_usbdata[0], &g_devHi, &g_confHi, g_epHi);
	fill_usbdata(&g_usbdata[1], &g_devFs, &g_confFs, g_epFs);
	return 0;
}

static int usb_stop(int size, void *args) {
	return 0;
}

static struct UsbDriver g_driver = {
	DRIVER_NAME, 3, g_endp, &g_intp,
	&g_usbdata[0].devdesc[0], &g_usbdata[0].config,
	&g_usbdata[1].devdesc[0], &g_usbdata[1].config,
	&g_str, usb_request, usb_unknown, usb_attach, usb_detach, 0, usb_start, usb_stop, NULL
};

/* ---- backend ---- */

static void native_close(void);

/* DOC-30 section 3, steps 1 to 4. The rx thread is B-k's. */
static int native_open(void) {
	g_evf = sceKernelCreateEventFlag("pnou_usb", PSP_EVENT_WAITMULTIPLE, 0, NULL);
	if (g_evf < 0) return -1;
	int r = sceUsbbdRegister(&g_driver);
	if (r < 0) goto fail;
	g_registered = 1;
	r = sceUsbStart(PSP_USBBUS_DRIVERNAME, 0, 0);
	if (r < 0) goto fail;
	g_busStarted = 1;
	r = sceUsbStart(DRIVER_NAME, 0, 0);
	if (r < 0) goto fail;  /* Another USB driver (PSPLINK, USB mode) has the port: RISK-02. */
	g_drvStarted = 1;
	r = sceUsbActivate(PNOU_NATIVE_PID);
	if (r < 0) goto fail;
	g_activated = 1;
	return 0;
fail:
	native_close();
	return r < 0 ? r : -1;
}

/* UNET-16: the reverse order. */
static void native_close(void) {
	if (g_attached) {
		sceUsbbdReqCancelAll(&g_endp[1]);
		sceUsbbdReqCancelAll(&g_endp[2]);
	}
	if (g_activated) sceUsbDeactivate(PNOU_NATIVE_PID);
	if (g_drvStarted) sceUsbStop(DRIVER_NAME, 0, 0);
	if (g_busStarted) sceUsbStop(PSP_USBBUS_DRIVERNAME, 0, 0);
	if (g_registered) sceUsbbdUnregister(&g_driver);
	g_activated = g_drvStarted = g_busStarted = g_registered = 0;
	g_attached = 0;
	if (g_evf >= 0) sceKernelDeleteEventFlag(g_evf);
	g_evf = -1;
}

static int send_one(const void *data, int len) {
	memset(&g_txReq, 0, sizeof(g_txReq));
	g_txReq.endp = &g_endp[1];
	g_txReq.data = (void *)data;
	g_txReq.size = len;
	g_txReq.func = on_send;
	sceKernelClearEventFlag(g_evf, ~EVF_SEND);
	const int q = sceUsbbdReqSend(&g_txReq);
	if (q < 0) {
		g_sendReqErrors++;
		g_lastRetcode = (u32)q;
		return -1;
	}
	u32 bits = 0;
	SceUInt timeout = SEND_TIMEOUT;
	if (sceKernelWaitEventFlag(g_evf, EVF_SEND | EVF_DETACH, PSP_EVENT_WAITOR, &bits, &timeout) < 0 || !(bits & EVF_SEND)) {
		g_sendTimeouts++;
		sceUsbbdReqCancelAll(&g_endp[1]);
		return -1;
	}
	if (g_txReq.retcode < 0) {
		g_sendErrors++;
		g_lastRetcode = (u32)g_txReq.retcode;
		return -1;
	}
	return 0;
}

/* B-k holds its send lock (UNET-12). */
static int native_write(const void *data, int len) {
	if (!g_attached || len <= 0 || len > BUF_SIZE) return -1;
	memcpy(g_txBuf, data, len);
	sceKernelDcacheWritebackRange(g_txBuf, (len + 63) & ~63);  /* UNET-11 */
	/* WIRE-06: a transfer that is a multiple of the packet size needs an end mark. The PSP refuses a
	 * zero-length request (sceUsbbdReqSend 0x80243002, seen on a PSP-1001 with 6.60). Thus such a
	 * message goes as two short transfers: len - 1 bytes, then 1 byte. Both host links split the
	 * byte stream with the message header (WIRE-70), so the split is not visible to them. A multiple
	 * of 64 covers both speeds (64 and 512). */
	if ((len & (PACKET_FS - 1)) == 0) {
		if (send_one(g_txBuf, len - 1) < 0) return -1;
		g_txTail[0] = g_txBuf[len - 1];  /* the DMA buffer must be 64-byte aligned */
		sceKernelDcacheWritebackRange(g_txTail, sizeof(g_txTail));
		return send_one(g_txTail, 1);
	}
	return send_one(g_txBuf, len);
}

static int native_read(void *buf, int max, int timeout_us) {
	if (g_rxPos < g_rxLen) {
		int n = g_rxLen - g_rxPos;
		if (n > max) n = max;
		memcpy(buf, g_rxBuf + g_rxPos, n);
		g_rxPos += n;
		if (g_rxPos >= g_rxLen) post_recv();
		return n;
	}
	if (!g_attached) {
		u32 bits = 0;
		SceUInt t = (SceUInt)timeout_us;
		if (sceKernelWaitEventFlag(g_evf, EVF_ATTACH, PSP_EVENT_WAITOR, &bits, &t) < 0) {
			return -1;  /* Not attached: B-k sees link loss and waits (DOC-30 3). */
		}
	}
	if (!g_rxDone) {
		post_recv();
		u32 bits = 0;
		SceUInt t = (SceUInt)timeout_us;
		if (sceKernelWaitEventFlag(g_evf, EVF_RECV | EVF_DETACH, PSP_EVENT_WAITOR, &bits, &t) < 0) {
			return 0;  /* timeout */
		}
		if (bits & EVF_DETACH) {
			sceKernelClearEventFlag(g_evf, ~EVF_DETACH);
			return -1;  /* UNET-15 */
		}
		if (!g_rxDone) return 0;
	}
	/* Take the completed transfer (UNET-19). */
	sceKernelClearEventFlag(g_evf, ~EVF_RECV);
	g_rxDone = 0;
	if (g_rxReq.retcode < 0 || g_rxReq.recvsize <= 0) {
		post_recv();
		return 0;  /* cancelled or empty (a ZLP) */
	}
	sceKernelDcacheInvalidateRange(g_rxBuf, BUF_ALLOC);
	g_rxLen = g_rxReq.recvsize;
	g_rxPos = 0;
	return native_read(buf, max, 0);
}

static void native_diag(u32 out[8]) {
	out[0] = (u32)g_attached;
	out[1] = (u32)g_rxPosted;
	out[2] = (u32)g_rxLen;
	out[3] = (u32)g_rxPos;
	out[4] = g_sendTimeouts;
	out[5] = g_sendErrors;
	out[6] = g_lastRetcode;
	out[7] = g_sendReqErrors;
}

#endif

#ifdef PNOU_SIM
static void native_diag(u32 out[8]) { for (int i = 0; i < 8; i++) out[i] = 0; }
#endif

const pnou_backend pnou_backend_native = {
	"native", 0, PNOU_NATIVE_PAYLOAD, 0,
	native_open, native_close, native_write, native_read, native_diag,
};
