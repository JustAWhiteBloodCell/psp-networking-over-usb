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

/* Sends one message (main.c). Returns 0, or <0 if the link is down. */
int agent_send(u8 type, u32 seq, const void *p1, u32 l1, const void *p2, u32 l2);
/* Ends the session (the waiting call gets PNOU_A_EIO). */
void agent_session_down(void);
/* AGT-60: close the USB link for a NATIVE run, and open it again (main.c). */
int agent_link_release(void);
int agent_link_resume(void);

/* cmd.c: the host commands (sections 6 and 7) in the work thread. */
int agent_cmd_init(SceSize args, const void *argp);
void agent_cmd_exit(void);
/* Gives a host command to the work thread, or replies EBUSY (AGT-32). Called by the rx thread. */
int agent_cmd_post(const pnou_hdr *h, const u8 *payload);
/* The PNOU_HELLO_F_CTL_* bits of the A_RESET ops in this build (AGT-41). */
u32 agent_cmd_reset_flags(void);

/* chan.c: channels (section 8). CHAN_RING is the receive buffer of each open channel. */
#define CHAN_RING 8192
int agent_chan_init(void);
void agent_chan_exit(void);
/* At each new session: empty rings, new host credit (the A_HELLO reply chan_window). */
void agent_chan_session(u32 hostWindow);
void agent_chan_data(const u8 *payload, u32 length);
void agent_chan_credit(const u8 *payload, u32 length);

/* io.c: the host0: driver (section 5). */
int agent_io_init(void);
void agent_io_exit(void);

/* Diagnostic text for A_DIAG (AGT-09). Each returns the length it wrote. */
int agent_io_diag(char *out, int max);
int agent_cmd_diag(char *out, int max);
int agent_chan_diag(char *out, int max);

#endif
