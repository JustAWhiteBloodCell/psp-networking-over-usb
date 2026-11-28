// pnou-agentd (component D, DOC-66): the host side of the dev agent. It serves a host folder as
// host0: (section 5). Phase 2 adds the command port, phase 3 the channels.
#pragma once

#include <cstdint>
#include <chrono>
#include <dirent.h>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "link.h"
#include "pnou_agent.h"
#include "wire.h"

class AgentServer {
public:
	// root: the host0: folder (AGT-23).
	AgentServer(Link *link, std::string root);
	~AgentServer();

	void handle(const Message &m);
	void onLinkDown();

	bool sessionUp() const { return session_; }
	uint32_t firmware() const { return firmware_; }
	bool gameMode() const { return game_; }
	uint32_t resetFlags() const { return helloFlags_ & PNOU_HELLO_F_CTL_MASK; }
	size_t openHandles() const { return files_.size() + dirs_.size(); }

	// A request to G (MOD_*, A_RESET). done gets the reply, or nullptr after timeoutMs or at the
	// session end (AGT-33: D gives the time limit, G has none).
	using Reply = std::function<void(const Message *reply)>;
	void request(uint8_t type, const std::vector<uint8_t> &payload, int timeoutMs, Reply done);
	// ms until the next request time limit, or -1.
	int msUntilDeadline() const;
	void processDeadlines();
	// Called after each new session (A_HELLO), and at its end.
	std::function<void()> onSession;
	std::function<void()> onSessionEnd;
	// Channels (section 8): CHAN_DATA and CHAN_CREDIT from G.
	std::function<void(uint32_t channel, const uint8_t *data, size_t len)> onChanData;
	std::function<void(uint32_t channel, uint32_t bytes)> onChanCredit;
	// The start credit that G gives for each channel (A_HELLO chan_window, AGT-52).
	uint32_t pspChanWindow() const { return pspChanWindow_; }
	// The start credit that D gives G for each channel (A_HELLO reply).
	static constexpr uint32_t kHostChanWindow = 65536;
	// Sends one message to G (no reply). Returns false if there is no session.
	bool sendToPsp(uint8_t type, const void *p1, size_t l1, const void *p2 = nullptr, size_t l2 = 0);
	uint32_t pspMaxPayload() const { return pspMaxPayload_; }

	// PSP errno for a host errno (AGT-13).
	static int32_t pspErrno(int hostErrno);
	// The host path for a protocol path, or "" and *err (PSP error code) if it is not permitted
	// (AGT-23). forCreate: the file can be new; then only its folder must exist.
	std::string resolve(const std::string &path, bool forCreate, int32_t *err) const;

private:
	void onHello(const Message &m);
	void failPending();
	void endSession(const char *why);
	void reply(const Message &req, const void *data, size_t len, const void *tail = nullptr, size_t tailLen = 0);
	void replyRet(const Message &req, int32_t ret);
	void onIo(const Message &m);
	std::string pathAt(const Message &m, size_t offset) const;

	Link *link_;
	std::string root_;
	bool session_ = false;
	uint32_t firmware_ = 0;
	bool game_ = false;
	uint32_t pspMaxPayload_ = PNOU_MIN_PAYLOAD;
	uint32_t helloFlags_ = 0;
	uint32_t pspChanWindow_ = 0;
	uint32_t nextSeq_ = 1;
	struct Pending {
		uint8_t type;
		std::chrono::steady_clock::time_point deadline;
		Reply done;
	};
	std::map<uint32_t, Pending> pending_;
	uint32_t nextHandle_ = 1;
	std::map<uint32_t, int> files_;
	std::map<uint32_t, DIR *> dirs_;
	std::map<uint32_t, std::string> dirPaths_;
};
