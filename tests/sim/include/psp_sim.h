/*
 * psp_sim.h - host simulation of the PSP kernel APIs that B-k, B-u and the test modules use
 * (tests/sim, DOC-60 level L2s). The PSP code compiles unchanged against these headers. The link
 * is a TCP stream to psp-nou-host with credit flow control, as in PSPLINK mode.
 *
 * Not simulated: USB, PSPLINK, kernel/user memory checks (PNOU_SIM), module loading.
 */
#ifndef PSP_SIM_H
#define PSP_SIM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;
typedef int SceUID;
typedef unsigned int SceSize;
typedef unsigned int SceUInt;
typedef unsigned int socklen_t;

#define PSP_MODULE_INFO(name, attr, major, minor) static const char *const sim_module_name __attribute__((unused)) = name
#define PSP_MAIN_THREAD_ATTR(a)
#define PSP_HEAP_SIZE_KB(n)
#define PSP_MAIN_THREAD_STACK_SIZE_KB(n)
#define PSP_THREAD_ATTR_USER 0x80000000

typedef int (*SceKernelThreadEntry)(SceSize args, void *argp);
typedef struct SceKernelSemaOptParam SceKernelSemaOptParam;
typedef struct SceKernelThreadOptParam SceKernelThreadOptParam;
typedef struct SceKernelLMOption SceKernelLMOption;
typedef struct SceKernelSemaInfo {
	SceSize size;
	char name[32];
	SceUInt attr;
	int initCount;
	int currentCount;
	int maxCount;
	int numWaitThreads;
} SceKernelSemaInfo;

SceUID sceKernelCreateSema(const char *name, SceUInt attr, int initVal, int maxVal, SceKernelSemaOptParam *option);
int sceKernelDeleteSema(SceUID semaid);
int sceKernelSignalSema(SceUID semaid, int signal);
int sceKernelWaitSema(SceUID semaid, int signal, SceUInt *timeout);
int sceKernelReferSemaStatus(SceUID semaid, SceKernelSemaInfo *info);
SceUID sceKernelCreateThread(const char *name, SceKernelThreadEntry entry, int initPriority, int stackSize, SceUInt attr, SceKernelThreadOptParam *option);
int sceKernelStartThread(SceUID thid, SceSize arglen, void *argp);
int sceKernelExitDeleteThread(int status);
int sceKernelWaitThreadEnd(SceUID thid, SceUInt *timeout);
int sceKernelDelayThread(SceUInt delay);
int sceKernelGetThreadId(void);
unsigned int sceKernelGetSystemTimeLow(void);
int sceKernelDevkitVersion(void);
int sceKernelGetModel(void);

#define PSP_O_RDONLY 0x0001
#define PSP_O_WRONLY 0x0002
#define PSP_O_RDWR   0x0003
#define PSP_O_APPEND 0x0100
#define PSP_O_CREAT  0x0200
#define PSP_O_TRUNC  0x0400
#define PSP_O_EXCL   0x0800
#define PSP_SEEK_SET 0
#define PSP_SEEK_CUR 1
#define PSP_SEEK_END 2
SceUID sceIoOpen(const char *file, int flags, int mode);
int sceIoRead(SceUID fd, void *data, SceSize size);
int sceIoWrite(SceUID fd, const void *data, SceSize size);
int sceIoClose(SceUID fd);

int sceRtcGetCurrentTick(u64 *tick);
int sceWlanGetEtherAddr(u8 *etherAddr);

/* K1 and CFW calls used by B-k. */
static inline unsigned int pspSdkSetK1(unsigned int k1) { (void)k1; return 0; }
u32 sctrlKernelRand(void);
int sctrlGetInitPARAM(const char *paramName, u16 *paramType, u32 *paramLength, void *paramBuffer);
uintptr_t sctrlHENFindFunction(const char *mod_name, const char *library, u32 nid);  /* u32 on the PSP */

/* CTL (DOC-10 section 10): the simulation writes "sim: ctl <op> [path]" to stderr and exits with
 * status 70 + op. tests/wire/test_sim.py checks both. */
struct SceKernelLoadExecVSHParam {
	SceSize size;
	SceSize args;
	void *argp;
	const char *key;
	u32 vshmain_args_size;
	void *vshmain_args;
	char *configfile;
	u32 unk4;
	u32 unk5;
};
int sctrlKernelExitVSH(struct SceKernelLoadExecVSHParam *param);
int sctrlKernelLoadExecVSHMs2(const char *file, struct SceKernelLoadExecVSHParam *param);

/* Utility calls the test library uses. */
#define PSP_NET_MODULE_COMMON 1
#define PSP_NET_MODULE_INET 2
int sceUtilityLoadNetModule(int module);
int sceUtilityUnloadNetModule(int module);

/* Starts the simulated B-k and B-u (in psp_sim.c, before main). */
void sim_start_modules(void);

#ifdef __cplusplus
}
#endif

#endif
