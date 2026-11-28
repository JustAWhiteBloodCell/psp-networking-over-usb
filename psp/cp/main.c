/*
 * pnou_cp.prx - component K (DOC-65 section 7, DEV-40): copies one file, then waits to be unloaded.
 *
 *   ldstart host0:/psp/pnou_cp.prx <source> <destination>
 *
 * The destination must be in an allowed folder (DEV-40). The result goes to host0:/__cp_result.txt:
 * "ok <bytes>" or "error <text> 0x<code>". The module does not return from main: on the PSP that
 * calls sceKernelExitGame (see PT_EXIT in pnoutest.h).
 */
#include <pspiofilemgr.h>
#include <pspkernel.h>
#include <stdio.h>
#include <string.h>

PSP_MODULE_INFO("pnou_cp", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER);
PSP_HEAP_SIZE_KB(64);

#define RESULT "host0:/__cp_result.txt"

/* DEV-40, and the runner of the dev agent (DOC-66 7). */
static const char *const kAllowed[] = {
	"ms0:/seplugins/psp-nou/", "ms0:/PSP/GAME/PNOUTEST/", "ms0:/PSP/GAME/PNOURUN/", "ms0:/seplugins/psp-nou.ini",
	"ms0:/seplugins/game.txt",  /* the PRO game plugin list: A (SHIM-02) */
	"ef0:/seplugins/psp-nou/", "ef0:/PSP/GAME/PNOUTEST/", "ef0:/PSP/GAME/PNOURUN/", "ef0:/seplugins/psp-nou.ini",
	"ef0:/seplugins/game.txt",
	"host0:/",  /* results back to the host (the NATIVE run, AGT-60) */
};

static int lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

/* Games for the CFW ISO loader: only .cso and .iso files, only in <root>/ISO/. */
static int is_game_image(const char *dst) {
	static const char *const roots[] = { "ms0:/ISO/", "ef0:/ISO/" };
	const size_t len = strlen(dst);
	if (len < 5) return 0;
	const char *ext = dst + len - 4;
	if (!((lower(ext[0]) == '.' && lower(ext[1]) == 'c' && lower(ext[2]) == 's' && lower(ext[3]) == 'o') ||
	      (lower(ext[0]) == '.' && lower(ext[1]) == 'i' && lower(ext[2]) == 's' && lower(ext[3]) == 'o'))) return 0;
	for (unsigned i = 0; i < 2; i++) {
		size_t n = 0;
		while (roots[i][n] && lower((unsigned char)dst[n]) == lower((unsigned char)roots[i][n])) n++;
		if (!roots[i][n] && !strchr(dst + n, '/')) return 1;
	}
	return 0;
}

static int allowed(const char *dst) {
	if (strstr(dst, "..")) return 0;
	if (is_game_image(dst)) return 1;
	for (unsigned i = 0; i < sizeof(kAllowed) / sizeof(kAllowed[0]); i++) {
		const char *a = kAllowed[i];
		size_t n = 0;
		while (a[n] && lower((unsigned char)dst[n]) == lower((unsigned char)a[n])) n++;
		if (!a[n]) return 1;
	}
	return 0;
}

static void result(const char *text) {
	const SceUID fd = sceIoOpen(RESULT, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
	if (fd >= 0) {
		sceIoWrite(fd, text, strlen(text));
		sceIoClose(fd);
	}
}

static void fail(const char *what, int code) {
	char text[96];
	snprintf(text, sizeof(text), "error %s 0x%08X\n", what, (unsigned)code);
	result(text);
}

static char g_buf[65536];

#define PROGRESS "host0:/__cp_progress.txt"

static void progress(int total) {
	char text[32];
	snprintf(text, sizeof(text), "%d\n", total);
	const SceUID fd = sceIoOpen(PROGRESS, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
	if (fd >= 0) {
		sceIoWrite(fd, text, strlen(text));
		sceIoClose(fd);
	}
}

static void copy(const char *src, const char *dst) {
	if (!allowed(dst)) return fail("destination not allowed (DEV-40)", 0);
	char tmp[256];
	snprintf(tmp, sizeof(tmp), "%s.new", dst);
	const SceUID in = sceIoOpen(src, PSP_O_RDONLY, 0);
	if (in < 0) return fail("open source", in);
	const SceUID out = sceIoOpen(tmp, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
	if (out < 0) {
		sceIoClose(in);
		return fail("open destination", out);
	}
	int total = 0, shown = 0, n;
	while ((n = sceIoRead(in, g_buf, sizeof(g_buf))) > 0) {
		const int w = sceIoWrite(out, g_buf, n);
		if (w != n) {
			sceIoClose(in);
			sceIoClose(out);
			return fail("write", w);
		}
		total += n;
		if (total - shown >= 16 << 20) progress(shown = total);  /* each 16 MiB: the harness shows it */
	}
	sceIoClose(in);
	sceIoClose(out);
	if (n < 0) return fail("read", n);
	SceIoStat st;
	memset(&st, 0, sizeof(st));
	if (sceIoGetstat(tmp, &st) < 0 || st.st_size != total) return fail("check size", (int)st.st_size);
	sceIoRemove(dst);
	int r = sceIoRename(tmp, dst);
	if (r < 0) r = sceIoRename(tmp, dst + 4);  /* the new name without the device */
	if (r < 0) return fail("rename", r);
	char text[48];
	snprintf(text, sizeof(text), "ok %d\n", total);
	result(text);
}

int main(int argc, char *argv[]) {
	if (argc < 3) {
		fail("usage: pnou_cp.prx <source> <destination>", argc);
	} else {
		copy(argv[1], argv[2]);
	}
	sceKernelExitDeleteThread(0);  /* not a return: see the file comment */
	return 0;
}
