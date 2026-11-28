/*
 * usbnet_link.prx - component B-k (DOC-30): the link to the host (B1) and the RPC client (B2).
 *
 * Threads:
 *   rx    reads the link, splits messages (WIRE-70), gives replies to their slots, sends CREDIT
 *   alive sends HELLO each 1 s until a session starts (DEV-07), then PING each 1 s (DEV-09)
 * The callers of pnouLinkRpc() wait on their slot semaphore with no timeout (DEC-05).
 */
#include <pspkernel.h>
#include <pspsdk.h>
#include <pspsysmem_kernel.h>
#include <pspwlan.h>
#include <stdint.h>
#include <string.h>
#include <systemctrl.h>

#include "backend.h"
#include "ctl.h"
#include "pnou_proto.h"
#include "usbnet_link.h"

PSP_MODULE_INFO("usbnet_link", 0x1006, 1, 0);

#define NUM_SLOTS     32        /* UNET-20 */
#define RX_CHUNK      1024
/* The largest max_payload of the backends: NATIVE (PNOU_NATIVE_PAYLOAD). */
#define LINK_PAYLOAD  PNOU_NATIVE_PAYLOAD
#define RX_BUF        (2 * (PNOU_HDR_SIZE + LINK_PAYLOAD))
#define TX_BUF        (PNOU_HDR_SIZE + LINK_PAYLOAD)
#define PING_LIMIT    3         /* DEV-09 */
#define CREDIT_BATCH  512

#define SLOT_FREE     0
#define SLOT_WAITING  1
#define SLOT_DONE     2

typedef struct slot {
	u32 state;
	u32 seq;
	SceUID sema;
	pnou_rpc_args *args;  /* The caller's kernel copy. Valid while the caller waits. */
	int status;
} slot;

static const pnou_backend *g_be;
static volatile int g_running;
static SceUID g_rxThread = -1, g_aliveThread = -1;
static SceUID g_lock = -1;      /* slots and session state */
static SceUID g_txLock = -1;    /* one message at a time (UNET-12) */
static SceUID g_freeSlots = -1; /* counts free slots */
static slot g_slots[NUM_SLOTS];
static u32 g_nextSeq = 1;

static pnou_link_info g_info;
static u32 g_helloSeq;
static int g_pingsUnanswered;
static u32 g_userTop = 0x0A000000;  /* end of user RAM: 0x0A000000 on PSP-1000, 0x0C000000 later */

static u8 g_rx[RX_BUF];
static u32 g_rxLen;
static u8 g_tx[TX_BUF];

/* ---- helpers ------------------------------------------------------------- */

static void lock(SceUID s) { sceKernelWaitSema(s, 1, NULL); }
static void unlock(SceUID s) { sceKernelSignalSema(s, 1); }

/* UNET-60: a pointer from user mode must be in user RAM, with its whole range. */
static int user_ok(u32 k1, const void *p, u32 len) {
	if ((k1 >> 16) == 0) {
		return 1;  /* Called from kernel mode (Component A). */
	}
	const u32 a = (u32)(uintptr_t)p;
	if (len == 0) {
		return 1;
	}
	return a >= 0x08800000 && a < g_userTop && len <= g_userTop - a;
}

static u32 next_seq(void) {
	u32 s = g_nextSeq++;
	if (g_nextSeq == 0) g_nextSeq = 1;  /* seq 0 is for messages with no reply (WIRE-24) */
	return s;
}

/* Sends one message. Returns 0, or <0 if the backend failed. */
static int send_msg(u8 type, u32 seq, const void *p1, u32 l1, const void *p2, u32 l2) {
	if (!g_be || PNOU_HDR_SIZE + l1 + l2 > TX_BUF) {
		return -1;
	}
	lock(g_txLock);
	pnou_hdr h;
	h.magic = PNOU_MAGIC;
	h.version = PNOU_VERSION;
	h.type = type;
	h.flags = 0;
	h.seq = seq;
	h.length = l1 + l2;
	memcpy(g_tx, &h, sizeof(h));
	if (l1) memcpy(g_tx + PNOU_HDR_SIZE, p1, l1);
	if (l2) memcpy(g_tx + PNOU_HDR_SIZE + l1, p2, l2);
	const int r = g_be->write(g_tx, PNOU_HDR_SIZE + l1 + l2);
	unlock(g_txLock);
	return r;
}

static void log_text(u32 level, const char *text) {
	pnou_log_hdr lh = { level, PNOU_SRC_B };
	if (g_info.session_up) {
		send_msg(PNOU_LOG, 0, &lh, sizeof(lh), text, strlen(text));
	}
}

/* Ends the session: all waiting calls get PNOU_LINK_E_DOWN (WIRE-62, UNET-24). */
static void link_lost(const char *why) {
	lock(g_lock);
	const int was = g_info.session_up;
	g_info.session_up = 0;
	if (was) g_info.generation++;
	for (int i = 0; i < NUM_SLOTS; i++) {
		if (g_slots[i].state == SLOT_WAITING) {
			g_slots[i].status = PNOU_LINK_E_DOWN;
			g_slots[i].state = SLOT_DONE;
			sceKernelSignalSema(g_slots[i].sema, 1);
		}
	}
	unlock(g_lock);
	(void)why;
}

/* ---- receive path ------------------------------------------------------------ */

static void copy_reply(pnou_rpc_args *a, const u8 *payload, u32 len, u16 flags) {
	const u32 h = len < a->head_max ? len : a->head_max;
	if (h) memcpy(a->head, payload, h);
	u32 t = len - h;
	if (t > a->tail_max) t = a->tail_max;  /* UNET-63 */
	if (t) memcpy(a->tail, payload + h, t);
	a->head_len = h;
	a->tail_len = t;
	a->flags = flags;
}

static void on_hello_reply(const pnou_hdr *h, const u8 *p) {
	if (h->seq != g_helloSeq || h->length < sizeof(pnou_hello_rep) || (h->flags & PNOU_FLAG_ERROR)) {
		return;
	}
	lock(g_lock);
	memcpy(&g_info.hello, p, sizeof(pnou_hello_rep));
	g_info.max_payload = g_info.hello.max_payload < g_be->max_payload ? g_info.hello.max_payload : g_be->max_payload;
	g_info.session_up = 1;
	g_info.generation++;
	g_pingsUnanswered = 0;
	unlock(g_lock);
	log_text(PNOU_LOG_INFO, "usbnet_link: session started");
}

/* DOC-10 section 10: reply, BYE, wait, then restart (WIRE-93). */
static void on_ctl(const pnou_hdr *h, const u8 *p) {
	pnou_ctl_req q;
	memset(&q, 0, sizeof(q));
	pnou_reply rep = { 0, PNOU_ERR_KEEP };
	if (h->seq == 0 || h->length < sizeof(q)) {
		rep.ret = -1;
		rep.err = PNOU_EINVAL;
	} else {
		memcpy(&q, p, sizeof(q));
		q.path[sizeof(q.path) - 1] = 0;
		const int err = pnou_ctl_check(&q);
		if (err) {
			rep.ret = -1;
			rep.err = err;
		}
	}
	if (h->seq) {
		send_msg(PNOU_CTL | PNOU_TYPE_REPLY, h->seq, &rep, sizeof(rep), NULL, 0);
	}
	if (rep.ret < 0) {
		return;
	}
	const u32 reason = PNOU_BYE_CTL;
	send_msg(PNOU_BYE, 0, &reason, 4, NULL, 0);
	sceKernelDelayThread(100000);
	link_lost("CTL");
	pnou_ctl_do(&q);  /* Returns only on failure. The host sees no new HELLO. */
	log_text(PNOU_LOG_ERROR, "usbnet_link: CTL operation failed");
}

static void on_message(const pnou_hdr *h, const u8 *p) {
	g_pingsUnanswered = 0;  /* Any message shows that the host is alive. */
	if (h->type & PNOU_TYPE_REPLY) {
		const u8 base = h->type & ~PNOU_TYPE_REPLY;
		if (base == PNOU_HELLO) {
			on_hello_reply(h, p);
			return;
		}
		if (base == PNOU_PING) {
			return;
		}
		lock(g_lock);
		for (int i = 0; i < NUM_SLOTS; i++) {
			slot *s = &g_slots[i];
			if (s->state == SLOT_WAITING && s->seq == h->seq) {
				copy_reply(s->args, p, h->length, h->flags);
				s->status = 0;
				s->state = SLOT_DONE;
				sceKernelSignalSema(s->sema, 1);
				break;
			}
		}
		/* No slot: cancelled, or from an old session. Discarded (UNET-22). */
		unlock(g_lock);
		return;
	}
	switch (h->type) {
	case PNOU_PING:
		send_msg(PNOU_PING | PNOU_TYPE_REPLY, h->seq, p, h->length, NULL, 0);
		break;
	case PNOU_EVENT: {
		pnou_event ev;
		if (h->length < sizeof(ev)) break;
		memcpy(&ev, p, sizeof(ev));
		if (ev.code == PNOU_EV_LINK_DOWN || ev.code == PNOU_EV_HOST_SHUTDOWN) {
			link_lost("host event");
		} else if (ev.code == PNOU_EV_IP_CHANGED) {
			lock(g_lock);
			g_info.hello.ip = ev.arg;
			g_info.generation++;
			unlock(g_lock);
		}
		break;
	}
	case PNOU_CTL:
		on_ctl(h, p);
		break;
	default:
		break;
	}
}

static int rx_thread(SceSize args, void *argp) {
	u32 credit = 0;
	while (g_running) {
		if (RX_BUF - g_rxLen < RX_CHUNK) {
			g_rxLen = 0;  /* Cannot happen with a correct host: messages are smaller than half the buffer. */
		}
		const int n = g_be->read(g_rx + g_rxLen, RX_CHUNK, 100000);
		if (n < 0) {
			link_lost("read failed");
			sceKernelDelayThread(500000);
			continue;
		}
		if (n == 0) {
			if (credit && g_be->use_credit) {
				send_msg(PNOU_CREDIT, 0, &credit, 4, NULL, 0);
				credit = 0;
			}
			continue;
		}
		g_rxLen += n;
		credit += n;
		/* WIRE-70: split the stream. Discard bytes up to the next magic on a bad header. */
		u32 pos = 0;
		while (g_rxLen - pos >= PNOU_HDR_SIZE) {
			pnou_hdr h;
			memcpy(&h, g_rx + pos, sizeof(h));
			if (h.magic != PNOU_MAGIC || h.length > g_be->max_payload) {
				pos++;
				continue;
			}
			if (g_rxLen - pos < PNOU_HDR_SIZE + h.length) {
				break;
			}
			on_message(&h, g_rx + pos + PNOU_HDR_SIZE);
			pos += PNOU_HDR_SIZE + h.length;
		}
		if (pos) {
			memmove(g_rx, g_rx + pos, g_rxLen - pos);
			g_rxLen -= pos;
		}
		if (g_be->use_credit && credit >= CREDIT_BATCH) {
			send_msg(PNOU_CREDIT, 0, &credit, 4, NULL, 0);  /* WIRE-80 */
			credit = 0;
		}
	}
	return sceKernelExitDeleteThread(0);
}

static void send_hello(void) {
	pnou_hello_req r;
	memset(&r, 0, sizeof(r));
	r.min_version = PNOU_VERSION;
	r.max_version = PNOU_VERSION;
	r.max_payload = g_be->max_payload;
	sceWlanGetEtherAddr(r.mac);  /* SHIM-05: from idstorage, not the radio */
	r.flags = (g_be->use_credit ? PNOU_HELLO_F_CREDIT : 0) | pnou_ctl_hello_flags();  /* WIRE-91 */
	r.fw_version = sceKernelDevkitVersion();
	r.psp_model = sceKernelGetModel();
	r.boot_id = ((u64)sctrlKernelRand() << 32) | sctrlKernelRand();
	u16 type = 0;
	u32 len = sizeof(r.game_id);
	if (sctrlGetInitPARAM("DISC_ID", &type, &len, r.game_id) < 0) {
		memset(r.game_id, 0, sizeof(r.game_id));
	}
	lock(g_lock);
	g_helloSeq = next_seq();
	const u32 seq = g_helloSeq;
	unlock(g_lock);
	send_msg(PNOU_HELLO, seq, &r, sizeof(r), NULL, 0);
}

static int alive_thread(SceSize args, void *argp) {
	while (g_running) {
		if (!g_info.session_up) {
			send_hello();  /* DEV-07 */
		} else if (g_pingsUnanswered >= PING_LIMIT) {
			link_lost("no PING reply");  /* DEV-09 */
		} else {
			u8 stamp[8] = { 0 };
			g_pingsUnanswered++;
			send_msg(PNOU_PING, next_seq(), stamp, sizeof(stamp), NULL, 0);
		}
		for (int i = 0; i < 10 && g_running; i++) {
			sceKernelDelayThread(100000);
		}
	}
	return sceKernelExitDeleteThread(0);
}

/* ---- exports ----------------------------------------------------------------- */

int pnouLinkRpc(pnou_rpc_args *uargs) {
	const u32 k1 = pspSdkSetK1(0);
	int ret;
	pnou_rpc_args a;
	if (!user_ok(k1, uargs, sizeof(a))) {
		pspSdkSetK1(k1);
		return PNOU_LINK_E_FAULT;
	}
	memcpy(&a, uargs, sizeof(a));
	if (!user_ok(k1, a.req, a.req_len) || !user_ok(k1, a.data, a.data_len) ||
		!user_ok(k1, a.head, a.head_max) || !user_ok(k1, a.tail, a.tail_max)) {
		pspSdkSetK1(k1);
		return PNOU_LINK_E_FAULT;  /* UNET-61 */
	}
	a.head_len = a.tail_len = a.flags = a.seq = 0;

	if (!g_info.session_up) {
		ret = PNOU_LINK_E_DOWN;  /* UNET-25: no message is sent */
		goto out;
	}
	if (a.req_len + a.data_len > g_info.max_payload) {
		ret = PNOU_LINK_E_SIZE;
		goto out;
	}
	if (sceKernelWaitSema(g_freeSlots, 1, NULL) < 0) {
		ret = PNOU_LINK_E_BUSY;
		goto out;
	}
	lock(g_lock);
	slot *s = NULL;
	for (int i = 0; i < NUM_SLOTS; i++) {
		if (g_slots[i].state == SLOT_FREE) {
			s = &g_slots[i];
			break;
		}
	}
	s->state = SLOT_WAITING;
	s->seq = next_seq();
	s->args = &a;
	s->status = 0;
	a.seq = s->seq;
	const int up = g_info.session_up;
	unlock(g_lock);

	if (!up || send_msg((u8)a.type, a.seq, a.req, a.req_len, a.data, a.data_len) < 0) {
		lock(g_lock);
		if (s->state == SLOT_WAITING) {
			s->status = PNOU_LINK_E_DOWN;
			s->state = SLOT_DONE;
		}
		unlock(g_lock);
	} else {
		sceKernelWaitSema(s->sema, 1, NULL);  /* DEC-05: no timeout */
	}
	lock(g_lock);
	ret = s->status;
	s->state = SLOT_FREE;
	s->seq = 0;
	s->args = NULL;
	/* A signal that came after a send failure must not stay for the next user of the slot. */
	SceKernelSemaInfo info;
	info.size = sizeof(info);
	if (sceKernelReferSemaStatus(s->sema, &info) == 0 && info.currentCount > 0) {
		sceKernelWaitSema(s->sema, info.currentCount, NULL);
	}
	unlock(g_lock);
	sceKernelSignalSema(g_freeSlots, 1);

out:
	uargs->head_len = a.head_len;
	uargs->tail_len = a.tail_len;
	uargs->flags = a.flags;
	uargs->seq = a.seq;
	pspSdkSetK1(k1);
	return ret;
}

int pnouLinkCancel(u32 seq) {
	const u32 k1 = pspSdkSetK1(0);
	int found = 0;
	lock(g_lock);
	for (int i = 0; i < NUM_SLOTS; i++) {
		slot *s = &g_slots[i];
		if (s->state == SLOT_WAITING && s->seq == seq) {
			s->status = PNOU_LINK_E_CANCEL;
			s->state = SLOT_DONE;
			sceKernelSignalSema(s->sema, 1);
			found = 1;
			break;
		}
	}
	unlock(g_lock);
	if (found && g_info.session_up) {
		send_msg(PNOU_CANCEL, 0, &seq, 4, NULL, 0);  /* WIRE-60 */
	}
	pspSdkSetK1(k1);
	return found ? 0 : -1;
}

int pnouLinkGetInfo(pnou_link_info *out) {
	const u32 k1 = pspSdkSetK1(0);
	if (!user_ok(k1, out, sizeof(*out))) {
		pspSdkSetK1(k1);
		return PNOU_LINK_E_FAULT;
	}
	lock(g_lock);
	memcpy(out, &g_info, sizeof(g_info));
	unlock(g_lock);
	pspSdkSetK1(k1);
	return 0;
}

int pnouLinkWaitChange(u32 generation, u32 timeout_us) {
	const u32 k1 = pspSdkSetK1(0);
	u32 waited = 0;
	while (g_info.generation == generation && waited < timeout_us && g_running) {
		sceKernelDelayThread(20000);
		waited += 20000;
	}
	const int gen = (int)g_info.generation;
	pspSdkSetK1(k1);
	return gen;
}

int pnouLinkLog(u32 level, u32 source, const char *text) {
	const u32 k1 = pspSdkSetK1(0);
	char buf[200];
	if (!user_ok(k1, text, 1)) {
		pspSdkSetK1(k1);
		return PNOU_LINK_E_FAULT;
	}
	/* Copy at most to the end of user RAM. */
	u32 max = sizeof(buf) - 1;
	if ((k1 >> 16) != 0 && g_userTop - (u32)(uintptr_t)text < max) {
		max = g_userTop - (u32)(uintptr_t)text;
	}
	const u32 n = strnlen(text, max);
	memcpy(buf, text, n);
	buf[n] = 0;
	pnou_log_hdr lh = { level, source };
	int r = g_info.session_up ? send_msg(PNOU_LOG, 0, &lh, sizeof(lh), buf, n) : PNOU_LINK_E_DOWN;
	pspSdkSetK1(k1);
	return r;
}

/* ---- module start and stop ------------------------------------------------------ */

/* Start argument "link=psplink" or "link=native". With no argument, PSPLINK if it is loaded. */
static const pnou_backend *choose_backend(SceSize args, const char *argp) {
	if (argp && args > 5) {
		for (SceSize i = 0; i + 5 <= args; i++) {
			if (strncmp(argp + i, "link=", 5) == 0) {
				if (strncmp(argp + i + 5, "psplink", 7) == 0) return &pnou_backend_psplink;
				if (strncmp(argp + i + 5, "native", 6) == 0) return &pnou_backend_native;
				if (strncmp(argp + i + 5, "agent", 5) == 0) return &pnou_backend_agent;  /* DEV-51 */
			}
		}
	}
	if (pnou_psplink_present()) return &pnou_backend_psplink;
	return pnou_agent_present() ? &pnou_backend_agent : &pnou_backend_native;
}

int module_start(SceSize args, void *argp) {
	if (sceKernelGetModel() != 0) {
		g_userTop = 0x0C000000;  /* 64 MiB models */
	}
	g_be = choose_backend(args, argp);
	g_lock = sceKernelCreateSema("pnou_lock", 0, 1, 1, NULL);
	g_txLock = sceKernelCreateSema("pnou_tx", 0, 1, 1, NULL);
	g_freeSlots = sceKernelCreateSema("pnou_slots", 0, NUM_SLOTS, NUM_SLOTS, NULL);
	for (int i = 0; i < NUM_SLOTS; i++) {
		g_slots[i].sema = sceKernelCreateSema("pnou_slot", 0, 0, 1, NULL);
	}
	g_info.link_mode = g_be->mode;
	g_info.user_top = g_userTop;
	if (g_be->open() < 0) {
		return 1;  /* No link: the module does not stay loaded. */
	}
	g_running = 1;
	g_rxThread = sceKernelCreateThread("pnou_rx", rx_thread, 0x10, 0x1000, 0, NULL);
	g_aliveThread = sceKernelCreateThread("pnou_alive", alive_thread, 0x20, 0x1000, 0, NULL);
	sceKernelStartThread(g_rxThread, 0, NULL);
	sceKernelStartThread(g_aliveThread, 0, NULL);
	return 0;
}

int module_stop(SceSize args, void *argp) {
	if (g_info.session_up) {
		const u32 reason = 0;
		send_msg(PNOU_BYE, 0, &reason, 4, NULL, 0);
	}
	link_lost("module stop");  /* DEV-23: before the threads stop */
	g_running = 0;
	SceUInt timeout = 1000000;
	if (g_rxThread >= 0) sceKernelWaitThreadEnd(g_rxThread, &timeout);
	timeout = 1000000;
	if (g_aliveThread >= 0) sceKernelWaitThreadEnd(g_aliveThread, &timeout);
	g_be->close();
	for (int i = 0; i < NUM_SLOTS; i++) {
		sceKernelDeleteSema(g_slots[i].sema);
	}
	sceKernelDeleteSema(g_freeSlots);
	sceKernelDeleteSema(g_txLock);
	sceKernelDeleteSema(g_lock);
	return 0;
}
