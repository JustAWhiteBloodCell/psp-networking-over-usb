/*
 * Channels of the dev agent (DOC-66 section 8): byte streams between a PSP module and a TCP port
 * of pnou-agentd. B-k uses channel 5 (DEV-51), as with PSPLINK.
 *
 * Credit (AGT-52): each side sends CHAN_DATA only within the credit of the other side.
 *   host to PSP: the start credit is CHAN_RING (A_HELLO chan_window). G gives credit back when the
 *                module reads, in steps of CHAN_RING / 4.
 *   PSP to host: the start credit is the chan_window of the A_HELLO reply. D gives it back when it
 *                has written the data to its TCP client (or dropped it: no client).
 * At each new session the rings are empty and both credits start again.
 */
#include <pspkernel.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "agent.h"

#define CHAN_SLOTS    2               /* open channels at one time: kernel memory (RISK-16) */
#define CHAN_MAX      8               /* channel numbers 0 to 7, as PSPLINK */
#define CREDIT_STEP   (CHAN_RING / 4)

typedef struct chan {
	int open;
	u32 number;
	u8 ring[CHAN_RING];
	u32 head, len;                  /* the unread bytes: ring[head .. head + len) */
	u32 unreported;                 /* bytes read but not given back as credit */
	u32 hostCredit;                 /* bytes that G can send */
	SceUID dataReady, creditReady;  /* signalled on CHAN_DATA and CHAN_CREDIT */
} chan;

static chan g_chans[CHAN_SLOTS];
static SceUID g_lock = -1;
static SceUID g_writeLock = -1;      /* one writer at a time: chunks of two writes must not mix */
static u32 g_hostWindow;
static u32 g_sent[CHAN_MAX];         /* bytes sent on each channel (for the log) */
static volatile int g_writersWaiting;  /* writers in pnouAgentChanWrite (AGT-09) */

static void lock(void) { sceKernelWaitSema(g_lock, 1, NULL); }
static void unlock(void) { sceKernelSignalSema(g_lock, 1); }

static chan *find(u32 number) {
	for (int i = 0; i < CHAN_SLOTS; i++) {
		if (g_chans[i].open && g_chans[i].number == number) return &g_chans[i];
	}
	return NULL;
}

static void send_credit(u32 number, u32 bytes) {
	pnou_chan_credit c = { number, bytes };
	agent_send(PNOU_CHAN_CREDIT, 0, &c, sizeof(c), NULL, 0);
}

/* ---- from the rx thread ---- */

void agent_chan_session(u32 hostWindow) {
	lock();
	g_hostWindow = hostWindow;
	for (int i = 0; i < CHAN_SLOTS; i++) {
		chan *c = &g_chans[i];
		c->head = c->len = c->unreported = 0;
		c->hostCredit = hostWindow;
		if (c->open) sceKernelSignalSema(c->creditReady, 1);
	}
	unlock();
}

void agent_chan_data(const u8 *payload, u32 length) {
	pnou_chan_hdr h;
	if (length < sizeof(h)) return;
	memcpy(&h, payload, sizeof(h));
	const u8 *data = payload + sizeof(h);
	u32 n = length - sizeof(h);
	lock();
	chan *c = find(h.channel);
	if (!c) {
		unlock();
		if (n) send_credit(h.channel, n);  /* not open: drop, and keep the host credit right */
		return;
	}
	u32 lost = 0;
	if (n > CHAN_RING - c->len) {
		lost = n - (CHAN_RING - c->len);  /* the host sent more than its credit (AGT-52) */
		n -= lost;
	}
	for (u32 i = 0; i < n; i++) c->ring[(c->head + c->len + i) % CHAN_RING] = data[i];
	c->len += n;
	sceKernelSignalSema(c->dataReady, 1);
	unlock();
	if (lost) agent_log("pnou_agent: channel data over the credit was lost");
}

void agent_chan_credit(const u8 *payload, u32 length) {
	pnou_chan_credit cr;
	if (length < sizeof(cr)) return;
	memcpy(&cr, payload, sizeof(cr));
	lock();
	chan *c = find(cr.channel);
	if (c) {
		c->hostCredit += cr.bytes;
		if (c->hostCredit > g_hostWindow) c->hostCredit = g_hostWindow;
		sceKernelSignalSema(c->creditReady, 1);
	}
	unlock();
}

/* ---- the PnouAgent library (AGT-50) ---- */

int pnouAgentChanOpen(u32 number) {
	if (number >= CHAN_MAX) return -1;
	lock();
	if (find(number)) {
		unlock();
		return -2;  /* in use */
	}
	for (int i = 0; i < CHAN_SLOTS; i++) {
		chan *c = &g_chans[i];
		if (c->open) continue;
		c->number = number;
		c->head = c->len = c->unreported = 0;
		c->hostCredit = g_hostWindow;
		sceKernelWaitSema(c->dataReady, 1, &(SceUInt){ 0 });    /* clear an old signal */
		sceKernelWaitSema(c->creditReady, 1, &(SceUInt){ 0 });
		c->open = 1;
		unlock();
		return (int)number;
	}
	unlock();
	return -3;  /* no free slot */
}

int pnouAgentChanClose(u32 number) {
	lock();
	chan *c = find(number);
	if (c) {
		c->open = 0;
		sceKernelSignalSema(c->dataReady, 1);
		sceKernelSignalSema(c->creditReady, 1);
	}
	unlock();
	return c ? 0 : -1;
}

/* Returns the count, 0 on timeout, or <0 if the channel is not open. */
int pnouAgentChanRead(u32 number, void *buf, int max, int timeout_us) {
	if (max <= 0) return 0;
	for (int pass = 0; pass < 2; pass++) {
		lock();
		chan *c = find(number);
		if (!c) {
			unlock();
			return -1;
		}
		if (c->len) {
			u32 n = c->len < (u32)max ? c->len : (u32)max;
			for (u32 i = 0; i < n; i++) ((u8 *)buf)[i] = c->ring[(c->head + i) % CHAN_RING];
			c->head = (c->head + n) % CHAN_RING;
			c->len -= n;
			c->unreported += n;
			u32 credit = 0;
			if (c->unreported >= CREDIT_STEP || c->len == 0) {
				credit = c->unreported;
				c->unreported = 0;
			}
			unlock();
			if (credit && agent_session_up()) send_credit(number, credit);
			return (int)n;
		}
		const SceUID ready = c->dataReady;
		unlock();
		if (pass) break;
		SceUInt t = (SceUInt)timeout_us;
		if (sceKernelWaitSema(ready, 1, &t) < 0) return 0;
	}
	return 0;
}

/* Writes all len bytes. Returns 0, or <0 if the channel is not open or the session ends. */
int pnouAgentChanWrite(u32 number, const void *data, int len) {
	const u8 *p = data;
	g_writersWaiting++;
	sceKernelWaitSema(g_writeLock, 1, NULL);
	g_writersWaiting--;
	int r = 0;
	int waits = 0;
	while (len > 0) {
		if (!agent_session_up()) {
			r = -1;
			break;
		}
		lock();
		chan *c = find(number);
		if (!c) {
			unlock();
			r = -1;
			break;
		}
		u32 n = c->hostCredit;
		const SceUID ready = c->creditReady;
		if (n == 0) {
			const u32 ringLen = c->len, unrep = c->unreported;
			unlock();
			SceUInt t = 200000;
			sceKernelWaitSema(ready, 1, &t);
			if (++waits == 5) {  /* 1 s with no credit: tell the host log once */
				char text[96];
				snprintf(text, sizeof(text), "pnou_agent: chan %u write waits for credit (ring %u, unreported %u, sent %u)",
					(unsigned)number, (unsigned)ringLen, (unsigned)unrep, (unsigned)g_sent[number % CHAN_MAX]);
				agent_log(text);
			}
			continue;
		}
		if (n > (u32)len) n = (u32)len;
		if (n > AGENT_IO_CHUNK) n = AGENT_IO_CHUNK;
		c->hostCredit -= n;
		unlock();
		pnou_chan_hdr h = { number };
		if (agent_send(PNOU_CHAN_DATA, 0, &h, sizeof(h), p, n) < 0) {
			r = -1;
			break;
		}
		g_sent[number % CHAN_MAX] += n;
		p += n;
		len -= (int)n;
	}
	sceKernelSignalSema(g_writeLock, 1);
	return r;
}

int agent_chan_diag(char *out, int max) {
	int n = 0;
	for (int i = 0; i < CHAN_SLOTS && n < max; i++) {
		const chan *c = &g_chans[i];
		if (!c->open) continue;
		n += snprintf(out + n, max - n, "chan %u len=%u unreported=%u host_credit=%u sent=%u writers_waiting=%d\n",
			(unsigned)c->number, (unsigned)c->len, (unsigned)c->unreported, (unsigned)c->hostCredit,
			(unsigned)g_sent[c->number % CHAN_MAX], g_writersWaiting);
	}
	return n < max ? n : max;
}

int agent_chan_init(void) {
	g_lock = sceKernelCreateSema("pnou_agent_chan", 0, 1, 1, NULL);
	g_writeLock = sceKernelCreateSema("pnou_agent_chanw", 0, 1, 1, NULL);
	if (g_lock < 0 || g_writeLock < 0) return -1;
	for (int i = 0; i < CHAN_SLOTS; i++) {
		g_chans[i].dataReady = sceKernelCreateSema("pnou_agent_chd", 0, 0, 1, NULL);
		g_chans[i].creditReady = sceKernelCreateSema("pnou_agent_chc", 0, 0, 1, NULL);
		if (g_chans[i].dataReady < 0 || g_chans[i].creditReady < 0) return -1;
	}
	return 0;
}

void agent_chan_exit(void) {
	for (int i = 0; i < CHAN_SLOTS; i++) {
		g_chans[i].open = 0;
		if (g_chans[i].dataReady >= 0) sceKernelDeleteSema(g_chans[i].dataReady);
		if (g_chans[i].creditReady >= 0) sceKernelDeleteSema(g_chans[i].creditReady);
		g_chans[i].dataReady = g_chans[i].creditReady = -1;
	}
	if (g_writeLock >= 0) sceKernelDeleteSema(g_writeLock);
	if (g_lock >= 0) sceKernelDeleteSema(g_lock);
	g_lock = g_writeLock = -1;
}
