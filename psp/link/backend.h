/* Link backends of B1 (DEV-01): NATIVE (psp-nou USB driver) and PSPLINK (usbhostfs channel). */
#ifndef PNOU_BACKEND_H
#define PNOU_BACKEND_H

#include <psptypes.h>

typedef struct pnou_backend {
	const char *name;
	u32 mode;          /* 0 = native, 1 = PSPLINK (pnou_link_info.link_mode) */
	u32 max_payload;   /* largest payload that this backend can receive */
	u32 use_credit;    /* 1: send HELLO with PNOU_HELLO_F_CREDIT (WIRE-80) */
	int (*open)(void);
	void (*close)(void);
	/* Writes all len bytes. Returns 0, or <0 if the link is down. */
	int (*write)(const void *data, int len);
	/* Reads up to max bytes. Returns the count, 0 on timeout, <0 if the link is down. */
	int (*read)(void *buf, int max, int timeout_us);
} pnou_backend;

extern const pnou_backend pnou_backend_psplink;
extern const pnou_backend pnou_backend_native;

/* 1 if the PSPLINK usbhostfs module is loaded. */
int pnou_psplink_present(void);

#endif
