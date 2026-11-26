// Messages and stream framing (DOC-10).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "pnou_proto.h"

struct Message {
	pnou_hdr hdr{};
	std::vector<uint8_t> payload;

	uint8_t baseType() const { return hdr.type & ~PNOU_TYPE_REPLY; }
	bool isReply() const { return (hdr.type & PNOU_TYPE_REPLY) != 0; }

	// Reads a struct at offset. Returns false if the payload is too short.
	template <typename T>
	bool read(size_t offset, T *out) const {
		if (offset > payload.size() || payload.size() - offset < sizeof(T)) {
			return false;
		}
		memcpy(out, payload.data() + offset, sizeof(T));
		return true;
	}
};

// Builds one message. The payload grows with append().
class MessageBuilder {
public:
	MessageBuilder(uint8_t type, uint32_t seq, uint16_t flags = 0);
	template <typename T>
	MessageBuilder &add(const T &value) { return append(&value, sizeof(T)); }
	MessageBuilder &append(const void *data, size_t len);
	size_t size() const { return bytes_.size() - PNOU_HDR_SIZE; }
	// Returns header + payload, with the header length field set.
	const std::vector<uint8_t> &finish();

private:
	std::vector<uint8_t> bytes_;
};

// A reply that has only ret and err, with flag ERROR (DOC-10 section 3).
std::vector<uint8_t> make_error_reply(uint8_t type, uint32_t seq, int32_t ret, int32_t err);

// Splits a byte stream into messages (WIRE-70). Discards bytes until the magic on a bad header.
class StreamFramer {
public:
	explicit StreamFramer(uint32_t maxPayload = PNOU_MAX_PAYLOAD) : maxPayload_(maxPayload) {}
	void setMaxPayload(uint32_t maxPayload) { maxPayload_ = maxPayload; }
	void feed(const uint8_t *data, size_t len);
	// Returns true and fills out when a whole message is available.
	bool next(Message *out);
	void reset() { buf_.clear(); }
	uint64_t badBytes() const { return badBytes_; }

private:
	std::vector<uint8_t> buf_;
	uint32_t maxPayload_;
	uint64_t badBytes_ = 0;
};

const char *pnou_type_name(uint8_t type);
