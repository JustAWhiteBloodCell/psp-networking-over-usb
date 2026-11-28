/*
 * pnou_proto.h - psp-nou wire protocol, version 1 (component P, DOC-10).
 *
 * Shared by the PSP modules (C, psp-gcc) and the host bridge (C++).
 * All fields are little-endian (WIRE-10) and naturally aligned (WIRE-11).
 * All values in RPC payloads are PSP values (WIRE-12).
 */
#ifndef PNOU_PROTO_H
#define PNOU_PROTO_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Constants --------------------------------------------------------- */

#define PNOU_MAGIC            0x554F4E50u /* "PNOU" in memory (little-endian) */
#define PNOU_VERSION          1
#define PNOU_HDR_SIZE         16
#define PNOU_MAX_PAYLOAD      65536u      /* WIRE-32 upper limit */
#define PNOU_MIN_PAYLOAD      4096u       /* WIRE-32: C must accept at least this */
#define PNOU_USB_VID          0x054C      /* WIRE-03 */
#define PNOU_USB_PID_DEFAULT  0x01CB      /* Placeholder until Q-01 is closed. Must not be 0x01C9. */
#define PNOU_PSPLINK_CHANNEL  5           /* DEV-05 */
#define PNOU_PSPLINK_WINDOW   3072u       /* WIRE-80: bytes the host can send before it gets CREDIT */
#define PNOU_PSPLINK_PAYLOAD  2048u       /* DEV-06: max_payload in PSPLINK mode */
#define PNOU_NATIVE_PAYLOAD   16384u      /* B1n max_payload: kernel memory (RISK-03) */

#define PNOU_HELLO_F_CREDIT   0x0001      /* hello_req.flags: credit flow control (WIRE-80) */
#define PNOU_HELLO_F_CTL_EXIT_VSH   0x0002 /* hello_req.flags: CTL ops in this B-k build (WIRE-91) */
#define PNOU_HELLO_F_CTL_LOADEXEC   0x0004
#define PNOU_HELLO_F_CTL_COLD_RESET 0x0008
#define PNOU_HELLO_F_CTL_MASK       0x000E

#define PNOU_TYPE_REPLY       0x80        /* Bit 7 of type: reply */
#define PNOU_FLAG_ERROR       0x0001      /* Reply has only ret and err */

/* Message types (DOC-10 section 4). */
enum pnou_type {
	/* Control */
	PNOU_HELLO       = 0x01,
	PNOU_PING        = 0x02,
	PNOU_BYE         = 0x03,
	PNOU_EVENT       = 0x04,
	PNOU_CANCEL      = 0x05,
	PNOU_LOG         = 0x06,
	PNOU_CREDIT      = 0x07,
	PNOU_CTL         = 0x08,
	/* Socket RPC */
	PNOU_SOCKET      = 0x10,
	PNOU_BIND        = 0x11,
	PNOU_LISTEN      = 0x12,
	PNOU_ACCEPT      = 0x13,
	PNOU_CONNECT     = 0x14,
	PNOU_SENDTO      = 0x15,
	PNOU_RECVFROM    = 0x16,
	PNOU_SENDMSG     = 0x17,
	PNOU_RECVMSG     = 0x18,
	PNOU_SETSOCKOPT  = 0x19,
	PNOU_GETSOCKOPT  = 0x1A,
	PNOU_GETNAME     = 0x1B,
	PNOU_SHUTDOWN    = 0x1C,
	PNOU_CLOSE       = 0x1D,
	PNOU_ABORT       = 0x1E,
	PNOU_POLL        = 0x1F,
	PNOU_SELECT      = 0x20,
	PNOU_INET_TERM   = 0x21,
	PNOU_CBSTAT      = 0x22,
	/* Resolver RPC */
	PNOU_RES_NTOA    = 0x30,
	PNOU_RES_ATON    = 0x31
};

/* EVENT codes (DOC-10 section 5.3). */
enum pnou_event_code {
	PNOU_EV_LINK_DOWN     = 1,
	PNOU_EV_LINK_UP       = 2,
	PNOU_EV_HOST_SHUTDOWN = 3,
	PNOU_EV_IP_CHANGED    = 4
};

/* CTL operations (DOC-10 section 10). */
enum pnou_ctl_op {
	PNOU_CTL_EXIT_VSH   = 1,
	PNOU_CTL_LOADEXEC   = 2,
	PNOU_CTL_COLD_RESET = 3
};
#define PNOU_CTL_PATH_MAX 128
#define PNOU_BYE_CTL      1   /* BYE reason: the PSP restarts for CTL (WIRE-93) */

/* LOG levels and sources (WIRE-71). */
enum pnou_log_level  { PNOU_LOG_ERROR = 0, PNOU_LOG_WARN = 1, PNOU_LOG_INFO = 2, PNOU_LOG_DEBUG = 3 };
enum pnou_log_source { PNOU_SRC_B = 0, PNOU_SRC_A = 1, PNOU_SRC_TEST = 2, PNOU_SRC_AGENT = 3 };

/* PSP errno values used directly by the protocol (DOC-50 section 5). */
#define PNOU_EINTR            4
#define PNOU_EBADF            9
#define PNOU_EAGAIN           11
#define PNOU_EFAULT           14
#define PNOU_EINVAL           22
#define PNOU_EMFILE           24
#define PNOU_EOPNOTSUPP       95
#define PNOU_EAFNOSUPPORT     106
#define PNOU_ENOPROTOOPT      109
#define PNOU_ENETDOWN         115
#define PNOU_EMSGSIZE         122
#define PNOU_EPROTONOSUPPORT  123

/* Resolver error codes (WIRE-63, HOST-55). */
#define PNOU_RES_ERR_STOPPED  0x8041040Eu
#define PNOU_RES_ERR_TIMEOUT  0x80410410u
#define PNOU_RES_ERR_NO_RECORD 0x80410411u
#define PNOU_RES_ERR_INVALID_HOST 0x80410414u
#define PNOU_RES_ERR_INTERNAL 0x80410417u

/* ---- Header (DOC-10 section 3) ----------------------------------------- */

typedef struct pnou_hdr {
	uint32_t magic;
	uint8_t  version;
	uint8_t  type;
	uint16_t flags;
	uint32_t seq;
	uint32_t length;
} pnou_hdr;

/* ---- Shared structs ---------------------------------------------------- */

/* SceNetInetSockaddrIn. sin_port and sin_addr are in network order. */
typedef struct pnou_sockaddr {
	uint8_t  sin_len;
	uint8_t  sin_family;
	uint16_t sin_port;
	uint32_t sin_addr;
	uint8_t  sin_zero[8];
} pnou_sockaddr;

/* err value: do not change the thread errno (WIRE-42). Most calls that succeed use it. */
#define PNOU_ERR_KEEP ((int32_t)-1)

/* Start of every RPC reply payload (DOC-10 section 5.2). */
typedef struct pnou_reply {
	int32_t ret;
	int32_t err;
} pnou_reply;

/* ---- Control payloads -------------------------------------------------- */

typedef struct pnou_hello_req {
	uint16_t min_version;
	uint16_t max_version;
	uint32_t max_payload;
	uint8_t  mac[6];
	uint16_t flags;      /* PNOU_HELLO_F_* */
	uint32_t fw_version;
	uint32_t psp_model;
	uint64_t boot_id;
	char     game_id[16];
} pnou_hello_req;

typedef struct pnou_hello_rep {
	uint16_t version;
	uint16_t pad0;
	uint32_t max_payload;
	uint64_t session_id;
	uint32_t ip;
	uint32_t netmask;
	uint32_t gateway;
	uint32_t dns1;
	uint32_t dns2;
	uint8_t  bssid[6];
	uint16_t pad1;
	char     ssid[33];
	uint8_t  pad2[3];
	char     host_name[32];
} pnou_hello_rep;

typedef struct pnou_event {
	uint32_t code;
	uint32_t arg;
} pnou_event;

typedef struct pnou_log_hdr {
	uint32_t level;
	uint32_t source;
	/* text follows, not NUL-terminated */
} pnou_log_hdr;

typedef struct pnou_ctl_req {
	uint32_t op;    /* pnou_ctl_op */
	uint32_t arg;   /* 0 */
	char     path[PNOU_CTL_PATH_MAX];  /* LOADEXEC: NUL-terminated EBOOT path */
} pnou_ctl_req;

/* ---- Socket request payloads (DOC-10 section 5.4) ---------------------- */

typedef struct pnou_socket_req   { int32_t domain, type, protocol; } pnou_socket_req;
typedef struct pnou_addr_req     { int32_t fd; uint32_t addrlen; pnou_sockaddr addr; } pnou_addr_req; /* BIND, CONNECT */
typedef struct pnou_listen_req   { int32_t fd; int32_t backlog; } pnou_listen_req;
typedef struct pnou_accept_req   { int32_t fd; uint32_t want_addr; } pnou_accept_req;
typedef struct pnou_sendto_req   { int32_t fd; int32_t flags; uint32_t addrlen; pnou_sockaddr addr; /* data follows */ } pnou_sendto_req;
typedef struct pnou_recvfrom_req { int32_t fd; int32_t flags; uint32_t len; uint32_t want_addr; } pnou_recvfrom_req;
typedef struct pnou_sockopt_req  { int32_t fd; int32_t level; int32_t name; uint32_t optlen; /* SET: optval follows */ } pnou_sockopt_req;
typedef struct pnou_getname_req  { int32_t fd; uint32_t which; } pnou_getname_req;
typedef struct pnou_shutdown_req { int32_t fd; int32_t how; } pnou_shutdown_req;
typedef struct pnou_close_req    { int32_t fd; uint32_t rst; } pnou_close_req;
typedef struct pnou_fd_req       { int32_t fd; } pnou_fd_req; /* ABORT */
typedef struct pnou_poll_req     { int32_t timeout_ms; uint32_t nfds; /* nfds x pnou_pollfd follow */ } pnou_poll_req;
typedef struct pnou_pollfd       { int32_t fd; int16_t events; int16_t pad; } pnou_pollfd;

#define PNOU_FDSET_BYTES 32
typedef struct pnou_select_req {
	int32_t  nfds;
	uint32_t has_timeout;
	uint32_t tv_sec;
	uint32_t tv_usec;
	uint32_t present_mask; /* bit 0 read, bit 1 write, bit 2 except */
	uint8_t  sets[3][PNOU_FDSET_BYTES];
} pnou_select_req;

typedef struct pnou_cbstat_req   { uint32_t which; uint32_t max_bytes; } pnou_cbstat_req;

/* ---- Socket reply data (after pnou_reply) ------------------------------ */

typedef struct pnou_sendto_rep { uint32_t may_continue; } pnou_sendto_rep;
typedef struct pnou_getsockopt_rep { uint32_t optlen; /* optval follows */ } pnou_getsockopt_rep;

/* ---- Resolver payloads (DOC-10 section 5.5) ---------------------------- */

typedef struct pnou_res_ntoa_req { uint32_t timeout_s; uint32_t retries; uint32_t name_len; /* name follows */ } pnou_res_ntoa_req;
typedef struct pnou_res_aton_req { uint32_t timeout_s; uint32_t retries; uint32_t addr; uint32_t buf_len; } pnou_res_aton_req;

/* ---- Size checks ------------------------------------------------------- */

#ifdef __cplusplus
#define PNOU_STATIC_ASSERT(c, m) static_assert(c, m)
#else
#define PNOU_STATIC_ASSERT(c, m) _Static_assert(c, m)
#endif

PNOU_STATIC_ASSERT(sizeof(pnou_hdr) == 16, "pnou_hdr");
PNOU_STATIC_ASSERT(sizeof(pnou_sockaddr) == 16, "pnou_sockaddr");
PNOU_STATIC_ASSERT(sizeof(pnou_hello_req) == 48, "pnou_hello_req");
PNOU_STATIC_ASSERT(sizeof(pnou_hello_rep) == 112, "pnou_hello_rep");
PNOU_STATIC_ASSERT(sizeof(pnou_sendto_req) == 28, "pnou_sendto_req");
PNOU_STATIC_ASSERT(sizeof(pnou_select_req) == 116, "pnou_select_req");
PNOU_STATIC_ASSERT(sizeof(pnou_pollfd) == 8, "pnou_pollfd");
PNOU_STATIC_ASSERT(sizeof(pnou_ctl_req) == 136, "pnou_ctl_req");

#ifdef __cplusplus
}
#endif

#endif /* PNOU_PROTO_H */
