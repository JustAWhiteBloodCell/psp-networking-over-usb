/* usbnet.prx core: module start, the RPC helper, per-thread errno, logging. */
#include <pspkernel.h>

#include "mini.h"
#include "usbnet.h"

PSP_MODULE_INFO("usbnet", 0, 1, 0);

/* ---- errno table (UNET-40 to UNET-42) ---- */

#define ERRNO_SLOTS 64

typedef struct errno_entry {
	SceUID thid;
	int err;
	u32 stamp;
} errno_entry;

static errno_entry g_errno[ERRNO_SLOTS];
static u32 g_stamp;
static SceUID g_errnoLock = -1;

/* Exports can run before main() (the crt0 start thread): make the lock at first use. */
static void ensure_lock(void) {
	if (g_errnoLock < 0) {
		g_errnoLock = sceKernelCreateSema("usbnet_errno", 0, 1, 1, NULL);
	}
}

static errno_entry *find_entry(SceUID thid, int create) {
	errno_entry *oldest = &g_errno[0];
	for (int i = 0; i < ERRNO_SLOTS; i++) {
		if (g_errno[i].thid == thid) {
			return &g_errno[i];
		}
		if (g_errno[i].stamp < oldest->stamp) {
			oldest = &g_errno[i];
		}
	}
	if (!create) {
		return NULL;
	}
	/* Free entries have stamp 0, so they are the oldest. UNET-42: else reuse the oldest. */
	oldest->thid = thid;
	oldest->err = 0;
	return oldest;
}

void usbnet_set_errno(int err) {
	if (err == PNOU_ERR_KEEP) {
		return;
	}
	const SceUID thid = sceKernelGetThreadId();
	ensure_lock();
	sceKernelWaitSema(g_errnoLock, 1, NULL);
	errno_entry *e = find_entry(thid, 1);
	e->err = err;
	e->stamp = ++g_stamp;
	sceKernelSignalSema(g_errnoLock, 1);
}

int usbnet_get_errno(int *found) {
	const SceUID thid = sceKernelGetThreadId();
	ensure_lock();
	sceKernelWaitSema(g_errnoLock, 1, NULL);
	errno_entry *e = find_entry(thid, 0);
	const int err = e ? e->err : 0;
	sceKernelSignalSema(g_errnoLock, 1);
	*found = e != NULL;
	return err;
}

void usbnet_clear_thread(SceUID thid) {
	ensure_lock();
	sceKernelWaitSema(g_errnoLock, 1, NULL);
	errno_entry *e = find_entry(thid, 0);
	if (e) {
		memset(e, 0, sizeof(*e));
	}
	sceKernelSignalSema(g_errnoLock, 1);
}

void usbnet_clear_all_errno(void) {
	ensure_lock();
	sceKernelWaitSema(g_errnoLock, 1, NULL);
	memset(g_errno, 0, sizeof(g_errno));
	sceKernelSignalSema(g_errnoLock, 1);
}

/* ---- link helpers ---- */

void usbnet_get_info(pnou_link_info *out) {
	if (pnouLinkGetInfo(out) != 0) {
		/* B-k is not loaded: its import stub returns an error. No session. */
		memset(out, 0, sizeof(*out));
		out->user_top = 0x0A000000;
	}
}

u32 usbnet_max_payload(void) {
	pnou_link_info info;
	usbnet_get_info(&info);
	return info.max_payload ? info.max_payload : PNOU_MIN_PAYLOAD;
}

static u32 g_userTop = 0x0A000000;

int usbnet_uptr(const void *p, u32 len) {
	if (len == 0) {
		return 1;
	}
#ifdef PNOU_SIM
	return p != NULL;  /* Host simulation (tests/sim): no PSP memory map. */
#else
	const u32 a = (u32)(uintptr_t)p;
	return a >= 0x08800000 && a < g_userTop && len <= g_userTop - a;
#endif
}

int usbnet_rpc_raw(u8 type, const void *req, u32 req_len, const void *data, u32 data_len,
	u32 head_extra, void *tail, u32 tail_max, usbnet_result *res, u32 *seq_out) {
	pnou_rpc_args a;
	memset(&a, 0, sizeof(a));
	memset(res, 0, sizeof(*res));
	a.type = type;
	a.req = req;
	a.req_len = req_len;
	a.data = data;
	a.data_len = data_len;
	a.head = res->head;
	a.head_max = sizeof(pnou_reply) + head_extra;
	a.tail = tail;
	a.tail_max = tail ? tail_max : 0;
	const int r = pnouLinkRpc(&a);
	if (seq_out) *seq_out = a.seq;
	res->head_len = a.head_len;
	res->tail_len = a.tail_len;
	if (r != 0) {
		return r;
	}
	if (a.head_len < sizeof(pnou_reply)) {
		return PNOU_LINK_E_DOWN;
	}
	pnou_reply rep;
	memcpy(&rep, res->head, sizeof(rep));
	res->ret = rep.ret;
	res->err = rep.err;
	return 0;
}

int usbnet_rpc(u8 type, const void *req, u32 req_len, const void *data, u32 data_len,
	u32 head_extra, void *tail, u32 tail_max, usbnet_result *res) {
	const int r = usbnet_rpc_raw(type, req, req_len, data, data_len, head_extra, tail, tail_max, res, NULL);
	if (r == PNOU_LINK_E_FAULT) {
		res->ret = -1;
		res->err = PSP_EFAULT;      /* UNET-61 */
	} else if (r == PNOU_LINK_E_SIZE) {
		res->ret = -1;
		res->err = PSP_EMSGSIZE;
	} else if (r != 0) {
		res->ret = -1;
		res->err = PSP_ENETDOWN;    /* WIRE-62, UNET-25 */
	}
	usbnet_set_errno(res->err);
	return res->ret;
}

/* ---- logging ---- */

void usbnet_log(u32 level, const char *fmt, ...) {
	char buf[160];
	va_list ap;
	va_start(ap, fmt);
	mini_vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	pnouLinkLog(level, PNOU_SRC_B, buf);
}

int usbnet_unimplemented(const char *lib, const char *name, u32 nid) {
	usbnet_log(PNOU_LOG_WARN, "usbnet: %s %s (NID 0x%08lX) is not implemented", lib, name, (unsigned long)nid);
	return (int)SCE_KERNEL_ERROR_UNSUP;  /* UNET-03 */
}

/* ---- module ---- */

int module_start(SceSize args, void *argp) {
	ensure_lock();
	pnou_link_info info;
	usbnet_get_info(&info);
	g_userTop = info.user_top ? info.user_top : 0x0A000000;
	usbnet_log(PNOU_LOG_INFO, "usbnet: started, link mode %lu, session %lu",
		(unsigned long)info.link_mode, (unsigned long)info.session_up);
	return 0;
}

int module_stop(SceSize args, void *argp) {
	usbnet_apctl_stop();
	if (g_errnoLock >= 0) {
		sceKernelDeleteSema(g_errnoLock);
	}
	return 0;
}
