/*
 * usbnet_shim.prx - component A (DOC-20): makes the game see a ready WLAN, sends the firmware
 * network module loads to psp-nou, and replaces the netconf dialog. It does no network I/O.
 *
 * Load redirection (DOC-20 3): the first load of a file in table 3.1 loads usbnet.prx (B-u). The
 * next loads get usbnet_stub.prx, an empty module. Thus, the utility module can load, start, stop
 * and unload four modules as it does with the firmware, and A needs no start/stop hooks (SHIM-07,
 * SHIM-20). B-k (usbnet_link.prx) is loaded before B-u, because B-u imports it.
 */
#include <pspkernel.h>
#include <pspsdk.h>
#include <psputility.h>
#include <psputilsforkernel.h>
#include <psputility_netconf.h>
#include <stdlib.h>
#include <string.h>
#include <systemctrl.h>

#include "hook.h"

PSP_MODULE_INFO("usbnet_shim", 0x1007, 1, 0);

#define NID_LOAD_MODULE           0x977DE386
#define NID_WLAN_SWITCH_STATE     0xD7763699
#define NID_WLAN_POWER_ON         0x93440B11
#define NID_NETCONF_INIT_START    0x4DB1E739
#define NID_NETCONF_UPDATE        0x91E70E35
#define NID_NETCONF_GET_STATUS    0x6332AA39
#define NID_NETCONF_SHUTDOWN      0xF88155F6
#define NID_CHECK_NET_PARAM       0x5EEE6548
#define NID_APCTL_CONNECT         0xCFB957C6
#define NID_APCTL_GET_STATE       0x5DEAC81B

#define APCTL_ERROR_TIMEOUT       0x80410A0B  /* SHIM-30, Q-05 */
#define NETCONF_TIMEOUT_US        10000000

/* ---- configuration (DOC-20 section 5) ---- */

static struct {
	int enable, netconf, wlan_force;
	char usbnet_path[128];
	char dir[128];   /* the folder of usbnet_path: usbnet_link.prx and usbnet_stub.prx are there */
} g_cfg = { 1, 1, 1, "ms0:/seplugins/psp-nou/usbnet.prx", "ms0:/seplugins/psp-nou" };

static void parse_config(char *text) {
	for (char *line = text; line && *line;) {
		char *next = strchr(line, '\n');
		if (next) *next++ = 0;
		char *cr = strchr(line, '\r');
		if (cr) *cr = 0;
		char *eq = strchr(line, '=');
		if (eq && line[0] != '#') {
			*eq = 0;
			const char *v = eq + 1;
			if (strcmp(line, "enable") == 0) g_cfg.enable = strtol(v, NULL, 10);
			else if (strcmp(line, "netconf") == 0) g_cfg.netconf = strtol(v, NULL, 10);
			else if (strcmp(line, "wlan_force") == 0) g_cfg.wlan_force = strtol(v, NULL, 10);
			else if (strcmp(line, "usbnet_path") == 0) strncpy(g_cfg.usbnet_path, v, sizeof(g_cfg.usbnet_path) - 1);
		}
		line = next;
	}
	strncpy(g_cfg.dir, g_cfg.usbnet_path, sizeof(g_cfg.dir) - 1);
	char *slash = strrchr(g_cfg.dir, '/');
	if (slash) *slash = 0;
}

/* SHIM-12: "config=<path>" in the start arguments, else <root>/seplugins/psp-nou.ini. */
static void load_config(SceSize args, const char *argp) {
	char path[128] = "ms0:/seplugins/psp-nou.ini";
	if (argp && args > 4) {
		if (strncmp(argp, "ef0:", 4) == 0) {
			strcpy(path, "ef0:/seplugins/psp-nou.ini");  /* PSP Go internal storage (DOC-20 5) */
			strcpy(g_cfg.usbnet_path, "ef0:/seplugins/psp-nou/usbnet.prx");
		}
		for (SceSize i = 0; i + 7 < args; i++) {
			if (strncmp(argp + i, "config=", 7) == 0) {
				strncpy(path, argp + i + 7, sizeof(path) - 1);
				path[sizeof(path) - 1] = 0;
				char *end = strchr(path, ' ');
				if (end) *end = 0;
				break;
			}
		}
	}
	static char text[1024];
	SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
	if (fd >= 0) {
		const int n = sceIoRead(fd, text, sizeof(text) - 1);
		sceIoClose(fd);
		text[n > 0 ? n : 0] = 0;
		parse_config(text);
	} else {
		parse_config(NULL);
	}
}

/* ---- hooks: save the first words of each function, so module_stop can put them back (DEV-20) ---- */

#define MAX_HOOKS 10
#define NID_HIJACK_FUNCTION 0xDB39A3EC  /* sctrlHENHijackFunction: ARK-4 has it, PRO does not */
#define NID_FLUSH_CACHE     0x17691875  /* sctrlFlushCache: same */

typedef struct hook {
	u32 addr;
	u32 saved[4];
	SctrlFunctionPatchData patch;               /* for sctrlHENHijackFunction */
	u32 tramp[HOOK_TRAMP_WORDS];                /* for the own hook (hook.c) */
} hook;
static hook g_hooks[MAX_HOOKS];
static int g_hookCount;
static int g_cfwHijack = -1;  /* -1 not checked, 0 own hooks, 1 CFW hooks */

/* The import of a function that the CFW does not export is not linked: do not call it. */
static int cfw_has(u32 nid) {
	return sctrlHENFindFunction("SystemControl", "SystemCtrlForKernel", nid) != 0;
}

static void flush_caches(void) {
	if (g_cfwHijack == 1) {
		sctrlFlushCache();
	} else {
		sceKernelDcacheWritebackInvalidateAll();
		sceKernelIcacheInvalidateAll();
	}
}

/*
 * Hooks the function at addr. Returns the original function (a trampoline for the own hook), or
 * NULL. want_orig: the caller calls the original; then a hook with no original is not made.
 */
static void *hijack2(u32 addr, void *func, int want_orig) {
	if (!addr || g_hookCount >= MAX_HOOKS) {
		return NULL;
	}
	for (int i = 0; i < g_hookCount; i++) {
		if (g_hooks[i].addr == addr) return NULL;  /* User and kernel exports can be one function. */
	}
	if (g_cfwHijack < 0) {
		g_cfwHijack = cfw_has(NID_HIJACK_FUNCTION) && cfw_has(NID_FLUSH_CACHE);
	}
	hook *h = &g_hooks[g_hookCount];
	memcpy(h->saved, (void *)addr, sizeof(h->saved));
	void *orig = NULL;
	if (g_cfwHijack == 1) {
		sctrlHENHijackFunction(&h->patch, (void *)addr, func, &orig);
	} else {
		u32 patch[2];
		if (hook_build(addr, h->saved, (u32)func, (u32)h->tramp, want_orig, patch, h->tramp) < 0) {
			return NULL;  /* DOC-20 6: no hook. The firmware function stays. */
		}
		if (want_orig) {
			orig = h->tramp;
		}
		volatile u32 *t = (volatile u32 *)addr;
		t[0] = patch[0];
		t[1] = patch[1];
	}
	h->addr = addr;
	g_hookCount++;
	flush_caches();
	return orig;
}

static void *hijack(u32 addr, void *func) {
	return hijack2(addr, func, 1);
}

static void hijack_no_orig(u32 addr, void *func) {
	hijack2(addr, func, 0);
}

static void unhook_all(void) {
	for (int i = g_hookCount - 1; i >= 0; i--) {
		memcpy((void *)g_hooks[i].addr, g_hooks[i].saved, sizeof(g_hooks[i].saved));
	}
	g_hookCount = 0;
	flush_caches();
}

/* ---- WLAN state (SHIM-03, SHIM-04) ---- */

static int wlan_on(void) { return 1; }

/* ---- load redirection (DOC-20 3) ---- */

static SceUID (*g_loadUser)(const char *path, int flags, SceKernelLMOption *opt);
static SceUID (*g_loadKernel)(const char *path, int flags, SceKernelLMOption *opt);
static SceUID g_linkUid = -1;
static SceUID g_usbnetUid = -1;
static SceUID g_loadLock = -1;

static const char *const g_redirect[] = {
	"flash0:/kd/pspnet.prx",
	"flash0:/kd/pspnet_inet.prx",
	"flash0:/kd/pspnet_apctl.prx",
	"flash0:/kd/pspnet_resolver.prx",
};

static int lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

static int same_path(const char *a, const char *b) {
	for (; *a && *b; a++, b++) {
		if (lower(*a) != lower(*b)) return 0;
	}
	return *a == *b;
}

static int is_redirected(const char *path) {
	if (!path || !g_cfg.enable) return 0;
	for (unsigned i = 0; i < sizeof(g_redirect) / sizeof(g_redirect[0]); i++) {
		if (same_path(path, g_redirect[i])) return 1;
	}
	return 0;
}

static int module_exists(SceUID uid) {
	return uid >= 0 && sceKernelFindModuleByUID(uid) != NULL;
}

/* Loads and starts B-k if it is not loaded. */
static void ensure_link(void) {
	if (module_exists(g_linkUid) || sceKernelFindModuleByName("usbnet_link")) {
		return;
	}
	char path[160];
	strcpy(path, g_cfg.dir);
	strcat(path, "/usbnet_link.prx");
	g_linkUid = g_loadKernel(path, 0, NULL);
	if (g_linkUid >= 0) {
		int status;
		sceKernelStartModule(g_linkUid, 0, NULL, &status, NULL);
	}
}

static SceUID redirect_load(const char *path, int flags, SceKernelLMOption *opt) {
	sceKernelWaitSema(g_loadLock, 1, NULL);
	ensure_link();
	SceUID uid;
	if (!module_exists(g_usbnetUid)) {
		uid = g_loadKernel(g_cfg.usbnet_path, flags, opt);
		g_usbnetUid = uid;
		if (uid < 0) {
			/* DOC-20 6: usbnet.prx is missing. The firmware stack loads instead. */
			uid = g_loadKernel(path, flags, opt);
		}
	} else {
		char stub[160];
		strcpy(stub, g_cfg.dir);
		strcat(stub, "/usbnet_stub.prx");
		uid = g_loadKernel(stub, flags, opt);
	}
	sceKernelSignalSema(g_loadLock, 1);
	return uid;
}

static SceUID hook_load_user(const char *path, int flags, SceKernelLMOption *opt) {
	if (!is_redirected(path)) {
		return g_loadUser(path, flags, opt);
	}
	/* The game called sceKernelLoadModule("flash0:/kd/pspnet*.prx") itself (DOC-20 3.2, way 2). */
	const u32 k1 = pspSdkSetK1(0);
	const SceUID r = redirect_load(path, flags, opt);
	pspSdkSetK1(k1);
	return r;
}

static SceUID hook_load_kernel(const char *path, int flags, SceKernelLMOption *opt) {
	return is_redirected(path) ? redirect_load(path, flags, opt) : g_loadKernel(path, flags, opt);
}

/* ---- netconf dialog (DOC-20 4) ---- */

static pspUtilityNetconfData *g_netconf;
static int g_netconfStatus;   /* 0 NONE, 1 INIT, 2 VISIBLE, 3 QUIT, 4 FINISHED */
static int g_netconfResult;
static u32 g_netconfStart;
static int (*g_origCheckNetParam)(int id);

static u32 usbnet_func(u32 nid) {
	return sctrlHENFindFunction("usbnet", "sceNetApctl", nid);
}

/* B-u is a user module and accepts only user pointers (UNET-60). Thus, A gives it a word in user
 * memory for sceNetApctlGetState. */
static int *g_userInt;

static int *user_int(void) {
	if (!g_userInt) {
		SceUID id = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER, "usbnet_shim", PSP_SMEM_Low, 4, NULL);
		if (id >= 0) g_userInt = sceKernelGetBlockHeadAddr(id);
	}
	return g_userInt;
}

static int netconf_init_start(pspUtilityNetconfData *data) {
	g_netconf = data;
	g_netconfStatus = 1;
	g_netconfResult = 0;
	g_netconfStart = sceKernelGetSystemTimeLow();
	int (*connect)(int) = (void *)usbnet_func(NID_APCTL_CONNECT);
	if (connect) {
		connect(1);  /* The game called sceNetApctlInit before the dialog. */
	}
	return 0;
}

static int netconf_update(int n) { return 0; }

static int netconf_get_status(void) {
	const int status = g_netconfStatus;
	if (status == 1) {
		g_netconfStatus = 2;  /* SHIM-32: no status is skipped */
	} else if (status == 2) {
		int (*get_state)(int *) = (void *)usbnet_func(NID_APCTL_GET_STATE);
		int *state = user_int();
		if (get_state && state && get_state(state) == 0 && *state == 4) {
			g_netconfStatus = 3;
		} else if (sceKernelGetSystemTimeLow() - g_netconfStart > NETCONF_TIMEOUT_US || !get_state) {
			g_netconfResult = (int)APCTL_ERROR_TIMEOUT;  /* SHIM-30 */
			g_netconfStatus = 3;
		}
	} else if (status == 4) {
		g_netconfStatus = 0;
	}
	return status;
}

static int netconf_shutdown_start(void) {
	const u32 k1 = pspSdkSetK1(0);
	if (g_netconf) {
		g_netconf->base.result = g_netconfResult;
	}
	pspSdkSetK1(k1);
	g_netconfStatus = 4;
	return 0;
}

static int check_net_param(int id) {
	return id == 1 ? 0 : g_origCheckNetParam(id);  /* Profile 1 exists (DOC-20 4). */
}

/* ---- module ---- */

int module_start(SceSize args, void *argp) {
	load_config(args, argp);
	if (!g_cfg.enable) {
		return 0;  /* SHIM-10 */
	}
	g_loadLock = sceKernelCreateSema("usbnet_shim", 0, 1, 1, NULL);
	if (g_cfg.wlan_force) {
		hijack_no_orig(sctrlHENFindFunction("sceWlan_Driver", "sceWlanDrv", NID_WLAN_SWITCH_STATE), wlan_on);
		hijack_no_orig(sctrlHENFindFunction("sceWlan_Driver", "sceWlanDrv", NID_WLAN_POWER_ON), wlan_on);
	}
	/* Q-02: the hook point. Both module manager entries go to the same check. */
	const u32 kernelLoad = sctrlHENFindFunction("sceModuleManager", "ModuleMgrForKernel", NID_LOAD_MODULE);
	const u32 userLoad = sctrlHENFindFunction("sceModuleManager", "ModuleMgrForUser", NID_LOAD_MODULE);
	if (kernelLoad) {
		g_loadKernel = hijack(kernelLoad, hook_load_kernel);
		if (g_loadKernel && userLoad && userLoad != kernelLoad) {
			g_loadUser = hijack(userLoad, hook_load_user);
		}
	}
	/* DOC-20 6: a hook target is not found. A does not redirect; the firmware stack loads. */
	if (g_cfg.netconf) {
		hijack_no_orig(sctrlHENFindFunction("sceUtility_Driver", "sceUtility", NID_NETCONF_INIT_START), netconf_init_start);
		hijack_no_orig(sctrlHENFindFunction("sceUtility_Driver", "sceUtility", NID_NETCONF_UPDATE), netconf_update);
		hijack_no_orig(sctrlHENFindFunction("sceUtility_Driver", "sceUtility", NID_NETCONF_GET_STATUS), netconf_get_status);
		hijack_no_orig(sctrlHENFindFunction("sceUtility_Driver", "sceUtility", NID_NETCONF_SHUTDOWN), netconf_shutdown_start);
		g_origCheckNetParam = hijack(sctrlHENFindFunction("sceUtility_Driver", "sceUtility", NID_CHECK_NET_PARAM), check_net_param);
	}
	return 0;
}

int module_stop(SceSize args, void *argp) {
	if (module_exists(g_usbnetUid)) {
		return 1;  /* DEV-21: unload usbnet.prx first */
	}
	unhook_all();
	if (g_loadLock >= 0) sceKernelDeleteSema(g_loadLock);
	return 0;
}
