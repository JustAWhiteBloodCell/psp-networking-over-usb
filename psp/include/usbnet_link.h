/*
 * usbnet_link.h - API of usbnet_link.prx (component B-k, DOC-30).
 *
 * B-k is a kernel module. It owns the link to the host (B1) and the RPC slots (B2). It exports:
 *   - library "usbnet_link" (attribute 0x4001): system calls for usbnet.prx (B-u, user mode)
 *   - library "usbnet_link_driver" (attribute 0x0001): the same calls for kernel modules (A)
 *
 * All values that B-u puts in a request are PSP values (WIRE-12). B-k does not look at them.
 */
#ifndef USBNET_LINK_H
#define USBNET_LINK_H

#include <psptypes.h>
#include "pnou_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Error codes of B-k calls (not PSP errno values). */
#define PNOU_LINK_E_DOWN   ((int)0x80EE0001) /* No session, or the link stopped during the call. */
#define PNOU_LINK_E_FAULT  ((int)0x80EE0002) /* A bad pointer (UNET-60). */
#define PNOU_LINK_E_SIZE   ((int)0x80EE0003) /* The request is larger than max_payload. */
#define PNOU_LINK_E_BUSY   ((int)0x80EE0004) /* No free slot. */
#define PNOU_LINK_E_CANCEL ((int)0x80EE0005) /* pnouLinkCancel() stopped the call. */

/* One RPC (DOC-30 section 4). The reply payload goes to head (first head_max bytes), then tail. */
typedef struct pnou_rpc_args {
	u32 type;               /* PNOU_SOCKET ... PNOU_RES_ATON */
	const void *req;        /* fixed part of the request */
	u32 req_len;
	const void *data;       /* optional data after the fixed part (SENDTO) */
	u32 data_len;
	void *head;             /* reply: pnou_reply and the fixed part of the output */
	u32 head_max;
	void *tail;             /* reply: the rest (received data) */
	u32 tail_max;
	u32 head_len;           /* out */
	u32 tail_len;           /* out */
	u32 flags;              /* out: header flags of the reply (PNOU_FLAG_ERROR) */
	u32 seq;                /* out: the seq used, for pnouLinkCancel() */
} pnou_rpc_args;

/* What B-u needs to know about the session. */
typedef struct pnou_link_info {
	u32 generation;         /* Changes at each session start and end. */
	u32 session_up;         /* 1 after a HELLO reply, 0 after link loss. */
	u32 max_payload;        /* Agreed in HELLO. */
	u32 link_mode;          /* 0 = native USB, 1 = PSPLINK, 2 = dev agent */
	u32 user_top;           /* End of user RAM (UNET-60): 0x0A000000 on PSP-1000. */
	pnou_hello_rep hello;   /* The last HELLO reply. */
} pnou_link_info;

/* Sends the request and waits for the reply. No timeout (DEC-05). Returns 0 or PNOU_LINK_E_*. */
int pnouLinkRpc(pnou_rpc_args *args);
/* Stops a waiting pnouLinkRpc() (sceNetResolverStop, UNET-23). The host gets CANCEL. */
int pnouLinkCancel(u32 seq);
int pnouLinkGetInfo(pnou_link_info *out);
/* Waits until the generation is not `generation`, or until timeout_us. Returns the generation. */
int pnouLinkWaitChange(u32 generation, u32 timeout_us);
/* Sends a LOG message (WIRE-71). */
int pnouLinkLog(u32 level, u32 source, const char *text);

#ifdef __cplusplus
}
#endif

#endif
