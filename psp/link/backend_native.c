/*
 * NATIVE backend (B1n, DOC-30 section 3): the psp-nou USB bus driver.
 * Not built yet (build order step 12). open() fails, so B-k stays without a link.
 */
#include "backend.h"

static int native_open(void) { return -1; }
static void native_close(void) {}
static int native_write(const void *data, int len) { (void)data; (void)len; return -1; }
static int native_read(void *buf, int max, int timeout_us) { (void)buf; (void)max; (void)timeout_us; return -1; }

const pnou_backend pnou_backend_native = {
	"native", 0, 65536, 0,
	native_open, native_close, native_write, native_read,
};
