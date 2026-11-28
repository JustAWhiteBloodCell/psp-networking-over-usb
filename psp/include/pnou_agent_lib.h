/*
 * The PnouAgent library of the dev agent (DOC-66 section 8, AGT-50): channels for kernel modules.
 * B-k finds these functions at run time with sctrlHENFindFunction (backend_agent.c), so it loads
 * also without the agent. The NIDs are the SHA-1 NIDs of the names (psp-build-exports).
 */
#ifndef PNOU_AGENT_LIB_H
#define PNOU_AGENT_LIB_H

#include <psptypes.h>

#define PNOU_AGENT_MODULE   "pnou_agent"
#define PNOU_AGENT_LIBRARY  "PnouAgent"
#define NID_pnouAgentChanOpen   0x85B59450u  /* tests/wire/test_agent_sim.py checks these */
#define NID_pnouAgentChanClose  0xB20AF303u
#define NID_pnouAgentChanRead   0xAFDB9F42u
#define NID_pnouAgentChanWrite  0x992470EFu

/* Returns the channel number, or <0 (-1 bad number, -2 in use, -3 no free slot). */
int pnouAgentChanOpen(u32 channel);
int pnouAgentChanClose(u32 channel);
/* Returns the count, 0 on timeout, or <0 if the channel is not open. */
int pnouAgentChanRead(u32 channel, void *buf, int max, int timeout_us);
/* Writes all bytes. Returns 0, or <0 if the channel is not open or there is no session. */
int pnouAgentChanWrite(u32 channel, const void *data, int len);

#endif
