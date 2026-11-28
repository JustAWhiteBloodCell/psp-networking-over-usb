// The channel ports of pnou-agentd (DOC-66 section 8). Channel N is TCP 127.0.0.1:<base> + N, with
// one client at a time (AGT-51). psp-nou-host connects to channel 5 (DEV-51).
#pragma once

#include <cstdint>
#include <poll.h>
#include <string>
#include <vector>

class AgentServer;

class AgentChannels {
public:
	static constexpr uint32_t kFirst = 1;
	static constexpr uint32_t kLast = 7;

	explicit AgentChannels(AgentServer *server);
	~AgentChannels();

	// Listens on base + 1 to base + 7. base 0: any free ports (tests: see port()).
	bool listen(uint16_t base, std::string *error);
	uint16_t port(uint32_t channel) const { return chans_[channel].port; }

	size_t addPollFds(std::vector<pollfd> *fds) const;
	// "ch<N>=<psp credit>/<out bytes>/<from psp>/<to psp>/<credit got>" for the open channels.
	std::string describe() const;
	void afterPoll(const std::vector<pollfd> &fds, size_t first, size_t count);

private:
	struct Chan {
		int listenFd = -1;
		int clientFd = -1;
		uint16_t port = 0;
		uint32_t pspCredit = 0;   // bytes D can send to G now (AGT-52)
		std::string out;          // from G, not yet written to the client
		bool reading = false;     // the client fd is in the poll set for POLLIN
		uint64_t fromPsp = 0, toPsp = 0, creditGot = 0;
	};

	void onSession();
	void onSessionEnd();
	void onData(uint32_t ch, const uint8_t *data, size_t len);
	void flush(uint32_t ch);
	void readClient(uint32_t ch);
	void dropClient(uint32_t ch);

	AgentServer *server_;
	Chan chans_[kLast + 1];
};
