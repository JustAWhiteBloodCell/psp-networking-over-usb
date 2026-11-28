/*
 * PNOURUN - the runner EBOOT of the dev agent (component G1, DOC-66 section 7).
 *
 * It does nothing (AGT-42). It only gives game mode to the test modules: the agent, loaded by the
 * CFW from game.txt, loads them into this game. HOME, then Yes, exits to the XMB.
 */
#include <pspctrl.h>
#include <pspdebug.h>
#include <pspdisplay.h>
#include <pspkernel.h>
#include <psploadexec.h>

PSP_MODULE_INFO("PNOURUN", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER);
/* Keep the user memory for the test modules and the network modules. */
PSP_HEAP_SIZE_KB(64);

static volatile int g_exit;

static int exit_callback(int arg1, int arg2, void *common) {
	g_exit = 1;
	return 0;
}

static int callback_thread(SceSize args, void *argp) {
	const int cb = sceKernelCreateCallback("pnourun_exit", exit_callback, NULL);
	sceKernelRegisterExitCallback(cb);
	sceKernelSleepThreadCB();
	return 0;
}

int main(int argc, char *argv[]) {
	const SceUID th = sceKernelCreateThread("pnourun_cb", callback_thread, 0x11, 0x1000, 0, NULL);
	if (th >= 0) sceKernelStartThread(th, 0, NULL);
	pspDebugScreenInit();
	pspDebugScreenPrintf("psp-nou runner (DOC-66)\n\n");
	pspDebugScreenPrintf("The dev agent loads the test modules into this game.\n");
	pspDebugScreenPrintf("Push HOME to go back to the XMB.\n");
	while (!g_exit) {
		sceDisplayWaitVblankStart();
		sceKernelDelayThread(100000);
	}
	sceKernelExitGame();
	return 0;
}
