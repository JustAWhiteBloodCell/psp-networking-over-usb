#include "wire.h"

#include "pnou_agent.h"

#include "log.h"

MessageBuilder::MessageBuilder(uint8_t type, uint32_t seq, uint16_t flags) {
	pnou_hdr hdr{};
	hdr.magic = PNOU_MAGIC;
	hdr.version = PNOU_VERSION;
	hdr.type = type;
	hdr.flags = flags;
	hdr.seq = seq;
	bytes_.resize(PNOU_HDR_SIZE);
	memcpy(bytes_.data(), &hdr, sizeof(hdr));
}

MessageBuilder &MessageBuilder::append(const void *data, size_t len) {
	const uint8_t *p = (const uint8_t *)data;
	bytes_.insert(bytes_.end(), p, p + len);
	return *this;
}

const std::vector<uint8_t> &MessageBuilder::finish() {
	const uint32_t length = (uint32_t)(bytes_.size() - PNOU_HDR_SIZE);
	memcpy(bytes_.data() + offsetof(pnou_hdr, length), &length, sizeof(length));
	return bytes_;
}

std::vector<uint8_t> make_error_reply(uint8_t type, uint32_t seq, int32_t ret, int32_t err) {
	MessageBuilder b(type | PNOU_TYPE_REPLY, seq, PNOU_FLAG_ERROR);
	pnou_reply r{ ret, err };
	b.add(r);
	return b.finish();
}

void StreamFramer::feed(const uint8_t *data, size_t len) {
	buf_.insert(buf_.end(), data, data + len);
}

bool StreamFramer::next(Message *out) {
	for (;;) {
		if (buf_.size() < PNOU_HDR_SIZE) {
			return false;
		}
		pnou_hdr hdr;
		memcpy(&hdr, buf_.data(), sizeof(hdr));
		if (hdr.magic != PNOU_MAGIC || hdr.length > maxPayload_) {
			// WIRE-20 and WIRE-70: drop one byte and look for the magic again.
			size_t skip = 1;
			while (skip + 4 <= buf_.size()) {
				uint32_t m;
				memcpy(&m, buf_.data() + skip, 4);
				if (m == PNOU_MAGIC) {
					break;
				}
				skip++;
			}
			if (skip + 4 > buf_.size()) {
				// Keep the last 3 bytes: they can be the start of a magic.
				skip = buf_.size() >= 3 ? buf_.size() - 3 : 0;
				if (skip == 0) {
					return false;
				}
			}
			badBytes_ += skip;
			LOGW("framer: discarded %zu bad bytes", skip);
			buf_.erase(buf_.begin(), buf_.begin() + skip);
			continue;
		}
		if (buf_.size() < PNOU_HDR_SIZE + hdr.length) {
			return false;
		}
		out->hdr = hdr;
		out->payload.assign(buf_.begin() + PNOU_HDR_SIZE, buf_.begin() + PNOU_HDR_SIZE + hdr.length);
		buf_.erase(buf_.begin(), buf_.begin() + PNOU_HDR_SIZE + hdr.length);
		return true;
	}
}

const char *pnou_type_name(uint8_t type) {
	switch (type & ~PNOU_TYPE_REPLY) {
	case PNOU_HELLO: return "HELLO";
	case PNOU_PING: return "PING";
	case PNOU_BYE: return "BYE";
	case PNOU_EVENT: return "EVENT";
	case PNOU_CANCEL: return "CANCEL";
	case PNOU_LOG: return "LOG";
	case PNOU_CREDIT: return "CREDIT";
	case PNOU_CTL: return "CTL";
	case PNOU_SOCKET: return "SOCKET";
	case PNOU_BIND: return "BIND";
	case PNOU_LISTEN: return "LISTEN";
	case PNOU_ACCEPT: return "ACCEPT";
	case PNOU_CONNECT: return "CONNECT";
	case PNOU_SENDTO: return "SENDTO";
	case PNOU_RECVFROM: return "RECVFROM";
	case PNOU_SENDMSG: return "SENDMSG";
	case PNOU_RECVMSG: return "RECVMSG";
	case PNOU_SETSOCKOPT: return "SETSOCKOPT";
	case PNOU_GETSOCKOPT: return "GETSOCKOPT";
	case PNOU_GETNAME: return "GETNAME";
	case PNOU_SHUTDOWN: return "SHUTDOWN";
	case PNOU_CLOSE: return "CLOSE";
	case PNOU_ABORT: return "ABORT";
	case PNOU_POLL: return "POLL";
	case PNOU_SELECT: return "SELECT";
	case PNOU_INET_TERM: return "INET_TERM";
	case PNOU_CBSTAT: return "CBSTAT";
	case PNOU_RES_NTOA: return "RES_NTOA";
	case PNOU_RES_ATON: return "RES_ATON";
	// The dev agent (DOC-66 section 4).
	case PNOU_A_HELLO: return "A_HELLO";
	case PNOU_IO_OPEN: return "IO_OPEN";
	case PNOU_IO_CLOSE: return "IO_CLOSE";
	case PNOU_IO_READ: return "IO_READ";
	case PNOU_IO_WRITE: return "IO_WRITE";
	case PNOU_IO_LSEEK: return "IO_LSEEK";
	case PNOU_IO_DOPEN: return "IO_DOPEN";
	case PNOU_IO_DREAD: return "IO_DREAD";
	case PNOU_IO_DCLOSE: return "IO_DCLOSE";
	case PNOU_IO_GETSTAT: return "IO_GETSTAT";
	case PNOU_IO_REMOVE: return "IO_REMOVE";
	case PNOU_IO_MKDIR: return "IO_MKDIR";
	case PNOU_IO_RMDIR: return "IO_RMDIR";
	case PNOU_IO_RENAME: return "IO_RENAME";
	case PNOU_CHAN_DATA: return "CHAN_DATA";
	case PNOU_CHAN_CREDIT: return "CHAN_CREDIT";
	case PNOU_MOD_LDSTART: return "MOD_LDSTART";
	case PNOU_MOD_STUN: return "MOD_STUN";
	case PNOU_MOD_LIST: return "MOD_LIST";
	case PNOU_A_RESET: return "A_RESET";
	case PNOU_EXC: return "EXC";
	case PNOU_A_UPDATE: return "A_UPDATE";
	case PNOU_A_DIAG: return "A_DIAG";
	case PNOU_A_NATIVE: return "A_NATIVE";
	default: return "?";
	}
}
