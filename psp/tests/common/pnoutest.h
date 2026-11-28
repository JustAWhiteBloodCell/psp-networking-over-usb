/*
 * pnoutest - the PSP test library for L3 test modules (component L, DOC-60 section 5).
 *
 * Output follows pspautotests: host0:/__testoutput.txt, then host0:/__testfinish.txt. It also goes
 * to stdout (PSPLINK shell, PPSSPPHeadless). Print only values that are the same on all targets
 * (TEST-07): use pt_result() with stable text.
 */
#ifndef PNOUTEST_H
#define PNOUTEST_H

#ifndef PNOU_SIM
#include <pspthreadman.h>
#endif
#include <psptypes.h>

typedef struct pt_config {
	char peer[16];      /* pnou-peer address (TEST-11) */
	int base;           /* pnou-peer base port */
	int utility;        /* 1: load the network with sceUtilityLoadNetModule (needs Component A) */
} pt_config;

extern pt_config pt_cfg;

/* Reads host0:/pnou_test.cfg ("peer=", "base=", "utility=" lines). */
void pt_init(const char *module);
/* Writes the result files. Returns the number of failed checks. */
int pt_finish(void);

/*
 * Ends the test main. On the PSP, a return from main calls sceKernelExitGame (PSPSDK _exit),
 * which quits PSPLINK and drops the USB link. So the thread ends itself and the module stays
 * loaded until the harness unloads it (TEST-13). In the simulation, main returns the code.
 */
#ifdef PNOU_SIM
#define PT_EXIT(rc) return (rc)
#else
#define PT_EXIT(rc) do { sceKernelExitDeleteThread(rc); return (rc); } while (0)
#endif

void pt_test(const char *name, const char *req);
void pt_result(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void pt_check(int ok, const char *file, int line, const char *expr);
void pt_check_eq(long a, long b, const char *file, int line, const char *ea, const char *eb);

#define TEST(name, req) pt_test(name, req)
#define CHECK(x) pt_check(!!(x), __FILE__, __LINE__, #x)
#define CHECK_EQ(a, b) pt_check_eq((long)(a), (long)(b), __FILE__, __LINE__, #a, #b)

/* Starts the network (DOC-60 5): sceNetInit, sceNetInetInit, apctl connect, wait for GOT_IP.
 * Returns 0, or <0 if apctl did not get to GOT_IP in timeout_ms. */
int net_up(int timeout_ms);
void net_down(void);

/* An IPv4 sockaddr for pt_cfg.peer and base + offset. */
void pt_peer_addr(void *sockaddr16, int offset);

/* sceNetInet address functions: in the PSPSDK stub library, but with no prototype in its headers. */
int sceNetInetInetAton(const char *cp, void *inp);
unsigned int sceNetInetInetAddr(const char *cp);
int sceNetInetInetPton(int af, const char *src, void *dst);
const char *sceNetInetInetNtop(int af, const void *src, char *dst, unsigned int size);

#endif
