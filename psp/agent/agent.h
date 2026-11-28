/* Internal interface of pnou_agent.prx (component G, DOC-66). */
#ifndef PNOU_AGENT_INTERNAL_H
#define PNOU_AGENT_INTERNAL_H

#include <psptypes.h>

#include "pnou_agent.h"

/* The largest payload that G sends and receives: the B1n driver limit (AGT-14). */
#define AGENT_PAYLOAD  PNOU_NATIVE_PAYLOAD
/* The largest IO_READ or IO_WRITE data in one message. */
#define AGENT_IO_CHUNK (AGENT_PAYLOAD - 16)

/* 1 while a session is up (A_HELLO answered, AGT-10). */
int agent_session_up(void);

/*
 * Sends a request and waits for its reply (AGT-22: one call at a time; the caller holds no lock).
 * The request payload is p1 (l1 bytes), then p2 (l2 bytes). The reply payload goes to reply (max
 * bytes); *reply_len gets its length. Returns 0, or PNOU_A_EIO if there is no session or the
 * session ends during the call (AGT-11, AGT-21).
 */
int agent_call(u8 type, const void *p1, u32 l1, const void *p2, u32 l2, void *reply, u32 max, u32 *reply_len);

/* Text to the host log (LOG, source PNOU_SRC_TEST + 1 = agent). */
void agent_log(const char *text);

/* io.c: the host0: driver (section 5). */
int agent_io_init(void);
void agent_io_exit(void);

#endif
