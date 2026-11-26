/*
 * usbnet_stub.prx: an empty user module (DOC-20 3). Component A gives it to the second and later
 * redirected loads, so the utility module can load, start, stop and unload it as a firmware module.
 */
#include <pspkernel.h>

PSP_MODULE_INFO("usbnet_stub", 0, 1, 0);

int module_start(SceSize args, void *argp) { return 0; }
int module_stop(SceSize args, void *argp) { return 0; }
