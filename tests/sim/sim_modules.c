/*
 * Fake modules for the dev agent simulation (DOC-66 section 6). sceKernelLoadModule reads the file
 * with sceIoOpen, so a host0: path goes through the agent driver, as on the PSP. The file is text:
 *   name=<module name>   status=<module_start result>   startret=<sceKernelStartModule result>
 *   stopstatus=<module_stop result>   touch=<PSP path>: module_start writes this file (a test module
 *   that writes its finish file, AGT-60)
 * Start and stop print "sim: module_start <name> args=<a|b|c>" and "sim: module_stop <name>".
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pspiofilemgr_kernel.h"
#include "psploadcore.h"
#include "pspmodulemgr.h"

#define MAX_MODS 32
#define UID_BASE 0x04000101
#define ERR_UNKNOWN_MODULE ((int)0x8002012E)
#define ERR_FILE_READ ((int)0x8002014C)  /* SCE_KERNEL_ERROR_FILEERR */

typedef struct mod {
	int used, started;
	SceModule m;
	int status, startret, stopstatus;
	char touch[128];
} mod;

static mod g_mods[MAX_MODS] = {
	/* A resident module, as the firmware modules on the PSP. */
	{ 1, 1, { NULL, 0, { 1, 0 }, "sceSimKernel", 0, 0, 0, 0x00100001 }, 0, 0, 0 },
};

static mod *by_uid(SceUID uid) {
	for (int i = 0; i < MAX_MODS; i++) {
		if (g_mods[i].used && g_mods[i].m.modid == uid) return &g_mods[i];
	}
	return NULL;
}

static int field(const char *text, const char *key, int def) {
	const char *p = strstr(text, key);
	return p ? (int)strtol(p + strlen(key), NULL, 0) : def;
}

SceUID sceKernelLoadModule(const char *path, int flags, SceKernelLMOption *option) {
	const SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
	if (fd < 0) return fd;
	char text[1024];
	const int n = sceIoRead(fd, text, sizeof(text) - 1);
	sceIoClose(fd);
	if (n <= 0) return ERR_FILE_READ;
	text[n] = 0;
	for (int i = 1; i < MAX_MODS; i++) {
		if (g_mods[i].used) continue;
		mod *m = &g_mods[i];
		memset(m, 0, sizeof(*m));
		m->used = 1;
		const char *name = strstr(text, "name=");
		if (name) sscanf(name + 5, "%26[^\n]", m->m.modname);
		m->m.modid = UID_BASE + i;
		m->status = field(text, "status=", 0);
		m->startret = field(text, "startret=", 0);
		m->stopstatus = field(text, "stopstatus=", 0);
		const char *touch = strstr(text, "touch=");
		if (touch) sscanf(touch + 6, "%127[^\n]", m->touch);
		return m->m.modid;
	}
	return (int)0x80020190;  /* no memory */
}

int sceKernelStartModule(SceUID uid, SceSize argsize, void *argp, int *status, SceKernelSMOption *option) {
	mod *m = by_uid(uid);
	if (!m) return ERR_UNKNOWN_MODULE;
	char args[512];
	SceSize n = argsize < sizeof(args) - 1 ? argsize : sizeof(args) - 1;
	memcpy(args, argp ? argp : "", argp ? n : 0);
	if (!argp) n = 0;
	for (SceSize i = 0; i < n; i++) if (args[i] == 0) args[i] = '|';
	if (n && args[n - 1] == '|') n--;
	args[n] = 0;
	printf("sim: module_start %s args=%s\n", m->m.modname, args);
	fflush(stdout);
	if (m->touch[0]) {
		const SceUID fd = sceIoOpen(m->touch, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0644);
		if (fd >= 0) {
			sceIoWrite(fd, "1", 1);
			sceIoClose(fd);
		}
	}
	if (status) *status = m->status;
	if (m->startret < 0) return m->startret;
	m->started = 1;
	return uid;
}

int sceKernelStopModule(SceUID uid, SceSize argsize, void *argp, int *status, SceKernelSMOption *option) {
	mod *m = by_uid(uid);
	if (!m) return ERR_UNKNOWN_MODULE;
	printf("sim: module_stop %s\n", m->m.modname);
	fflush(stdout);
	if (status) *status = m->stopstatus;
	m->started = 0;
	return 0;
}

int sceKernelUnloadModule(SceUID uid) {
	mod *m = by_uid(uid);
	if (!m) return ERR_UNKNOWN_MODULE;
	m->used = 0;
	return uid;
}

int sceKernelGetModuleIdList(SceUID *buf, int size, int *count) {
	int c = 0;
	for (int i = 0; i < MAX_MODS && (c + 1) * (int)sizeof(SceUID) <= size; i++) {
		if (g_mods[i].used) buf[c++] = g_mods[i].m.modid;
	}
	*count = c;
	return 0;
}

SceModule *sceKernelFindModuleByName(const char *name) {
	for (int i = 0; i < MAX_MODS; i++) {
		if (g_mods[i].used && strcmp(g_mods[i].m.modname, name) == 0) return &g_mods[i].m;
	}
	return NULL;
}

SceModule *sceKernelFindModuleByUID(SceUID uid) {
	mod *m = by_uid(uid);
	return m ? &m->m : NULL;
}
