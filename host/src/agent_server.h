// pnou-agentd (component D, DOC-66): the host side of the dev agent. It serves a host folder as
// host0: (section 5). Phase 2 adds the command port, phase 3 the channels.
#pragma once

#include <cstdint>
#include <dirent.h>
#include <map>
#include <string>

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
	size_t openHandles() const { return files_.size() + dirs_.size(); }

	// PSP errno for a host errno (AGT-13).
	static int32_t pspErrno(int hostErrno);
	// The host path for a protocol path, or "" and *err (PSP error code) if it is not permitted
	// (AGT-23). forCreate: the file can be new; then only its folder must exist.
	std::string resolve(const std::string &path, bool forCreate, int32_t *err) const;

private:
	void onHello(const Message &m);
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
	uint32_t nextHandle_ = 1;
	std::map<uint32_t, int> files_;
	std::map<uint32_t, DIR *> dirs_;
	std::map<uint32_t, std::string> dirPaths_;
};
