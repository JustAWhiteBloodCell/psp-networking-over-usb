/* Host simulation of the PSP kernel APIs (see include/psp_sim.h). */
#define _GNU_SOURCE
#include "psp_sim.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "pspiofilemgr_kernel.h"
#ifndef PNOU_SIM_AGENT
#include "usbnet_link.h"
#endif

#define SCE_KERNEL_ERROR_WAIT_TIMEOUT ((int)0x800201A8)
#define SCE_KERNEL_ERROR_UNKNOWN_UID  ((int)0x800200CB)

/* ---- semaphores ---- */

#define MAX_SEMAS 1024
typedef struct sema {
	int used, count, max;
	pthread_mutex_t m;
	pthread_cond_t c;
} sema;
static sema g_semas[MAX_SEMAS];
static pthread_mutex_t g_tableLock = PTHREAD_MUTEX_INITIALIZER;

static sema *get_sema(SceUID id) {
	id -= 0x1000;
	if (id < 0 || id >= MAX_SEMAS || !g_semas[id].used) return NULL;
	return &g_semas[id];
}

SceUID sceKernelCreateSema(const char *name, SceUInt attr, int initVal, int maxVal, SceKernelSemaOptParam *option) {
	pthread_mutex_lock(&g_tableLock);
	for (int i = 0; i < MAX_SEMAS; i++) {
		if (!g_semas[i].used) {
			sema *s = &g_semas[i];
			s->used = 1;
			s->count = initVal;
			s->max = maxVal;
			pthread_mutex_init(&s->m, NULL);
			pthread_cond_init(&s->c, NULL);
			pthread_mutex_unlock(&g_tableLock);
			return 0x1000 + i;
		}
	}
	pthread_mutex_unlock(&g_tableLock);
	return -1;
}

int sceKernelDeleteSema(SceUID id) {
	sema *s = get_sema(id);
	if (!s) return SCE_KERNEL_ERROR_UNKNOWN_UID;
	pthread_mutex_lock(&s->m);
	s->used = 0;
	pthread_cond_broadcast(&s->c);
	pthread_mutex_unlock(&s->m);
	return 0;
}

int sceKernelSignalSema(SceUID id, int signal) {
	sema *s = get_sema(id);
	if (!s) return SCE_KERNEL_ERROR_UNKNOWN_UID;
	pthread_mutex_lock(&s->m);
	if (s->count + signal > s->max) {
		pthread_mutex_unlock(&s->m);
		return (int)0x8002019A;  /* SEMA_OVERFLOW */
	}
	s->count += signal;
	pthread_cond_broadcast(&s->c);
	pthread_mutex_unlock(&s->m);
	return 0;
}

int sceKernelWaitSema(SceUID id, int signal, SceUInt *timeout) {
	sema *s = get_sema(id);
	if (!s) return SCE_KERNEL_ERROR_UNKNOWN_UID;
	struct timespec deadline;
	if (timeout) {
		clock_gettime(CLOCK_REALTIME, &deadline);
		deadline.tv_sec += *timeout / 1000000;
		deadline.tv_nsec += (long)(*timeout % 1000000) * 1000;
		if (deadline.tv_nsec >= 1000000000) {
			deadline.tv_sec++;
			deadline.tv_nsec -= 1000000000;
		}
	}
	pthread_mutex_lock(&s->m);
	while (s->used && s->count < signal) {
		if (timeout) {
			if (pthread_cond_timedwait(&s->c, &s->m, &deadline) == ETIMEDOUT) {
				pthread_mutex_unlock(&s->m);
				return SCE_KERNEL_ERROR_WAIT_TIMEOUT;
			}
		} else {
			pthread_cond_wait(&s->c, &s->m);
		}
	}
	if (!s->used) {
		pthread_mutex_unlock(&s->m);
		return (int)0x800201B5;  /* WAIT_DELETE */
	}
	s->count -= signal;
	pthread_mutex_unlock(&s->m);
	return 0;
}

int sceKernelReferSemaStatus(SceUID id, SceKernelSemaInfo *info) {
	sema *s = get_sema(id);
	if (!s) return SCE_KERNEL_ERROR_UNKNOWN_UID;
	pthread_mutex_lock(&s->m);
	info->currentCount = s->count;
	info->maxCount = s->max;
	pthread_mutex_unlock(&s->m);
	return 0;
}

/* ---- threads ---- */

#define MAX_THREADS 256
typedef struct thread {
	int used;
	pthread_t pt;
	SceKernelThreadEntry entry;
	SceSize arglen;
	void *args;
} thread;
static thread g_threads[MAX_THREADS];
static __thread int t_threadId = 0;

static void *thread_main(void *p) {
	thread *t = p;
	t_threadId = 0x4000 + (int)(t - g_threads);
	const int r = t->entry(t->arglen, t->args);
	return (void *)(intptr_t)r;
}

SceUID sceKernelCreateThread(const char *name, SceKernelThreadEntry entry, int prio, int stack, SceUInt attr, SceKernelThreadOptParam *opt) {
	pthread_mutex_lock(&g_tableLock);
	for (int i = 0; i < MAX_THREADS; i++) {
		if (!g_threads[i].used) {
			memset(&g_threads[i], 0, sizeof(thread));
			g_threads[i].used = 1;
			g_threads[i].entry = entry;
			pthread_mutex_unlock(&g_tableLock);
			return 0x4000 + i;
		}
	}
	pthread_mutex_unlock(&g_tableLock);
	return -1;
}

int sceKernelStartThread(SceUID thid, SceSize arglen, void *argp) {
	thread *t = &g_threads[thid - 0x4000];
	if (arglen) {
		t->args = malloc(arglen);  /* The PSP copies the arguments to the new stack. */
		memcpy(t->args, argp, arglen);
	}
	t->arglen = arglen;
	return pthread_create(&t->pt, NULL, thread_main, t) == 0 ? 0 : -1;
}

int sceKernelExitDeleteThread(int status) {
	pthread_detach(pthread_self());
	pthread_exit((void *)(intptr_t)status);
}

int sceKernelWaitThreadEnd(SceUID thid, SceUInt *timeout) {
	/* The simulated threads detach in ExitDeleteThread: wait for them by time only. */
	usleep(timeout ? (*timeout < 200000 ? *timeout : 200000) : 200000);
	return 0;
}

int sceKernelDelayThread(SceUInt delay) {
	usleep(delay);
	return 0;
}

int sceKernelGetThreadId(void) {
	return t_threadId ? t_threadId : 0x3FFF;  /* main thread */
}

unsigned int sceKernelGetSystemTimeLow(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (unsigned int)(ts.tv_sec * 1000000ull + ts.tv_nsec / 1000);
}

int sceKernelDevkitVersion(void) { return 0x06060010; }
int sceKernelGetModel(void) { return 0; }

/* ---- IO ----
 * host0:/ goes to an added "host" driver (the dev agent, DOC-66 section 5). With no driver, it is
 * the folder $PNOU_SIM_HOST0. Driver fds are DRV_FD_BASE and up. */

#define DRV_FD_BASE 0x10000
#define DRV_FILES   64
static PspIoDrv *g_hostDrv;
static PspIoDrvArg g_hostDrvArg;
static PspIoDrvFileArg g_drvFiles[DRV_FILES];
static int g_drvFileUsed[DRV_FILES];
static pthread_mutex_t g_drvLock = PTHREAD_MUTEX_INITIALIZER;

int sceIoAddDrv(PspIoDrv *drv) {
	if (strcmp(drv->name, "host") != 0 || g_hostDrv) return -1;
	g_hostDrvArg.drv = drv;
	g_hostDrvArg.arg = NULL;
	if (drv->funcs->IoInit) drv->funcs->IoInit(&g_hostDrvArg);
	g_hostDrv = drv;
	return 0;
}

int sceIoDelDrv(const char *name) {
	if (!g_hostDrv || strcmp(name, "host") != 0) return -1;
	if (g_hostDrv->funcs->IoExit) g_hostDrv->funcs->IoExit(&g_hostDrvArg);
	g_hostDrv = NULL;
	return 0;
}

/* The path after "host0:", or NULL if file is not a host0: path for the driver. */
static const char *drv_path(const char *file) {
	return g_hostDrv && strncmp(file, "host0:", 6) == 0 ? file + 6 : NULL;
}

static int drv_alloc(int flags) {
	pthread_mutex_lock(&g_drvLock);
	for (int i = 0; i < DRV_FILES; i++) {
		if (!g_drvFileUsed[i]) {
			g_drvFileUsed[i] = 1;
			memset(&g_drvFiles[i], 0, sizeof(g_drvFiles[i]));
			g_drvFiles[i].flags = (u32)flags;
			g_drvFiles[i].drv = &g_hostDrvArg;
			pthread_mutex_unlock(&g_drvLock);
			return i;
		}
	}
	pthread_mutex_unlock(&g_drvLock);
	return -1;
}

static void drv_free(int i) {
	pthread_mutex_lock(&g_drvLock);
	g_drvFileUsed[i] = 0;
	pthread_mutex_unlock(&g_drvLock);
}

static PspIoDrvFileArg *drv_file(SceUID fd) {
	const int i = fd - DRV_FD_BASE;
	return fd >= DRV_FD_BASE && i < DRV_FILES && g_drvFileUsed[i] ? &g_drvFiles[i] : NULL;
}

/* ms0:/ is the folder $PNOU_SIM_MS0 (if set). */
static int sim_ms0_path(const char *file, char *out, size_t max) {
	const char *root = getenv("PNOU_SIM_MS0");
	if (!root || strncmp(file, "ms0:/", 5) != 0) return 0;
	snprintf(out, max, "%s/%s", root, file + 5);
	return 1;
}

SceUID sceIoOpen(const char *file, int flags, int mode) {
	const char *dp = drv_path(file);
	if (dp) {
		const int i = drv_alloc(flags);
		if (i < 0) return (int)0x80010018;  /* EMFILE */
		const int r = g_hostDrv->funcs->IoOpen(&g_drvFiles[i], (char *)dp, flags, mode);
		if (r < 0) {
			drv_free(i);
			return r;
		}
		return DRV_FD_BASE + i;
	}
	char path[512];
	if (sim_ms0_path(file, path, sizeof(path))) {
		/* below */
	} else if (strncmp(file, "host0:/", 7) == 0) {
		const char *root = getenv("PNOU_SIM_HOST0");
		snprintf(path, sizeof(path), "%s/%s", root ? root : ".", file + 7);
	} else {
		return -1;
	}
	int f = 0;
	if (flags & PSP_O_RDONLY) f = O_RDONLY;
	if (flags & PSP_O_WRONLY) f = O_WRONLY;
	if (flags & PSP_O_CREAT) f |= O_CREAT;
	if (flags & PSP_O_TRUNC) f |= O_TRUNC;
	const int fd = open(path, f, 0644);
	return fd < 0 ? (int)(0x80010000u | (unsigned)errno) : fd;  /* as the PSP: 0x8001xxxx */
}

int sceIoRead(SceUID fd, void *data, SceSize size) {
	PspIoDrvFileArg *a = drv_file(fd);
	if (a) return g_hostDrv->funcs->IoRead(a, data, (int)size);
	return (int)read(fd, data, size);
}

int sceIoWrite(SceUID fd, const void *data, SceSize size) {
	PspIoDrvFileArg *a = drv_file(fd);
	if (a) return g_hostDrv->funcs->IoWrite(a, data, (int)size);
	return (int)write(fd, data, size);
}

int sceIoClose(SceUID fd) {
	PspIoDrvFileArg *a = drv_file(fd);
	if (a) {
		const int r = g_hostDrv->funcs->IoClose(a);
		if (r >= 0) drv_free(fd - DRV_FD_BASE);
		return r;
	}
	return close(fd);
}

SceOff sceIoLseek(SceUID fd, SceOff offset, int whence) {
	PspIoDrvFileArg *a = drv_file(fd);
	if (a) return g_hostDrv->funcs->IoLseek(a, offset, whence);
	return lseek(fd, offset, whence);
}

SceUID sceIoDopen(const char *dirname) {
	const char *dp = drv_path(dirname);
	if (!dp) return -1;
	const int i = drv_alloc(0);
	if (i < 0) return (int)0x80010018;
	const int r = g_hostDrv->funcs->IoDopen(&g_drvFiles[i], dp);
	if (r < 0) {
		drv_free(i);
		return r;
	}
	return DRV_FD_BASE + i;
}

int sceIoDread(SceUID fd, SceIoDirent *dir) {
	PspIoDrvFileArg *a = drv_file(fd);
	return a ? g_hostDrv->funcs->IoDread(a, dir) : -1;
}

int sceIoDclose(SceUID fd) {
	PspIoDrvFileArg *a = drv_file(fd);
	if (!a) return -1;
	const int r = g_hostDrv->funcs->IoDclose(a);
	if (r >= 0) drv_free(fd - DRV_FD_BASE);
	return r;
}

/* The calls on a path use a file arg that lives only for the call, as on the PSP. */
#define DRV_PATH_CALL(file, call) do { \
		const char *dp = drv_path(file); \
		if (!dp) return -1; \
		PspIoDrvFileArg a; \
		memset(&a, 0, sizeof(a)); \
		a.drv = &g_hostDrvArg; \
		return g_hostDrv->funcs->call; \
	} while (0)

int sceIoGetstat(const char *file, SceIoStat *st) {
	char p[512];
	if (sim_ms0_path(file, p, sizeof(p))) {
		struct stat hs;
		if (stat(p, &hs) < 0) return (int)(0x80010000u | (unsigned)errno);
		memset(st, 0, sizeof(*st));
		st->st_size = hs.st_size;
		st->st_mode = S_ISDIR(hs.st_mode) ? FIO_S_IFDIR : FIO_S_IFREG;
		return 0;
	}
	DRV_PATH_CALL(file, IoGetstat(&a, dp, st));
}

int sceIoRemove(const char *file) {
	char p[512];
	if (sim_ms0_path(file, p, sizeof(p))) return unlink(p) < 0 ? (int)(0x80010000u | (unsigned)errno) : 0;
	DRV_PATH_CALL(file, IoRemove(&a, dp));
}
int sceIoMkdir(const char *dir, SceMode mode) { DRV_PATH_CALL(dir, IoMkdir(&a, dp, mode)); }
int sceIoRmdir(const char *path) { DRV_PATH_CALL(path, IoRmdir(&a, dp)); }

int sceIoRename(const char *oldname, const char *newname) {
	char a1[512], a2[512];
	if (sim_ms0_path(oldname, a1, sizeof(a1))) {
		if (!sim_ms0_path(newname, a2, sizeof(a2))) return (int)0x80010016;  /* EINVAL */
		return rename(a1, a2) < 0 ? (int)(0x80010000u | (unsigned)errno) : 0;
	}
	const char *dn = drv_path(newname);
	const char *nn = dn ? dn : newname;  /* The PSP gives the new name with or without the device. */
	DRV_PATH_CALL(oldname, IoRename(&a, dp, nn));
}

int sceRtcGetCurrentTick(u64 *tick) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	*tick = ts.tv_sec * 1000000ull + ts.tv_nsec / 1000;
	return 0;
}

int sceWlanGetEtherAddr(u8 *mac) {
	static const u8 m[6] = { 0x00, 0x1d, 0xd9, 0x50, 0x4e, 0x55 };
	memcpy(mac, m, 6);
	return 0;
}

u32 sctrlKernelRand(void) { return (u32)rand(); }
int sctrlGetInitPARAM(const char *n, u16 *t, u32 *l, void *b) { return -1; }
static int sim_cold_reset(int code) {
	fprintf(stderr, "sim: ctl cold-reset\n");
	_exit(70 + 3);
}

#ifdef PNOU_SIM_VIA_AGENT
#include "pnou_agent_lib.h"
#endif

uintptr_t sctrlHENFindFunction(const char *m, const char *l, u32 nid) {
	if (strcmp(m, "scePower_Service") == 0 && strcmp(l, "scePower") == 0 && nid == 0x0442D852u) {
		return (uintptr_t)sim_cold_reset;
	}
#ifdef PNOU_SIM_VIA_AGENT
	/* The dev agent runs in this process (DEV-51). */
	if (strcmp(m, PNOU_AGENT_MODULE) == 0 && strcmp(l, PNOU_AGENT_LIBRARY) == 0) {
		switch (nid) {
		case NID_pnouAgentChanOpen: return (uintptr_t)pnouAgentChanOpen;
		case NID_pnouAgentChanClose: return (uintptr_t)pnouAgentChanClose;
		case NID_pnouAgentChanRead: return (uintptr_t)pnouAgentChanRead;
		case NID_pnouAgentChanWrite: return (uintptr_t)pnouAgentChanWrite;
		default: return 0;
		}
	}
#endif
	return 0;
}

int sctrlKernelExitVSH(struct SceKernelLoadExecVSHParam *param) {
	fprintf(stderr, "sim: ctl exit-vsh\n");
	_exit(70 + 1);
}

int sctrlKernelLoadExecVSHMs2(const char *file, struct SceKernelLoadExecVSHParam *param) {
	fprintf(stderr, "sim: ctl loadexec %s argp=%s key=%s\n", file, (const char *)param->argp, param->key);
	_exit(70 + 2);
}
int sceUtilityLoadNetModule(int module) { return 0; }
int sceUtilityUnloadNetModule(int module) { return 0; }

#ifndef PNOU_SIM_AGENT
/* ---- module start ---- */

int link_module_start(SceSize args, void *argp);
int usbnet_module_start(SceSize args, void *argp);

#ifdef PNOU_SIM_VIA_AGENT
/* DEV-51: the dev agent first (as the CFW loads it at boot), then B-k with link=agent. The agent
 * link is $PNOU_AGENT_SIM_PORT (pnou-agentd --link tcp-listen). host0: is the agent driver. */
int agent_module_start(SceSize args, void *argp);
int agent_session_up(void);

__attribute__((constructor)) void sim_start_modules(void) {
	if (agent_module_start(0, NULL) != 0) {
		fprintf(stderr, "sim: pnou_agent did not start\n");
		return;
	}
	for (int i = 0; i < 100 && !agent_session_up(); i++) usleep(50000);
	if (!agent_session_up()) {
		fprintf(stderr, "sim: no agent session after 5 s\n");
		return;
	}
	static char arg[] = "host0:/psp/usbnet_link.prx\0link=agent";
	if (link_module_start(sizeof(arg), arg) != 0) {
		fprintf(stderr, "sim: usbnet_link did not start (no agent channel)\n");
		return;
	}
	usbnet_module_start(0, NULL);
	pnou_link_info info;
	for (int i = 0; i < 100; i++) {
		if (pnouLinkGetInfo(&info) == 0 && info.session_up) return;
		usleep(50000);
	}
	fprintf(stderr, "sim: no psp-nou session after 5 s\n");
}
#else
__attribute__((constructor)) void sim_start_modules(void) {
	static char arg[] = "link=psplink";
	if (link_module_start(sizeof(arg), arg) != 0) {
		fprintf(stderr, "sim: usbnet_link did not start (no link)\n");
	}
	usbnet_module_start(0, NULL);
	pnou_link_info info;
	for (int i = 0; i < 60; i++) {
		if (pnouLinkGetInfo(&info) == 0 && info.session_up) {
			return;
		}
		usleep(50000);
	}
	fprintf(stderr, "sim: no session after 3 s\n");
}
#endif  /* PNOU_SIM_VIA_AGENT */
#endif
