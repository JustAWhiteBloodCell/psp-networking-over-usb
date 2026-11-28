/* Host simulation: module load, start, stop, unload (pspmodulemgr.h). See sim_modules.c. */
#pragma once
#include "psp_sim.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct SceKernelSMOption SceKernelSMOption;
SceUID sceKernelLoadModule(const char *path, int flags, SceKernelLMOption *option);
int sceKernelStartModule(SceUID modid, SceSize argsize, void *argp, int *status, SceKernelSMOption *option);
int sceKernelStopModule(SceUID modid, SceSize argsize, void *argp, int *status, SceKernelSMOption *option);
int sceKernelUnloadModule(SceUID modid);
int sceKernelGetModuleIdList(SceUID *readbuf, int readbufsize, int *idcount);

#ifdef __cplusplus
}
#endif
