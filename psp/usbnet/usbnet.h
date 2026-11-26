/*
 * usbnet.prx - component B-u (DOC-30): the user-mode network library.
 *
 * B-u takes the place of the firmware modules pspnet, pspnet_inet, pspnet_apctl and
 * pspnet_resolver (DEC-02). It exports their libraries with the firmware NIDs (DEC-11). Socket
 * calls go to the host through usbnet_link.prx (B-k). The host does all translation (DEC-04).
 */
#ifndef USBNET_H
#define USBNET_H

#include <stdint.h>
#include <psptypes.h>
#include <pspkerneltypes.h>
#include "pnou_proto.h"
#include "usbnet_link.h"

/* SCE error codes used by B-u. */
#define SCE_KERNEL_ERROR_UNSUP              0x80020325
#define SCE_KERNEL_ERROR_ILLEGAL_PRIORITY   0x80020193
#define SCE_KERNEL_ERROR_ILLEGAL_MEMSIZE    0x800201B7
#define ERROR_NET_NO_SPACE                  0x80410001
#define SCE_NET_INET_ERROR_ALREADY_INIT     0x80410201
#define SCE_NET_APCTL_ERROR_ALREADY_INIT    0x80410A01
#define SCE_NET_APCTL_ERROR_INVALID_CODE    0x80410A02
#define SCE_NET_APCTL_ERROR_INVALID_ARG     0x80410A03
#define SCE_NET_APCTL_ERROR_NOT_DISCONNECTED 0x80410A04
#define SCE_NET_APCTL_ERROR_INVALID_ID      0x80410A09
#define SCE_NET_APCTL_ERROR_TIMEOUT         0x80410A0B
#define SCE_NET_APCTL_ERROR_NOT_INIT        0x80410A0D
#define SCE_NET_APCTL_ERROR_TOO_MANY        0x80410A0F
#define SCE_NET_APCTL_ERROR_BAD_HANDLER_ID  0x80410A82

/* PSP errno values (NetInetConstants.h). */
#define PSP_EINTR         4
#define PSP_EBADF         9
#define PSP_EAGAIN        11
#define PSP_EFAULT        14
#define PSP_EINVAL        22
#define PSP_ENOSPC        28
#define PSP_EOPNOTSUPP    95
#define PSP_EAFNOSUPPORT  106
#define PSP_ENETDOWN      115
#define PSP_EMSGSIZE      122

#define PSP_AF_INET       2
#define PSP_SOCK_STREAM   1
#define PSP_MSG_DONTWAIT  0x80

/* ---- core.c ---- */

/* The result of one socket RPC. */
typedef struct usbnet_result {
	int ret;
	int err;           /* PSP errno, or PNOU_ERR_KEEP */
	u32 tail_len;      /* bytes written to the tail buffer */
	u8 head[32];       /* pnou_reply + fixed output, from byte 8 */
	u32 head_len;
} usbnet_result;

/* Does one RPC. Sets the thread errno from the reply (WIRE-42). On link failure the result is
 * ret -1, errno ENETDOWN (WIRE-62), or EFAULT for a bad pointer (UNET-61). head_extra is the size
 * of the fixed output after pnou_reply (up to 24 bytes). Returns res->ret. */
int usbnet_rpc(u8 type, const void *req, u32 req_len, const void *data, u32 data_len,
	u32 head_extra, void *tail, u32 tail_max, usbnet_result *res);
/* As usbnet_rpc(), but returns the B-k error and does not touch errno (resolver). */
int usbnet_rpc_raw(u8 type, const void *req, u32 req_len, const void *data, u32 data_len,
	u32 head_extra, void *tail, u32 tail_max, usbnet_result *res, u32 *seq_out);

/* Per-thread errno (UNET-40 to UNET-42). */
void usbnet_set_errno(int err);
int usbnet_get_errno(int *found);
void usbnet_clear_thread(SceUID thid);
void usbnet_clear_all_errno(void);

/* 1 if [p, p+len) is in user RAM (UNET-60). len 0 is always valid. */
int usbnet_uptr(const void *p, u32 len);
/* The largest payload of the current session. */
u32 usbnet_max_payload(void);
void usbnet_get_info(pnou_link_info *out);

void usbnet_log(u32 level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
int usbnet_unimplemented(const char *lib, const char *name, u32 nid);

/* ---- apctl.c ---- */
int usbnet_apctl_state(void);
void usbnet_apctl_stop(void);

/* ---- inet.c ---- */
u32 usbnet_parse_aton(const char *s, int *ok);

#endif
