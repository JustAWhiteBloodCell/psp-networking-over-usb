/*
 * AGENT backend (DEV-51, DOC-66 section 8): the psp-nou byte stream on channel 5 of the dev agent
 * (pnou_agent.prx). pnou-agentd forwards channel 5 to TCP port 10105, where psp-nou-host connects.
 * The rules of PSPLINK mode apply: a byte stream, credit, max_payload 2048, PING (DEV-06 to DEV-09).
 *
 * The agent functions are found at run time: B-k loads and runs without the agent.
 */
#include <pspkernel.h>
#include <string.h>
#include <systemctrl.h>

#include "backend.h"
#include "pnou_agent_lib.h"
#include "pnou_proto.h"

static int (*p_open)(u32 chan);
static int (*p_close)(u32 chan);
static int (*p_read)(u32 chan, void *buf, int max, int timeout_us);
static int (*p_write)(u32 chan, const void *data, int len);
static int g_open;

static void *find(u32 nid) {
	return (void *)(uintptr_t)sctrlHENFindFunction(PNOU_AGENT_MODULE, PNOU_AGENT_LIBRARY, nid);
}

int pnou_agent_present(void) {
	return find(NID_pnouAgentChanWrite) != NULL;
}

static int agent_open(void) {
	p_open = find(NID_pnouAgentChanOpen);
	p_close = find(NID_pnouAgentChanClose);
	p_read = find(NID_pnouAgentChanRead);
	p_write = find(NID_pnouAgentChanWrite);
	if (!p_open || !p_close || !p_read || !p_write) return -1;
	if (p_open(PNOU_PSPLINK_CHANNEL) != PNOU_PSPLINK_CHANNEL) return -2;  /* channel 5 is in use */
	g_open = 1;
	return 0;
}

static void agent_close(void) {
	if (g_open) p_close(PNOU_PSPLINK_CHANNEL);  /* as DEV-24 */
	g_open = 0;
}

/* The caller holds the send lock: chunks of two messages must not mix. */
static int agent_write(const void *data, int len) {
	return p_write(PNOU_PSPLINK_CHANNEL, data, len) < 0 ? -1 : 0;
}

static int agent_read(void *buf, int max, int timeout_us) {
	/* As PSPLINK mode: no data and a stopped agent look the same. The PING timer finds link loss. */
	const int n = p_read(PNOU_PSPLINK_CHANNEL, buf, max, timeout_us);
	if (n < 0) {
		sceKernelDelayThread(timeout_us);
		return 0;
	}
	return n;
}

const pnou_backend pnou_backend_agent = {
	"agent", 2, PNOU_PSPLINK_PAYLOAD, 1,
	agent_open, agent_close, agent_write, agent_read,
};
