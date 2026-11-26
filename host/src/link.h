// Links between the host bridge and the PSP (part C1, DOC-65 section 3).
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "wire.h"

class Link {
public:
	virtual ~Link() = default;
	// The fd to poll and the events, or -1 if there is nothing to poll now.
	virtual int pollFd() const = 0;
	virtual short pollEvents() const = 0;
	// Called when pollFd() is ready. Adds complete messages to out.
	virtual void onReady(short revents, std::vector<Message> *out) = 0;
	// Called each loop. Does reconnect attempts. Returns the ms until the next attempt, or -1.
	virtual int tick() { return -1; }
	virtual bool connected() const = 0;
	// Sends one whole message. Returns false and disconnects on failure.
	virtual bool send(const std::vector<uint8_t> &bytes) = 0;
	virtual void disconnect() = 0;
	virtual std::string describe() const = 0;
	virtual void setMaxPayload(uint32_t maxPayload) = 0;

	std::function<void()> onUp;
	std::function<void()> onDown;
};

// Parses a --link value: "tcp:<host>:<port>" (client, DEV-08) or "tcp-listen:<port>" (TEST-01).
// "usb" is not built yet (step 12 of the build order). Returns nullptr and sets error on failure.
std::unique_ptr<Link> make_link(const std::string &spec, std::string *error);
