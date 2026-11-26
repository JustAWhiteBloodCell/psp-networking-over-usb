/*
 * sceNetResolver (DOC-30 section 5.2). B-u keeps the contexts. The lookups are RES_NTOA and
 * RES_ATON on the host. Error codes follow PPSSPP sceNetResolver.cpp.
 */
#include <pspkernel.h>

#include "mini.h"
#include "usbnet.h"

#define RES_ERR_NOT_TERMINATED   0x80410401
#define RES_ERR_INVALID_PTR      0x80410403
#define RES_ERR_INVALID_BUFLEN   0x80410404
#define RES_ERR_ID_MAX           0x80410406
#define RES_ERR_BAD_ID           0x80410408
#define RES_ERR_CTX_BUSY         0x80410409
#define RES_ERR_ALREADY_STOPPED  0x8041040A
#define RES_ERR_STOPPED          0x8041040E
#define RES_ERR_INTERNAL         0x80410417
#define RES_ALREADY_INIT         0x80000020

#define MAX_CONTEXTS 32  /* Q-05 */

typedef struct context {
	int used;
	int id;
	volatile int running;
	volatile u32 seq;      /* seq of the running lookup, for Stop */
	/* Async lookup */
	SceUID thread;
	volatile int done;
	volatile int result;
	int reverse;
	char name[256];
	u32 addr;
	void *out;             /* in_addr* (NTOA) or name buffer (ATON) */
	u32 outLen;
	int timeout, retry;
} context;

static int g_inited;
static int g_nextId = 1;
static context g_ctx[MAX_CONTEXTS];

static context *find(int id) {
	for (int i = 0; i < MAX_CONTEXTS; i++) {
		if (g_ctx[i].used && g_ctx[i].id == id) return &g_ctx[i];
	}
	return NULL;
}

int sceNetResolverInit(void) {
	if (g_inited) return (int)RES_ALREADY_INIT;
	g_inited = 1;
	return 0;
}

int sceNetResolverTerm(void) {
	memset(g_ctx, 0, sizeof(g_ctx));
	g_inited = 0;
	return 0;
}

int sceNetResolverCreate(int *rid, void *buf, int buflen) {
	if (!rid || !usbnet_uptr(rid, 4)) return (int)RES_ERR_INVALID_PTR;
	if (!buf || !usbnet_uptr(buf, 1)) return (int)RES_ERR_INVALID_PTR;  /* A buffer is required. */
	if (buflen < 1) return (int)RES_ERR_INVALID_BUFLEN;
	for (int i = 0; i < MAX_CONTEXTS; i++) {
		if (!g_ctx[i].used) {
			memset(&g_ctx[i], 0, sizeof(context));
			g_ctx[i].used = 1;
			g_ctx[i].id = g_nextId++;
			*rid = g_ctx[i].id;
			return 0;
		}
	}
	return (int)RES_ERR_ID_MAX;
}

int sceNetResolverDelete(int rid) {
	context *c = find(rid);
	if (!c) return (int)RES_ERR_BAD_ID;
	if (c->running) return (int)RES_ERR_CTX_BUSY;
	c->used = 0;
	return 0;
}

/* One lookup. Returns 0 or an SCE resolver error. */
static int lookup(context *c, int reverse, const char *name, u32 addr, void *out, u32 outLen, int timeout, int retry) {
	usbnet_result r;
	int lr;
	c->running = 1;
	if (!reverse) {
		const u32 n = strnlen(name, 255);
		u8 req[sizeof(pnou_res_ntoa_req) + 256];
		pnou_res_ntoa_req q = { (u32)timeout, (u32)retry, n + 1 };
		memcpy(req, &q, sizeof(q));
		memcpy(req + sizeof(q), name, n);
		req[sizeof(q) + n] = 0;
		u32 seq;
		lr = usbnet_rpc_raw(PNOU_RES_NTOA, req, sizeof(q) + n + 1, NULL, 0, 4, NULL, 0, &r, &seq);
		c->seq = seq;
		if (lr == 0 && r.ret == 0 && r.head_len >= sizeof(pnou_reply) + 4) {
			memcpy(out, r.head + sizeof(pnou_reply), 4);
		}
	} else {
		pnou_res_aton_req q = { (u32)timeout, (u32)retry, addr, outLen };
		u8 nameBuf[260];
		u32 seq;
		lr = usbnet_rpc_raw(PNOU_RES_ATON, &q, sizeof(q), NULL, 0, 4, nameBuf, sizeof(nameBuf), &r, &seq);
		c->seq = seq;
		if (lr == 0 && r.ret == 0) {
			u32 len = 0;
			memcpy(&len, r.head + sizeof(pnou_reply), 4);
			if (len > outLen) len = outLen;
			if (len > r.tail_len) len = r.tail_len;
			memcpy(out, nameBuf, len);
		}
	}
	c->running = 0;
	c->seq = 0;
	if (lr == PNOU_LINK_E_CANCEL) return (int)RES_ERR_STOPPED;
	if (lr != 0) return (int)RES_ERR_INTERNAL;  /* WIRE-63 */
	return r.ret;
}

static int check_ntoa(int rid, const char *hostname, void *in_addr, context **out) {
	context *c = find(rid);
	if (!c) return (int)RES_ERR_BAD_ID;
	if (!hostname || !usbnet_uptr(hostname, 1) || !in_addr || !usbnet_uptr(in_addr, 4)) {
		return (int)RES_ERR_INVALID_PTR;
	}
	if (c->running) return (int)RES_ERR_CTX_BUSY;
	*out = c;
	return 0;
}

int sceNetResolverStartNtoA(int rid, const char *hostname, void *in_addr, int timeout, int retry) {
	context *c;
	const int e = check_ntoa(rid, hostname, in_addr, &c);
	if (e) return e;
	return lookup(c, 0, hostname, 0, in_addr, 4, timeout, retry);
}

int sceNetResolverStartAtoN(int rid, u32 addr, char *hostname, int hostnameLength, int timeout, int retry) {
	context *c = find(rid);
	if (!c) return (int)RES_ERR_BAD_ID;
	if (hostnameLength < 1) return (int)RES_ERR_INVALID_BUFLEN;
	if (!hostname || !usbnet_uptr(hostname, (u32)hostnameLength)) return (int)RES_ERR_INVALID_PTR;
	if (c->running) return (int)RES_ERR_CTX_BUSY;
	return lookup(c, 1, NULL, addr, hostname, (u32)hostnameLength, timeout, retry);
}

/* ---- async (Q-17: the PSP semantics of PollAsync and WaitAsync are not verified) ---- */

static int async_thread(SceSize args, void *argp) {
	context *c = *(context **)argp;
	c->result = lookup(c, c->reverse, c->name, c->addr, c->out, c->outLen, c->timeout, c->retry);
	c->done = 1;
	return sceKernelExitDeleteThread(0);
}

static int start_async(context *c) {
	c->done = 0;
	c->running = 1;
	c->thread = sceKernelCreateThread("SceNetResolverAsync", async_thread, 0x30, 0x1000, PSP_THREAD_ATTR_USER, NULL);
	if (c->thread < 0) {
		c->running = 0;
		return c->thread;
	}
	sceKernelStartThread(c->thread, sizeof(c), &c);
	return 0;
}

int sceNetResolverStartNtoAAsync(int rid, const char *hostname, void *in_addr, int timeout, int retry) {
	context *c;
	const int e = check_ntoa(rid, hostname, in_addr, &c);
	if (e) return e;
	strncpy(c->name, hostname, sizeof(c->name) - 1);
	c->name[sizeof(c->name) - 1] = 0;
	c->reverse = 0;
	c->out = in_addr;
	c->outLen = 4;
	c->timeout = timeout;
	c->retry = retry;
	return start_async(c);
}

int sceNetResolverStartAtoNAsync(int rid, u32 addr, char *hostname, int hostnameLength, int timeout, int retry) {
	context *c = find(rid);
	if (!c) return (int)RES_ERR_BAD_ID;
	if (hostnameLength < 1) return (int)RES_ERR_INVALID_BUFLEN;
	if (!hostname || !usbnet_uptr(hostname, (u32)hostnameLength)) return (int)RES_ERR_INVALID_PTR;
	if (c->running) return (int)RES_ERR_CTX_BUSY;
	c->reverse = 1;
	c->addr = addr;
	c->out = hostname;
	c->outLen = (u32)hostnameLength;
	c->timeout = timeout;
	c->retry = retry;
	return start_async(c);
}

/* Returns 1 while the lookup runs. When it is done: writes the result to *status, returns 0. */
int sceNetResolverPollAsync(int rid, int *status) {
	context *c = find(rid);
	if (!c) return (int)RES_ERR_BAD_ID;
	if (!status || !usbnet_uptr(status, 4)) return (int)0x80410419;  /* PPSSPP: NULL status */
	if (!c->done) return 1;
	*status = c->result;
	return 0;
}

int sceNetResolverWaitAsync(int rid, int *status) {
	context *c = find(rid);
	if (!c) return (int)RES_ERR_BAD_ID;
	while (c->running && !c->done) {
		sceKernelDelayThread(10000);
	}
	if (status && usbnet_uptr(status, 4)) *status = c->result;
	return 0;
}

int sceNetResolverStop(int rid) {
	context *c = find(rid);
	if (!c) return (int)RES_ERR_BAD_ID;
	if (!c->running) return (int)RES_ERR_ALREADY_STOPPED;  /* pspautotests net/inet/offline */
	if (c->seq) pnouLinkCancel(c->seq);
	return 0;
}
