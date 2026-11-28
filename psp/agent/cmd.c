/*
 * The host commands of the dev agent (DOC-66 sections 6 and 7): MOD_LDSTART, MOD_STUN, MOD_LIST
 * and A_RESET. They run in the work thread, one at a time (AGT-32). A load reads host0:, so the
 * rx thread must stay free to receive the I/O replies (AGT-25).
 */
#include <pspkernel.h>
#include <stdint.h>
#include <string.h>
#include <pspiofilemgr.h>
#include <psploadcore.h>
#include <pspmodulemgr.h>
#include <stdio.h>
#ifdef PNOU_SIM
#include <pspiofilemgr_kernel.h>
#include <stdlib.h>
#else
#include <pspsysmem_kernel.h>
#endif

#include "agent.h"
#include "ctl.h"

#define CMD_MAX     1536          /* the largest command payload (A_NATIVE: 1032) */
#define LIST_MAX    256

static SceUID g_thread = -1;
static SceUID g_ready = -1;        /* signalled when g_cmd holds a command */
static volatile int g_busy;
static volatile int g_running;
static pnou_hdr g_hdr;
static u8 g_cmd[CMD_MAX];
static char g_runner[PNOU_CTL_PATH_MAX] = PNOU_AGENT_RUNNER;
static u8 g_listBuf[sizeof(int32_t) + LIST_MAX * sizeof(pnou_mod_entry)];

/* Each command replies once. The next command can come at once after the reply, so the work is
 * free before the reply goes (AGT-32). The handlers copy g_cmd before they reply. */
static void reply(const void *p, u32 len) {
	const u8 type = g_hdr.type | PNOU_TYPE_REPLY;
	const u32 seq = g_hdr.seq;
	g_busy = 0;
	agent_send(type, seq, p, len, NULL, 0);
}

static void reply_ret(int32_t r) {
	reply(&r, sizeof(r));
}

static void reply_mod(int32_t ret, int32_t status, int32_t start_ret) {
	pnou_mod_reply r = { ret, status, start_ret, 0 };
	reply(&r, sizeof(r));
}

/* AGT-30 */
static void do_ldstart(void) {
	pnou_mod_ldstart q;
	if (g_hdr.length < sizeof(q)) return reply_mod(PNOU_SCE_ERRNO(PNOU_EINVAL), 0, 0);
	memcpy(&q, g_cmd, sizeof(q));
	q.path[sizeof(q.path) - 1] = 0;
	u32 arglen = q.arglen;
	if (arglen > g_hdr.length - sizeof(q)) arglen = g_hdr.length - sizeof(q);
	const SceUID uid = sceKernelLoadModule(q.path, 0, NULL);
	if (uid < 0) return reply_mod(uid, 0, 0);
	int status = 0;
	const int r = sceKernelStartModule(uid, arglen, arglen ? g_cmd + sizeof(q) : NULL, &status, NULL);
	if (r < 0) {
		sceKernelUnloadModule(uid);
		return reply_mod(uid, status, r);
	}
	reply_mod(uid, status, r);
}

static SceUID uid_by_name(const char *name) {
	SceModule *m = sceKernelFindModuleByName(name);
	return m ? m->modid : PNOU_A_NOMOD;
}

/* AGT-31 */
static void do_stun(void) {
	pnou_mod_stun q;
	if (g_hdr.length < sizeof(q)) return reply_mod(PNOU_SCE_ERRNO(PNOU_EINVAL), 0, 0);
	memcpy(&q, g_cmd, sizeof(q));
	q.name[sizeof(q.name) - 1] = 0;
	const SceUID uid = q.uid ? (SceUID)q.uid : uid_by_name(q.name);
	if (uid < 0) return reply_mod(uid, 0, uid);
	int status = 0;
	const int s = sceKernelStopModule(uid, 0, NULL, &status, NULL);
	if (s < 0) return reply_mod(s, status, s);
	reply_mod(sceKernelUnloadModule(uid), status, s);
}

static void do_list(void) {
	SceUID ids[LIST_MAX];
	int count = 0;
#ifdef PNOU_SIM
	if (sceKernelGetModuleIdList(ids, sizeof(ids), &count) < 0) count = 0;
#else
	u32 c = 0;
	if (sceKernelGetModuleIdListForKernel(ids, LIST_MAX, &c, 0) < 0) c = 0;
	count = (int)c;
#endif
	if (count > LIST_MAX) count = LIST_MAX;
	int32_t n = 0;
	for (int i = 0; i < count; i++) {
		SceModule *m = sceKernelFindModuleByUID(ids[i]);
		if (!m) continue;
		pnou_mod_entry e;
		memset(&e, 0, sizeof(e));
		e.uid = (u32)ids[i];
		strncpy(e.name, m->modname, sizeof(e.name) - 1);
		memcpy(g_listBuf + sizeof(n) + (u32)n * sizeof(e), &e, sizeof(e));
		n++;
	}
	/* AGT-14: the list must fit in one message. */
	const u32 limit = (AGENT_PAYLOAD - sizeof(n)) / sizeof(pnou_mod_entry);
	if ((u32)n > limit) n = (int32_t)limit;
	memcpy(g_listBuf, &n, sizeof(n));
	reply(g_listBuf, sizeof(n) + (u32)n * sizeof(pnou_mod_entry));
}

/* AGT-40, AGT-41: WIRE-93 order: reply, BYE, wait 100 ms, then the operation. */
static void do_reset(void) {
	pnou_ctl_req q;
	memset(&q, 0, sizeof(q));
	if (g_hdr.length < sizeof(q)) {
		const int32_t r = PNOU_SCE_ERRNO(PNOU_EINVAL);
		return reply(&r, sizeof(r));
	}
	memcpy(&q, g_cmd, sizeof(q));
	q.path[sizeof(q.path) - 1] = 0;
	if (q.op == 0) {
		q.op = PNOU_CTL_LOADEXEC;
		memcpy(q.path, g_runner, sizeof(q.path));
	}
	const int err = pnou_ctl_check(&q);
	const int32_t r = err ? PNOU_SCE_ERRNO(err) : 0;
	reply(&r, sizeof(r));
	if (err) return;
	const u32 reason = PNOU_BYE_CTL;
	agent_send(PNOU_BYE, 0, &reason, sizeof(reason), NULL, 0);
	sceKernelDelayThread(100000);
	agent_session_down();
	pnou_ctl_do(&q);  /* Returns only on failure. */
	agent_log("pnou_agent: reset failed");
}

/* ---- AGT-08: the agent replaces its own file ------------------------------------------------ */

static void *alloc_block(u32 size, SceUID *id) {
#ifdef PNOU_SIM
	*id = 1;
	return malloc(size);
#else
	*id = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER, "pnou_agent_update", PSP_SMEM_Low, size, NULL);
	if (*id < 0) *id = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_KERNEL, "pnou_agent_update", PSP_SMEM_Low, size, NULL);
	return *id < 0 ? NULL : sceKernelGetBlockHeadAddr(*id);
#endif
}

static void free_block(SceUID id, void *p) {
#ifdef PNOU_SIM
	(void)id;
	free(p);
#else
	(void)p;
	if (id >= 0) sceKernelFreePartitionMemory(id);
#endif
}

static int write_all(const char *path, const void *data, int size) {
	const SceUID fd = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
	if (fd < 0) return fd;
	const int n = sceIoWrite(fd, data, size);
	sceIoClose(fd);
	return n == size ? 0 : (n < 0 ? n : PNOU_A_EIO);
}

/* Reads PNOU_AGENT_UPDATE_SRC, writes PNOU_AGENT_SELF ".new", checks it, then puts it in place.
 * The new agent runs after the next LoadExec or boot (reset runner). ret = the size. */
static void do_update(void) {
	static const char tmp[] = PNOU_AGENT_SELF ".new";
	const SceUID in = sceIoOpen(PNOU_AGENT_UPDATE_SRC, PSP_O_RDONLY, 0);
	if (in < 0) return reply_ret(in);
	const int size = (int)sceIoLseek(in, 0, PSP_SEEK_END);
	sceIoLseek(in, 0, PSP_SEEK_SET);
	if (size < 64 || size > PNOU_AGENT_SIZE_MAX) {
		sceIoClose(in);
		return reply_ret(PNOU_SCE_ERRNO(PNOU_EINVAL));
	}
	SceUID block;
	u8 *buf = alloc_block((u32)size, &block);
	if (!buf) {
		sceIoClose(in);
		return reply_ret(PNOU_SCE_ERRNO(12));  /* ENOMEM */
	}
	const int got = sceIoRead(in, buf, size);
	sceIoClose(in);
	int32_t r = got == size ? 0 : PNOU_A_EIO;
	/* A PRX is an ELF ("\x7fELF") or a packed PSP file ("~PSP"). */
	if (!r && memcmp(buf, "\x7f" "ELF", 4) != 0 && memcmp(buf, "~PSP", 4) != 0) r = PNOU_SCE_ERRNO(PNOU_EINVAL);
	if (!r) r = write_all(tmp, buf, size);
	if (!r) {
		SceIoStat st;
		memset(&st, 0, sizeof(st));
		if (sceIoGetstat(tmp, &st) < 0 || st.st_size != size) r = PNOU_A_EIO;
	}
	if (!r) {
		sceIoRemove(PNOU_AGENT_SELF);
		if (sceIoRename(tmp, PNOU_AGENT_SELF) < 0) {
			/* Some file systems want the new name without the device. Else write in place. */
			if (sceIoRename(tmp, PNOU_AGENT_SELF + 4) < 0) r = write_all(PNOU_AGENT_SELF, buf, size);
		}
	}
	free_block(block, buf);
	if (!r) {
		agent_log("pnou_agent: updated " PNOU_AGENT_SELF ". It runs after the next reset.");
		r = size;
	}
	reply_ret(r);
}

/* ---- AGT-60: one NATIVE run ------------------------------------------------------------------ */

static char g_nativeLog[1024];
static int g_nativeLogLen;

static void nlog(const char *fmt, int a, int b, int c, const char *text) {
	if (g_nativeLogLen >= (int)sizeof(g_nativeLog) - 1) return;
	char line[200];
	snprintf(line, sizeof(line), fmt, text, a, b, c);
	const int n = (int)strlen(line);
	const int room = (int)sizeof(g_nativeLog) - 1 - g_nativeLogLen;
	memcpy(g_nativeLog + g_nativeLogLen, line, n < room ? n : room);
	g_nativeLogLen += n < room ? n : room;
	g_nativeLog[g_nativeLogLen] = 0;
}

/* "path arg1 arg2" to "path NUL arg1 NUL arg2 NUL", as PSPLINK (AGT-34). Returns the length. */
static int start_args(const pnou_native_mod *m, char *out, int max) {
	int n = 0;
	const int pl = (int)strnlen(m->path, sizeof(m->path));
	if (pl + 1 > max) return 0;
	memcpy(out, m->path, pl);
	out[pl] = 0;
	n = pl + 1;
	const char *a = m->args;
	const char *end = m->args + strnlen(m->args, sizeof(m->args));
	while (a < end) {
		while (a < end && *a == ' ') a++;
		const char *w = a;
		while (a < end && *a != ' ') a++;
		if (a > w && n + (a - w) + 1 <= max) {
			memcpy(out + n, w, a - w);
			n += (int)(a - w);
			out[n++] = 0;
		}
	}
	return n;
}

static void do_native(void) {
	static pnou_native_req q;
	if (g_hdr.length < sizeof(q)) return reply_ret(PNOU_SCE_ERRNO(PNOU_EINVAL));
	memcpy(&q, g_cmd, sizeof(q));
	q.finish[sizeof(q.finish) - 1] = 0;
	if (q.count == 0 || q.count > PNOU_NATIVE_MODS || !q.finish[0]) return reply_ret(PNOU_SCE_ERRNO(PNOU_EINVAL));
	for (u32 i = 0; i < q.count; i++) {
		q.mods[i].path[sizeof(q.mods[i].path) - 1] = 0;
		q.mods[i].args[sizeof(q.mods[i].args) - 1] = 0;
	}
	/* The result text goes next to the finish file. */
	char logPath[PNOU_NATIVE_PATH_MAX + 16];
	strcpy(logPath, q.finish);
	char *slash = strrchr(logPath, '/');
	if (!slash) return reply_ret(PNOU_SCE_ERRNO(PNOU_EINVAL));
	strcpy(slash + 1, "__native.txt");
	sceIoRemove(q.finish);
	sceIoRemove(logPath);

	/* WIRE-93 order: reply, BYE, then the link goes. */
	reply_ret(0);
	const u32 reason = PNOU_BYE_CTL;
	agent_send(PNOU_BYE, 0, &reason, sizeof(reason), NULL, 0);
	sceKernelDelayThread(100000);
	agent_session_down();
	agent_link_release();

	g_nativeLogLen = 0;
	g_nativeLog[0] = 0;
	SceUID uids[PNOU_NATIVE_MODS];
	u32 started = 0;
	static char args[PNOU_NATIVE_PATH_MAX + PNOU_NATIVE_ARGS_MAX + 8];
	for (u32 i = 0; i < q.count; i++) {
		const SceUID uid = sceKernelLoadModule(q.mods[i].path, 0, NULL);
		if (uid < 0) {
			nlog("load %s failed 0x%08X\n", uid, 0, 0, q.mods[i].path);
			break;
		}
		const int al = start_args(&q.mods[i], args, sizeof(args));
		int status = 0;
		const int r = sceKernelStartModule(uid, al, args, &status, NULL);
		nlog("start %s uid 0x%08X ret 0x%08X status 0x%08X\n", uid, r, status, q.mods[i].path);
		if (r < 0) {
			sceKernelUnloadModule(uid);
			break;
		}
		uids[started++] = uid;
	}
	/* Wait for the finish file (TEST-14), or the time limit. */
	int finished = 0;
	if (started == q.count) {
		for (u32 t = 0; t < q.timeout_ms; t += 200) {
			SceIoStat st;
			memset(&st, 0, sizeof(st));
			if (sceIoGetstat(q.finish, &st) >= 0) {
				finished = 1;
				break;
			}
			sceKernelDelayThread(200000);
		}
		sceKernelDelayThread(300000);  /* the test closes its files */
	}
	nlog("%s finished %d\n", finished, 0, 0, "run");
	/* DEV-10: stop and unload from the top. */
	while (started > 0) {
		const SceUID uid = uids[--started];
		int status = 0;
		const int s = sceKernelStopModule(uid, 0, NULL, &status, NULL);
		const int u = s >= 0 ? sceKernelUnloadModule(uid) : s;
		nlog("%sstop uid 0x%08X ret 0x%08X unload 0x%08X\n", uid, s, u, "");
	}
	write_all(logPath, g_nativeLog, g_nativeLogLen);
	agent_link_resume();  /* the alive thread sends A_HELLO */
}

int agent_cmd_diag(char *out, int max) {
	return snprintf(out, max, "work busy=%d command=0x%02x seq=%u runner=%s\n", g_busy, g_busy ? g_hdr.type : 0,
		(unsigned)(g_busy ? g_hdr.seq : 0), g_runner);
}

static int work_thread(SceSize args, void *argp) {
	while (g_running) {
		SceUInt t = 200000;
		if (sceKernelWaitSema(g_ready, 1, &t) < 0) continue;
		if (!g_running) break;
		switch (g_hdr.type) {
		case PNOU_MOD_LDSTART: do_ldstart(); break;
		case PNOU_MOD_STUN: do_stun(); break;
		case PNOU_MOD_LIST: do_list(); break;
		case PNOU_A_RESET: do_reset(); break;
		case PNOU_A_UPDATE: do_update(); break;
		case PNOU_A_NATIVE: do_native(); break;
		default: {
			const int32_t r = PNOU_A_ENOTSUP;
			reply(&r, sizeof(r));
			break;
		}
		}
	}
	return sceKernelExitDeleteThread(0);
}

int agent_cmd_post(const pnou_hdr *h, const u8 *payload) {
	if (g_busy || h->length > CMD_MAX) {
		const int32_t r = g_busy ? PNOU_A_EBUSY : PNOU_SCE_ERRNO(PNOU_EMSGSIZE);
		agent_send(h->type | PNOU_TYPE_REPLY, h->seq, &r, sizeof(r), NULL, 0);
		return -1;
	}
	g_busy = 1;
	g_hdr = *h;
	memcpy(g_cmd, payload, h->length);
	sceKernelSignalSema(g_ready, 1);
	return 0;
}

u32 agent_cmd_reset_flags(void) {
	return pnou_ctl_hello_flags();
}

/* "runner=<path>" in the start arguments (AGT-40). */
static void parse_args(SceSize args, const char *argp) {
	if (!argp) return;
	for (SceSize i = 0; i + 7 < args; i++) {
		if (strncmp(argp + i, "runner=", 7) == 0) {
			SceSize n = 0;
			while (i + 7 + n < args && argp[i + 7 + n] && argp[i + 7 + n] != ' ' && n < sizeof(g_runner) - 1) n++;
			memcpy(g_runner, argp + i + 7, n);
			g_runner[n] = 0;
			return;
		}
	}
}

int agent_cmd_init(SceSize args, const void *argp) {
	parse_args(args, argp);
	g_ready = sceKernelCreateSema("pnou_agent_cmd", 0, 0, 1, NULL);
	if (g_ready < 0) return -1;
	g_running = 1;
	g_thread = sceKernelCreateThread("pnou_agent_work", work_thread, 0x18, 0x4000, 0, NULL);
	if (g_thread < 0) return -1;
	sceKernelStartThread(g_thread, 0, NULL);
	return 0;
}

void agent_cmd_exit(void) {
	g_running = 0;
	if (g_thread >= 0) {
		sceKernelSignalSema(g_ready, 1);
		SceUInt t = 2000000;
		sceKernelWaitThreadEnd(g_thread, &t);
	}
	g_thread = -1;
	if (g_ready >= 0) sceKernelDeleteSema(g_ready);
	g_ready = -1;
}
