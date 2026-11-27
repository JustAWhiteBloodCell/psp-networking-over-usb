// Links between the host bridge and the PSP (part C1, DOC-65 section 3).
#pragma once

#include <cstdint>
#include <deque>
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

	// Credit flow control (WIRE-80). With a window, send() queues a message until the PSP has
	// given enough CREDIT. window 0 turns it off and drops the queue.
	void setCreditWindow(uint32_t window);
	void addCredit(uint32_t bytes);
	size_t queuedMessages() const { return queue_.size(); }

protected:
	// Writes one whole message to the transport. Returns false on failure.
	virtual bool write(const std::vector<uint8_t> &bytes) = 0;
	// Called by send() in the subclasses that use credit.
	bool sendWithCredit(const std::vector<uint8_t> &bytes);

private:
	void flushQueue();
	uint32_t window_ = 0;
	uint32_t available_ = 0;
	std::deque<std::vector<uint8_t>> queue_;

public:

	std::function<void()> onUp;
	std::function<void()> onDown;
};

struct UsbLinkOptions;

// Parses a --link value: "usb" (DOC-40 4; usb options apply), "tcp:<host>:<port>" (client,
// DEV-08) or "tcp-listen:<port>" (TEST-01). Returns nullptr and sets error on failure.
std::unique_ptr<Link> make_link(const std::string &spec, const UsbLinkOptions &usb, std::string *error);
