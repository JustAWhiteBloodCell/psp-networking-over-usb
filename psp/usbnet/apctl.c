/*
 * sceNetApctl (DOC-30 sections 5.4, 6.2, 6.3). All local: the data comes from the HELLO reply
 * (DEC-14). A user thread calls the handlers, in AddHandler order (UNET-50).
 */
#include <pspkernel.h>

#include "mini.h"
#include "usbnet.h"

enum { ST_DISCONNECTED = 0, ST_SCANNING = 1, ST_JOINING = 2, ST_GETTING_IP = 3, ST_GOT_IP = 4 };
enum { EV_CONNECT_REQUEST = 0, EV_ESTABLISHED = 3, EV_GET_IP = 4, EV_DISCONNECT_REQUEST = 5, EV_ERROR = 6, EV_INFO = 7 };

#define MAX_HANDLERS      32
#define MAX_GAME_HANDLERS 2     /* pspautotests net/inet/offline (PPSSPP) */
#define MAX_EVENTS        16
#define STEP_US           10000 /* DOC-30 6.2: games can read each state */
#define CONNECT_WAIT_US   5000000

typedef void (*apctl_handler)(int oldState, int newState, int event, int error, void *arg);

typedef struct handler {
	u32 used;
	u32 internal;
	apctl_handler func;
	void *arg;
} handler;

typedef struct event {
	int oldState, newState, event, error;
} event;

static volatile int g_inited;
static volatile int g_state = ST_DISCONNECTED;
static volatile int g_wantConnected;  /* UNET-53: the last call was Connect() */
static volatile int g_connectRequest;
static volatile int g_disconnectRequest;
static SceUID g_thread = -1;
static SceUID g_lock = -1;
static SceUID g_wake = -1;
static handler g_handlers[MAX_HANDLERS];
static event g_events[MAX_EVENTS];
static int g_eventCount;
static pnou_link_info g_info;   /* Copy at GOT_IP */

int usbnet_apctl_state(void) {
	return g_state;
}

/* Changes the state and queues the event for the handlers. */
static void set_state(int newState, int ev, int error) {
	sceKernelWaitSema(g_lock, 1, NULL);
	if (g_eventCount < MAX_EVENTS) {
		event *e = &g_events[g_eventCount++];
		e->oldState = g_state;
		e->newState = newState;
		e->event = ev;
		e->error = error;
	}
	g_state = newState;
	sceKernelSignalSema(g_lock, 1);
}

static void run_handlers(void) {
	for (;;) {
		event e;
		handler hs[MAX_HANDLERS];
		sceKernelWaitSema(g_lock, 1, NULL);
		if (g_eventCount == 0) {
			sceKernelSignalSema(g_lock, 1);
			return;
		}
		e = g_events[0];
		memmove(g_events, g_events + 1, (g_eventCount - 1) * sizeof(event));
		g_eventCount--;
		memcpy(hs, g_handlers, sizeof(hs));
		sceKernelSignalSema(g_lock, 1);
		for (int i = 0; i < MAX_HANDLERS; i++) {
			if (hs[i].used && hs[i].func) {
				hs[i].func(e.oldState, e.newState, e.event, e.error, hs[i].arg);
			}
		}
	}
}

static int session_up(u32 *gen) {
	usbnet_get_info(&g_info);
	if (gen) *gen = g_info.generation;
	return g_info.session_up;
}

/* The connect sequence (DOC-30 6.2): JOINING, then GETTING_IP, then GOT_IP. */
static void do_connect(void) {
	set_state(ST_JOINING, EV_CONNECT_REQUEST, 0);
	run_handlers();
	u32 gen;
	u32 waited = 0;
	while (!session_up(&gen)) {
		if (waited >= CONNECT_WAIT_US || g_disconnectRequest || !g_inited) {
			if (!g_disconnectRequest) {
				set_state(ST_DISCONNECTED, EV_ERROR, (int)SCE_NET_APCTL_ERROR_TIMEOUT);  /* UNET-52 */
			}
			return;
		}
		pnouLinkWaitChange(gen, 250000);  /* UNET-51 */
		waited += 250000;
	}
	sceKernelDelayThread(STEP_US);
	set_state(ST_GETTING_IP, EV_ESTABLISHED, 0);
	run_handlers();
	sceKernelDelayThread(STEP_US);
	set_state(ST_GOT_IP, EV_GET_IP, 0);
	usbnet_log(PNOU_LOG_INFO, "apctl: GOT_IP");
}

static int apctl_thread(SceSize args, void *argp) {
	u32 lastGen = 0;
	while (g_inited) {
		if (g_disconnectRequest) {
			g_disconnectRequest = 0;
			set_state(ST_DISCONNECTED, EV_DISCONNECT_REQUEST, 0);
		} else if (g_connectRequest) {
			g_connectRequest = 0;
			if (g_state == ST_DISCONNECTED) {
				do_connect();  /* A second Connect() during a connect does not start it again. */
			}
		}
		run_handlers();

		u32 gen;
		const int up = session_up(&gen);
		if (g_state == ST_GOT_IP && !up) {
			set_state(ST_DISCONNECTED, EV_ERROR, (int)SCE_NET_APCTL_ERROR_TIMEOUT);  /* link loss */
		} else if (g_state == ST_GOT_IP && gen != lastGen && lastGen != 0) {
			set_state(ST_GOT_IP, EV_INFO, 0);  /* UNET-54: IP_CHANGED */
		} else if (g_state == ST_DISCONNECTED && up && g_wantConnected && gen != lastGen) {
			g_connectRequest = 1;  /* UNET-53: a new session after link loss */
			lastGen = gen;
			continue;
		}
		lastGen = gen;
		run_handlers();
		/* Wake on a request, or each 250 ms to look at the link. */
		SceUInt wait = 250000;
		sceKernelWaitSema(g_wake, 1, &wait);
	}
	return sceKernelExitDeleteThread(0);
}

int sceNetApctlInit(int stackSize, int initPriority) {
	if (g_inited) {
		return (int)SCE_NET_APCTL_ERROR_ALREADY_INIT;
	}
	if (g_lock < 0) g_lock = sceKernelCreateSema("apctl_lock", 0, 1, 1, NULL);
	if (g_wake < 0) g_wake = sceKernelCreateSema("apctl_wake", 0, 0, 1, NULL);
	g_state = ST_DISCONNECTED;
	g_eventCount = 0;
	g_wantConnected = 0;
	g_connectRequest = 0;
	g_disconnectRequest = 0;
	if (stackSize < 0x1000) stackSize = 0x1000;
	if (initPriority < 0x08 || initPriority > 0x77) initPriority = 0x30;
	g_inited = 1;
	g_thread = sceKernelCreateThread("SceNetApctl", apctl_thread, initPriority, stackSize, PSP_THREAD_ATTR_USER, NULL);
	if (g_thread < 0) {
		g_inited = 0;
		return g_thread;
	}
	sceKernelStartThread(g_thread, 0, NULL);
	return 0;
}

void usbnet_apctl_stop(void) {
	if (!g_inited) return;
	g_inited = 0;
	sceKernelSignalSema(g_wake, 1);
	SceUInt timeout = 2000000;
	sceKernelWaitThreadEnd(g_thread, &timeout);
	g_thread = -1;
}

int sceNetApctlTerm(void) {
	usbnet_apctl_stop();
	memset(g_handlers, 0, sizeof(g_handlers));
	g_state = ST_DISCONNECTED;
	return 0;
}

int sceNetApctlConnect(int profile) {
	if (g_state != ST_DISCONNECTED) {
		return (int)SCE_NET_APCTL_ERROR_NOT_DISCONNECTED;
	}
	g_wantConnected = 1;
	g_connectRequest = 1;
	sceKernelSignalSema(g_wake, 1);
	return 0;
}

int sceNetApctlDisconnect(void) {
	g_wantConnected = 0;
	g_connectRequest = 0;
	g_disconnectRequest = 1;
	sceKernelSignalSema(g_wake, 1);
	return 0;
}

int sceNetApctlGetState(int *state) {
	if (!g_inited) {
		return (int)SCE_NET_APCTL_ERROR_NOT_INIT;
	}
	if (!state || ((uintptr_t)state & 3) || !usbnet_uptr(state, 4)) {
		return (int)SCE_NET_APCTL_ERROR_INVALID_ARG;
	}
	*state = g_state;
	return 0;
}

static int add_handler(apctl_handler func, void *arg, int internal) {
	if (!usbnet_uptr((void *)func, 4)) {
		return -1;
	}
	sceKernelWaitSema(g_lock, 1, NULL);
	int games = 0, freeId = -1;
	for (int i = 0; i < MAX_HANDLERS; i++) {
		if (g_handlers[i].used && !g_handlers[i].internal) games++;
		if (g_handlers[i].used && g_handlers[i].func == func) {
			sceKernelSignalSema(g_lock, 1);
			return i;  /* Already there (PPSSPP keeps one). */
		}
		if (!g_handlers[i].used && freeId < 0) freeId = i;
	}
	int ret;
	if (!internal && games >= MAX_GAME_HANDLERS) {
		ret = (int)SCE_NET_APCTL_ERROR_TOO_MANY;
	} else if (freeId < 0) {
		ret = (int)SCE_NET_APCTL_ERROR_TOO_MANY;
	} else {
		g_handlers[freeId].used = 1;
		g_handlers[freeId].internal = internal;
		g_handlers[freeId].func = func;
		g_handlers[freeId].arg = arg;
		ret = freeId;
	}
	sceKernelSignalSema(g_lock, 1);
	return ret;
}

static int del_handler(int id, int internal) {
	if (!internal && (u32)id >= MAX_GAME_HANDLERS) {
		return (int)SCE_NET_APCTL_ERROR_BAD_HANDLER_ID;
	}
	if ((u32)id >= MAX_HANDLERS || !g_handlers[id].used) {
		return (int)SCE_NET_APCTL_ERROR_INVALID_ID;
	}
	sceKernelWaitSema(g_lock, 1, NULL);
	memset(&g_handlers[id], 0, sizeof(handler));
	sceKernelSignalSema(g_lock, 1);
	return 0;
}

int sceNetApctlAddHandler(apctl_handler func, void *arg) {
	if (g_lock < 0) g_lock = sceKernelCreateSema("apctl_lock", 0, 1, 1, NULL);
	return add_handler(func, arg, 0);
}

int sceNetApctlDelHandler(int id) {
	return del_handler(id, 0);
}

int sceNetApctlAddInternalHandler(apctl_handler func, void *arg) {
	if (g_lock < 0) g_lock = sceKernelCreateSema("apctl_lock", 0, 1, 1, NULL);
	return add_handler(func, arg, 1);
}

int sceNetApctlDelInternalHandler(int id) {
	return del_handler(id, 1);
}

/* ---- GetInfo (DOC-30 6.3, sizes as PPSSPP sceNetApctlGetInfo) ---- */

static void ip_string(u32 netOrder, char out[16]) {
	const u8 *b = (const u8 *)&netOrder;
	mini_snprintf(out, 16, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
}

static int put(void *dst, const void *src, u32 len) {
	if (!dst || !usbnet_uptr(dst, len)) {
		return -1;
	}
	memcpy(dst, src, len);
	return 0;
}

int sceNetApctlGetInfo(int code, void *info) {
	const int connected = g_state == ST_GOT_IP;
	const pnou_hello_rep *h = &g_info.hello;
	char text[128];
	u32 v = 0;
	memset(text, 0, sizeof(text));
	switch (code) {
	case 0: strcpy(text, "psp-nou"); return put(info, text, 64);               /* PROFILE_NAME */
	case 1: return put(info, connected ? h->bssid : (const u8 *)text, 6);      /* BSSID */
	case 2: if (connected) memcpy(text, h->ssid, strnlen(h->ssid, 32)); return put(info, text, 32);  /* SSID: 32 bytes, no NUL needed */
	case 3: v = connected ? strnlen(h->ssid, 32) : 0; return put(info, &v, 4); /* SSID_LENGTH */
	case 4: v = 0; return put(info, &v, 4);                                    /* SECURITY_TYPE: NONE */
	case 5: { u8 b = connected ? 100 : 0; return put(info, &b, 1); }           /* STRENGTH */
	case 6: { u8 b = connected ? 1 : 0; return put(info, &b, 1); }             /* CHANNEL */
	case 7: { u8 b = 0; return put(info, &b, 1); }                             /* POWER_SAVE */
	case 8:  ip_string(connected ? h->ip : 0, text); return put(info, text, 16);       /* IP */
	case 9:  ip_string(connected ? h->netmask : 0, text); return put(info, text, 16);  /* SUBNETMASK */
	case 10: ip_string(connected ? h->gateway : 0, text); return put(info, text, 16);  /* GATEWAY */
	case 11: ip_string(connected ? h->dns1 : 0, text); return put(info, text, 16);     /* PRIMDNS */
	case 12: ip_string(connected ? h->dns2 : 0, text); return put(info, text, 16);     /* SECDNS */
	case 13: v = 0; return put(info, &v, 4);                                   /* USE_PROXY */
	case 14: return put(info, text, 128);                                      /* PROXY_URL */
	case 15: { u16 p = 0; return put(info, &p, 2); }                           /* PROXY_PORT */
	case 16: case 17: case 18: v = 0; return put(info, &v, 4);                 /* EAP, START_BROWSER, WIFISP */
	default: return (int)SCE_NET_APCTL_ERROR_INVALID_CODE;
	}
}
