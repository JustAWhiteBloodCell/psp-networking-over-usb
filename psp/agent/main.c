/*
 * pnou_agent.prx - component G (DOC-66): the resident dev agent. It replaces PSPLINK in the loop.
 *
 * Threads:
 *   rx    reads the link, splits messages (WIRE-70), gives replies to the waiting call (AGT-25)
 *   alive sends A_HELLO each 1 s until a session starts, then PING each 1 s (AGT-10, AGT-11)
 *
 *   work  does the host commands (cmd.c, AGT-32)
 * The host0: driver is in io.c.
 */
#include <pspkernel.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef PNOU_SIM
#include <stdlib.h>
#else
#include <pspctrl.h>
#include <pspinit.h>
#include <pspmodulemgr.h>
#endif

#include "agent.h"
#include "backend.h"

PSP_MODULE_INFO("pnou_agent", 0x1006, 1, 0);

#define RX_BUF      (2 * (PNOU_HDR_SIZE + AGENT_PAYLOAD))
#define TX_BUF      (PNOU_HDR_SIZE + AGENT_PAYLOAD)
#define PING_LIMIT  3          /* AGT-11 */
#define CALL_LIMIT  10000000   /* us: D always replies; this only stops a lost reply */

/* AGT-02: B1n with the agent PID. The simulation gives its own link (B-k has pnou_backend_native). */
#ifndef AGENT_LINK
#define AGENT_LINK pnou_backend_native
#endif
extern const pnou_backend AGENT_LINK;
static const pnou_backend *g_be = &AGENT_LINK;
static volatile int g_running;
static volatile int g_sessionUp;
static volatile int g_paused;       /* AGT-60: the USB link is closed for a NATIVE run */
static volatile int g_rxPausedAck;  /* the rx thread does not use the link now */
static SceUID g_rxThread = -1, g_aliveThread = -1;
static SceUID g_lock = -1;       /* session and call state */
static SceUID g_txLock = -1;     /* one message at a time on the link */
static SceUID g_callLock = -1;   /* one call at a time (AGT-22) */
static SceUID g_callDone = -1;
static u32 g_nextSeq = 1;
static u32 g_helloSeq;
static int g_pingsUnanswered;

/* The waiting call. Valid while g_call.waiting is 1. */
static struct {
	int waiting;
	u32 seq;
	u8 type;
	void *reply;
	u32 max;
	u32 len;
	int status;
} g_call;

/* AGT-09: counters for A_DIAG. */
static u32 g_rxMsgs, g_rxBytes, g_rxBad, g_txOk, g_txFail;

static u8 g_rx[RX_BUF];
static u32 g_rxLen;
static u8 g_tx[TX_BUF];

static void lock(SceUID s) { sceKernelWaitSema(s, 1, NULL); }
static void unlock(SceUID s) { sceKernelSignalSema(s, 1); }

static u32 next_seq(void) {
	lock(g_lock);
	u32 s = g_nextSeq++;
	if (g_nextSeq == 0) g_nextSeq = 1;  /* WIRE-24 */
	unlock(g_lock);
	return s;
}

int agent_send(u8 type, u32 seq, const void *p1, u32 l1, const void *p2, u32 l2);
#define send_msg agent_send

int agent_send(u8 type, u32 seq, const void *p1, u32 l1, const void *p2, u32 l2) {
	if (PNOU_HDR_SIZE + l1 + l2 > TX_BUF || g_paused) return -1;
	lock(g_txLock);
	if (g_paused) {
		unlock(g_txLock);
		return -1;
	}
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
	if (r < 0) g_txFail++; else g_txOk++;
	unlock(g_txLock);
	return r;
}

int agent_session_up(void) {
	return g_sessionUp;
}

void agent_log(const char *text) {
	pnou_log_hdr lh = { 1, PNOU_SRC_AGENT };
	if (g_sessionUp) send_msg(PNOU_LOG, 0, &lh, sizeof(lh), text, strlen(text));
}

/* The waiting call gets PNOU_A_EIO (AGT-11). */
void agent_session_down(void) {
	lock(g_lock);
	g_sessionUp = 0;
	if (g_call.waiting) {
		g_call.waiting = 0;
		g_call.status = PNOU_A_EIO;
		sceKernelSignalSema(g_callDone, 1);
	}
	unlock(g_lock);
}

int agent_call(u8 type, const void *p1, u32 l1, const void *p2, u32 l2, void *reply, u32 max, u32 *reply_len) {
	if (!g_sessionUp) return PNOU_A_EIO;  /* AGT-21 */
	lock(g_callLock);
	const u32 seq = next_seq();
	lock(g_lock);
	g_call.waiting = 1;
	g_call.seq = seq;
	g_call.type = type;
	g_call.reply = reply;
	g_call.max = max;
	g_call.len = 0;
	g_call.status = 0;
	unlock(g_lock);
	int status;
	if (send_msg(type, seq, p1, l1, p2, l2) < 0) {
		lock(g_lock);
		g_call.waiting = 0;
		unlock(g_lock);
		status = PNOU_A_EIO;
	} else {
		SceUInt timeout = CALL_LIMIT;
		const int w = sceKernelWaitSema(g_callDone, 1, &timeout);
		lock(g_lock);
		if (w < 0 && g_call.waiting) {
			g_call.waiting = 0;  /* A late reply is dropped. */
			g_call.status = PNOU_A_EIO;
		} else if (w < 0) {
			/* The reply came between the timeout and the lock: take the signal. */
			unlock(g_lock);
			sceKernelWaitSema(g_callDone, 1, NULL);
			lock(g_lock);
		}
		status = g_call.status;
		if (reply_len) *reply_len = g_call.len;
		unlock(g_lock);
	}
	unlock(g_callLock);
	return status;
}

/* ---- receive path ---------------------------------------------------------- */

static int sema_text(char *out, int max, const char *name, SceUID id) {
	SceKernelSemaInfo info;
	memset(&info, 0, sizeof(info));
	info.size = sizeof(info);
	if (id < 0 || sceKernelReferSemaStatus(id, &info) < 0) return snprintf(out, max, " %s=?", name);
	return snprintf(out, max, " %s=%d/%d", name, info.currentCount, info.numWaitThreads);
}

/* AGT-09: the state as text. The rx thread answers at once: it needs no lock but the send lock. */
static void on_diag(const pnou_hdr *h) {
	static char text[1024];
	int n = 0;
	const int max = sizeof(text);
	n += snprintf(text + n, max - n, "rx msgs=%u bytes=%u bad=%u buffered=%u tx ok=%u fail=%u pings_unanswered=%d\n",
		(unsigned)g_rxMsgs, (unsigned)g_rxBytes, (unsigned)g_rxBad, (unsigned)g_rxLen, (unsigned)g_txOk,
		(unsigned)g_txFail, g_pingsUnanswered);
	n += snprintf(text + n, max - n, "call waiting=%d seq=%u type=0x%02x status=0x%08x\n", g_call.waiting,
		(unsigned)g_call.seq, g_call.type, (unsigned)g_call.status);
	n += snprintf(text + n, max - n, "sema");
	n += sema_text(text + n, max - n, "lock", g_lock);
	n += sema_text(text + n, max - n, "tx", g_txLock);
	n += sema_text(text + n, max - n, "call", g_callLock);
	n += sema_text(text + n, max - n, "done", g_callDone);
	n += snprintf(text + n, max - n, "\n");
	if (g_be->diag) {
		u32 d[8];
		g_be->diag(d);
		n += snprintf(text + n, max - n, "usb attached=%u recv_posted=%u rx_len=%u rx_pos=%u send_timeouts=%u "
			"send_errors=%u send_req_errors=%u last_retcode=0x%08x\n", (unsigned)d[0], (unsigned)d[1],
			(unsigned)d[2], (unsigned)d[3], (unsigned)d[4], (unsigned)d[5], (unsigned)d[7], (unsigned)d[6]);
	}
	if (n < max) n += agent_io_diag(text + n, max - n);
	if (n < max) n += agent_cmd_diag(text + n, max - n);
	if (n < max) n += agent_chan_diag(text + n, max - n);
	if (n > max - 1) n = max - 1;
	const int32_t ret = 0;
	send_msg(PNOU_A_DIAG | PNOU_TYPE_REPLY, h->seq, &ret, sizeof(ret), text, (u32)n);
}

static void on_message(const pnou_hdr *h, const u8 *payload) {
	const u8 type = h->type;
	g_rxMsgs++;
	if (type == PNOU_A_DIAG) {
		on_diag(h);
		return;
	}
	if (type == (PNOU_A_HELLO | PNOU_TYPE_REPLY)) {
		if (h->seq == g_helloSeq && !g_sessionUp) {
			pnou_agent_hello_reply r;
			memset(&r, 0, sizeof(r));
			memcpy(&r, payload, h->length < sizeof(r) ? h->length : sizeof(r));
			agent_chan_session(r.chan_window);
			g_pingsUnanswered = 0;
			g_sessionUp = 1;
			agent_log("pnou_agent: session started");
		}
		return;
	}
	if (type == (PNOU_PING | PNOU_TYPE_REPLY)) {
		g_pingsUnanswered = 0;
		return;
	}
	if (type == PNOU_PING) {
		send_msg(PNOU_PING | PNOU_TYPE_REPLY, h->seq, payload, h->length, NULL, 0);
		return;
	}
	if (type == PNOU_CHAN_DATA) {
		agent_chan_data(payload, h->length);
		return;
	}
	if (type == PNOU_CHAN_CREDIT) {
		agent_chan_credit(payload, h->length);
		return;
	}
	if (type == PNOU_BYE) {
		agent_session_down();
		return;
	}
	if (type & PNOU_TYPE_REPLY) {
		lock(g_lock);
		if (g_call.waiting && g_call.seq == h->seq && g_call.type == (type & ~PNOU_TYPE_REPLY)) {
			const u32 n = h->length < g_call.max ? h->length : g_call.max;
			if (n) memcpy(g_call.reply, payload, n);
			g_call.len = n;
			g_call.status = 0;
			g_call.waiting = 0;
			sceKernelSignalSema(g_callDone, 1);
		}
		unlock(g_lock);
		return;
	}
	if (((type >= PNOU_MOD_LDSTART && type <= PNOU_A_RESET) || type == PNOU_A_UPDATE || type == PNOU_A_NATIVE) && g_sessionUp) {
		agent_cmd_post(h, payload);
	}
}

/* WIRE-70: the link can be a byte stream (simulation). One USB transfer is also a valid stream. */
static void split_messages(void) {
	u32 pos = 0;
	while (g_rxLen - pos >= PNOU_HDR_SIZE) {
		pnou_hdr h;
		memcpy(&h, g_rx + pos, sizeof(h));
		if (h.magic != PNOU_MAGIC || h.version != PNOU_VERSION || h.length > AGENT_PAYLOAD) {
			pos++;  /* WIRE-20: look for the next magic */
			g_rxBad++;
			continue;
		}
		if (g_rxLen - pos < PNOU_HDR_SIZE + h.length) break;
		on_message(&h, g_rx + pos + PNOU_HDR_SIZE);
		pos += PNOU_HDR_SIZE + h.length;
	}
	if (pos) {
		memmove(g_rx, g_rx + pos, g_rxLen - pos);
		g_rxLen -= pos;
	}
}

/* AGT-60: close the USB link for a NATIVE run, and open it again after. */
int agent_link_release(void) {
	g_paused = 1;
	for (int i = 0; i < 50 && !g_rxPausedAck; i++) sceKernelDelayThread(20000);
	lock(g_txLock);  /* no send runs now */
	g_be->close();
	unlock(g_txLock);
	return 0;
}

int agent_link_resume(void) {
	const int r = g_be->open();
	g_rxLen = 0;
	g_paused = 0;
	return r;
}

static int rx_thread(SceSize args, void *argp) {
	while (g_running) {
		if (g_paused) {
			g_rxPausedAck = 1;
			sceKernelDelayThread(100000);
			continue;
		}
		g_rxPausedAck = 0;
		const int n = g_be->read(g_rx + g_rxLen, RX_BUF - g_rxLen, 100000);
		if (n < 0) {
			if (g_sessionUp) agent_session_down();  /* detach */
			g_rxLen = 0;
			sceKernelDelayThread(100000);
			continue;
		}
		g_rxLen += (u32)n;
		g_rxBytes += (u32)n;
		split_messages();
		if (g_rxLen == RX_BUF) g_rxLen = 0;  /* Only junk fills the buffer: drop it. */
	}
	return sceKernelExitDeleteThread(0);
}

static int game_mode(void) {
#ifdef PNOU_SIM
	return 1;
#else
	return sceKernelInitKeyConfig() == PSP_INIT_KEYCONFIG_GAME;
#endif
}

static int alive_thread(SceSize args, void *argp) {
	while (g_running) {
		if (g_paused) {
			sceKernelDelayThread(100000);
			continue;
		}
		if (!g_sessionUp) {
			pnou_agent_hello hello;
			memset(&hello, 0, sizeof(hello));
			hello.min_version = PNOU_AGENT_VERSION;
			hello.max_version = PNOU_AGENT_VERSION;
			hello.max_payload = AGENT_PAYLOAD;
			hello.chan_window = CHAN_RING;
			hello.firmware = (u32)sceKernelDevkitVersion();
			hello.flags = (game_mode() ? PNOU_A_HELLO_F_GAME : 0) | agent_cmd_reset_flags();
			g_helloSeq = next_seq();
			if (send_msg(PNOU_A_HELLO, g_helloSeq, &hello, sizeof(hello), NULL, 0) < 0) {
				sceKernelDelayThread(100000);  /* not attached yet: try again soon */
				continue;
			}
		} else if (g_pingsUnanswered >= PING_LIMIT) {
			agent_session_down();  /* AGT-11 */
		} else {
			u8 opaque[8] = { 'p', 'n', 'o', 'u', 'a', 'g', 'n', 't' };
			g_pingsUnanswered++;
			send_msg(PNOU_PING, next_seq(), opaque, sizeof(opaque), NULL, 0);
		}
		for (int i = 0; i < 10 && g_running; i++) sceKernelDelayThread(100000);
	}
	return sceKernelExitDeleteThread(0);
}

/* ---- module start and stop --------------------------------------------------- */

/* AGT-03: hold L at boot to keep the agent out. */
static int skip_requested(void) {
#ifdef PNOU_SIM
	return 0;
#else
	SceCtrlData pad;
	memset(&pad, 0, sizeof(pad));
	sceCtrlPeekBufferPositive(&pad, 1);
	return (pad.Buttons & PSP_CTRL_LTRIGGER) != 0;
#endif
}

static int lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

/* 1 if text has part, with no regard to case. */
static int has_part(const char *text, const char *part) {
	for (; text && *text; text++) {
		int i = 0;
		while (part[i] && lower((unsigned char)text[i]) == part[i]) i++;
		if (!part[i]) return 1;
	}
	return 0;
}

/*
 * AGT-04: PSPLINK has the "host" driver and the USB port. In a game, the CFW loads the plugins
 * (game.txt) before the modules of the EBOOT: then USBHostFS is not loaded yet, but the EBOOT path
 * tells that the game is PSPLINK (AGT-07).
 */
static int psplink_loaded(void) {
#ifdef PNOU_SIM
	return has_part(getenv("PNOU_SIM_INITFILE"), "/psplink/");
#else
	if (sceKernelFindModuleByName("USBHostFS") != NULL) return 1;
	return has_part(sceKernelInitFileName(), "/psplink/");
#endif
}

static void stop_all(void) {
	g_running = 0;
	SceUInt t = 2000000;
	if (g_rxThread >= 0) sceKernelWaitThreadEnd(g_rxThread, &t);
	t = 2000000;
	if (g_aliveThread >= 0) sceKernelWaitThreadEnd(g_aliveThread, &t);
	g_rxThread = g_aliveThread = -1;
	agent_session_down();
	agent_io_exit();
	g_be->close();
	if (g_callDone >= 0) sceKernelDeleteSema(g_callDone);
	if (g_callLock >= 0) sceKernelDeleteSema(g_callLock);
	if (g_txLock >= 0) sceKernelDeleteSema(g_txLock);
	if (g_lock >= 0) sceKernelDeleteSema(g_lock);
	g_callDone = g_callLock = g_txLock = g_lock = -1;
}

int module_start(SceSize args, void *argp) {
	if (skip_requested() || psplink_loaded()) {
		return 1;  /* AGT-03, AGT-04: not resident */
	}
	g_lock = sceKernelCreateSema("pnou_agent", 0, 1, 1, NULL);
	g_txLock = sceKernelCreateSema("pnou_agent_tx", 0, 1, 1, NULL);
	g_callLock = sceKernelCreateSema("pnou_agent_call", 0, 1, 1, NULL);
	g_callDone = sceKernelCreateSema("pnou_agent_done", 0, 0, 1, NULL);
	if (g_lock < 0 || g_txLock < 0 || g_callLock < 0 || g_callDone < 0) {
		stop_all();
		return 1;
	}
	int r = g_be->open();
	if (r < 0) {
		stop_all();
		return 1;
	}
	if (agent_chan_init() < 0 || agent_io_init() < 0 || agent_cmd_init(args, argp) < 0) {
		stop_all();
		return 1;
	}
	g_running = 1;
	/* AGT-06: the threads do the work. module_start returns at once. */
	g_rxThread = sceKernelCreateThread("pnou_agent_rx", rx_thread, 0x11, 0x2000, 0, NULL);
	g_aliveThread = sceKernelCreateThread("pnou_agent_alive", alive_thread, 0x20, 0x1000, 0, NULL);
	if (g_rxThread < 0 || g_aliveThread < 0) {
		stop_all();
		return 1;
	}
	sceKernelStartThread(g_rxThread, 0, NULL);
	sceKernelStartThread(g_aliveThread, 0, NULL);
	return 0;
}

int module_stop(SceSize args, void *argp) {
	if (g_sessionUp) send_msg(PNOU_BYE, 0, &(u32){ 0 }, sizeof(u32), NULL, 0);
	stop_all();
	return 0;
}
