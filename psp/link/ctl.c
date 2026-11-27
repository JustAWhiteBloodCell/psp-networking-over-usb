/*
 * CTL: restart commands from the host (DOC-10 section 10, DEC-23).
 *
 * Each operation is in the build only if its define is 1 (WIRE-90). PNOU_ENABLE_CTL sets the
 * default of all three. A release build uses "make CTL=0": then this file has no restart code.
 */
#include <pspkernel.h>
#include <string.h>
#include <systemctrl.h>
#ifndef PNOU_SIM
#include <psploadexec_kernel.h>
#endif

#include "ctl.h"

#if PNOU_ENABLE_CTL_COLD_RESET
#define NID_POWER_COLD_RESET 0x0442D852u  /* scePower.scePowerRequestColdReset (user NIDs are stable) */
static int (*find_cold_reset(void))(int) {
	return (int (*)(int))(uintptr_t)sctrlHENFindFunction("scePower_Service", "scePower", NID_POWER_COLD_RESET);
}
#endif

#if PNOU_ENABLE_CTL_LOADEXEC
static char g_path[PNOU_CTL_PATH_MAX];  /* LoadExec reads the path after the call returns to the kernel */

static int lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

/* WIRE-94 */
static int path_ok(const char *p) {
	const size_t n = strnlen(p, PNOU_CTL_PATH_MAX);
	if (n >= PNOU_CTL_PATH_MAX || n < 9) return 0;
	if (strncmp(p, "ms0:/", 5) != 0 && strncmp(p, "ef0:/", 5) != 0) return 0;
	const char *e = p + n - 4;
	return e[0] == '.' && lower(e[1]) == 'p' && lower(e[2]) == 'b' && lower(e[3]) == 'p';
}
#endif

u16 pnou_ctl_hello_flags(void) {
	u16 f = 0;
#if PNOU_ENABLE_CTL_EXIT_VSH
	f |= PNOU_HELLO_F_CTL_EXIT_VSH;
#endif
#if PNOU_ENABLE_CTL_LOADEXEC
	f |= PNOU_HELLO_F_CTL_LOADEXEC;
#endif
#if PNOU_ENABLE_CTL_COLD_RESET
	if (find_cold_reset()) f |= PNOU_HELLO_F_CTL_COLD_RESET;
#endif
	return f;
}

int pnou_ctl_check(const pnou_ctl_req *q) {
	switch (q->op) {
#if PNOU_ENABLE_CTL_EXIT_VSH
	case PNOU_CTL_EXIT_VSH:
		return 0;
#endif
#if PNOU_ENABLE_CTL_LOADEXEC
	case PNOU_CTL_LOADEXEC:
		return path_ok(q->path) ? 0 : PNOU_EINVAL;
#endif
#if PNOU_ENABLE_CTL_COLD_RESET
	case PNOU_CTL_COLD_RESET:
		return find_cold_reset() ? 0 : PNOU_EOPNOTSUPP;
#endif
	default:
		return PNOU_EOPNOTSUPP;  /* WIRE-95 */
	}
}

int pnou_ctl_do(const pnou_ctl_req *q) {
	switch (q->op) {
#if PNOU_ENABLE_CTL_EXIT_VSH
	case PNOU_CTL_EXIT_VSH:
		return sctrlKernelExitVSH(NULL);
#endif
#if PNOU_ENABLE_CTL_LOADEXEC
	case PNOU_CTL_LOADEXEC: {
		memcpy(g_path, q->path, sizeof(g_path));
		g_path[sizeof(g_path) - 1] = 0;
		struct SceKernelLoadExecVSHParam param;
		memset(&param, 0, sizeof(param));
		param.size = sizeof(param);
		param.args = strlen(g_path) + 1;
		param.argp = g_path;
		param.key = "game";
		return sctrlKernelLoadExecVSHMs2(g_path, &param);
	}
#endif
#if PNOU_ENABLE_CTL_COLD_RESET
	case PNOU_CTL_COLD_RESET: {
		int (*cold_reset)(int) = find_cold_reset();
		return cold_reset ? cold_reset(0) : -1;
	}
#endif
	default:
		(void)q;
		return -1;
	}
}
