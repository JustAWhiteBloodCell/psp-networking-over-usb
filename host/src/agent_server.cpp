// pnou-agentd file server (DOC-66 sections 4 and 5).
#include "agent_server.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "log.h"

namespace {

const char *const kAgentSource = "agent";

std::string real_path(const std::string &p) {
	char buf[PATH_MAX];
	return realpath(p.c_str(), buf) ? std::string(buf) : std::string();
}

bool under(const std::string &path, const std::string &root) {
	return path == root || (path.size() > root.size() && path.compare(0, root.size(), root) == 0 && path[root.size()] == '/');
}

void to_time(time_t t, pnou_agent_time *out) {
	struct tm tm {};
	localtime_r(&t, &tm);
	out->year = (uint16_t)(tm.tm_year + 1900);
	out->month = (uint16_t)(tm.tm_mon + 1);
	out->day = (uint16_t)tm.tm_mday;
	out->hour = (uint16_t)tm.tm_hour;
	out->minute = (uint16_t)tm.tm_min;
	out->second = (uint16_t)tm.tm_sec;
	out->microsecond = 0;
}

void to_stat(const struct stat &st, pnou_agent_stat *out) {
	memset(out, 0, sizeof(*out));
	const uint32_t perm = st.st_mode & 0777;
	if (S_ISDIR(st.st_mode)) {
		out->mode = (int32_t)(PNOU_FIO_S_IFDIR | perm);
		out->attr = PNOU_FIO_SO_IFDIR | ((perm >> 6) & 7);
	} else {
		out->mode = (int32_t)(PNOU_FIO_S_IFREG | perm);
		out->attr = PNOU_FIO_SO_IFREG | ((perm >> 6) & 7);
	}
	out->size = S_ISDIR(st.st_mode) ? 0 : (int64_t)st.st_size;
	to_time(st.st_ctime, &out->ctime);
	to_time(st.st_atime, &out->atime);
	to_time(st.st_mtime, &out->mtime);
}

int host_flags(uint32_t f) {
	int o;
	switch (f & 3) {
	case 2: o = O_WRONLY; break;
	case 3: o = O_RDWR; break;
	default: o = O_RDONLY; break;
	}
	if (f & 0x0100) o |= O_APPEND;
	if (f & 0x0200) o |= O_CREAT;
	if (f & 0x0400) o |= O_TRUNC;
	if (f & 0x0800) o |= O_EXCL;
	return o | O_CLOEXEC;
}

}  // namespace

AgentServer::AgentServer(Link *link, std::string root) : link_(link) {
	root_ = real_path(root);
	if (root_.empty()) root_ = root;
}

AgentServer::~AgentServer() {
	pending_.clear();  // no callbacks during destruction
	endSession(nullptr);
}

int32_t AgentServer::pspErrno(int e) {
	int p;
	switch (e) {
	case ENAMETOOLONG: p = PNOU_PSP_ENAMETOOLONG; break;
	case ENOTEMPTY: p = PNOU_PSP_ENOTEMPTY; break;
	case ELOOP: p = 92; break;
	case ENOSYS: p = 88; break;
	case EOPNOTSUPP: p = PNOU_EOPNOTSUPP; break;
	default: p = (e > 0 && e <= 34) ? e : 5; break;  // 1 to 34 are the same in newlib
	}
	return PNOU_SCE_ERRNO(p);
}

std::string AgentServer::resolve(const std::string &path, bool forCreate, int32_t *err) const {
	*err = 0;
	if (path.size() >= PNOU_AGENT_PATH_MAX) {
		*err = PNOU_SCE_ERRNO(PNOU_PSP_ENAMETOOLONG);
		return "";
	}
	// AGT-23: no ".." component.
	size_t i = 0;
	while (i <= path.size()) {
		size_t j = path.find('/', i);
		if (j == std::string::npos) j = path.size();
		if (path.compare(i, j - i, "..") == 0 && j - i == 2) {
			*err = PNOU_SCE_ERRNO(13);  // EACCES
			return "";
		}
		i = j + 1;
	}
	std::string rel = path;
	while (!rel.empty() && rel[0] == '/') rel.erase(0, 1);
	const std::string full = rel.empty() ? root_ : root_ + "/" + rel;
	// A link must not lead out of the root.
	std::string check = real_path(full);
	if (check.empty()) {
		const int e = errno;
		// The nearest folder that exists must be in the root. Else EACCES, also for a file that
		// does not exist: the PSP side must not learn what is outside the root.
		std::string up = full;
		std::string parent;
		while (parent.empty()) {
			const size_t slash = up.rfind('/');
			if (slash == std::string::npos || slash == 0) break;
			up.resize(slash);
			parent = real_path(up);
		}
		if (parent.empty() || !under(parent, root_)) {
			*err = PNOU_SCE_ERRNO(13);
			return "";
		}
		const size_t slash = full.rfind('/');
		const bool parentIsFolder = real_path(full.substr(0, slash)) == parent;
		if (e != ENOENT || !forCreate || !parentIsFolder) {
			*err = pspErrno(e);
			return "";
		}
		return full;
	}
	if (!under(check, root_)) {
		*err = PNOU_SCE_ERRNO(13);
		return "";
	}
	return full;
}

void AgentServer::reply(const Message &req, const void *data, size_t len, const void *tail, size_t tailLen) {
	MessageBuilder b(req.hdr.type | PNOU_TYPE_REPLY, req.hdr.seq);
	b.append(data, len);
	if (tailLen) b.append(tail, tailLen);
	link_->send(b.finish());
}

void AgentServer::replyRet(const Message &req, int32_t ret) {
	reply(req, &ret, sizeof(ret));
}

std::string AgentServer::pathAt(const Message &m, size_t offset) const {
	if (offset >= m.payload.size()) return "";
	const char *p = (const char *)m.payload.data() + offset;
	return std::string(p, strnlen(p, m.payload.size() - offset));
}

void AgentServer::request(uint8_t type, const std::vector<uint8_t> &payload, int timeoutMs, Reply done) {
	if (!session_) {
		done(nullptr);
		return;
	}
	const uint32_t seq = nextSeq_++;
	if (nextSeq_ == 0) nextSeq_ = 1;
	pending_[seq] = { type, std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs), std::move(done) };
	MessageBuilder b(type, seq);
	if (!payload.empty()) b.append(payload.data(), payload.size());
	link_->send(b.finish());
}

int AgentServer::msUntilDeadline() const {
	if (pending_.empty()) return -1;
	auto first = pending_.begin()->second.deadline;
	for (const auto &p : pending_) first = std::min(first, p.second.deadline);
	const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(first - std::chrono::steady_clock::now()).count();
	return ms < 0 ? 0 : (int)ms + 1;
}

void AgentServer::processDeadlines() {
	const auto now = std::chrono::steady_clock::now();
	std::vector<Reply> late;
	for (auto it = pending_.begin(); it != pending_.end();) {
		if (it->second.deadline <= now) {
			LOGW("agent: %s seq %u timed out", pnou_type_name(it->second.type), it->first);
			late.push_back(std::move(it->second.done));
			it = pending_.erase(it);
		} else {
			++it;
		}
	}
	for (Reply &r : late) r(nullptr);
}

void AgentServer::failPending() {
	std::map<uint32_t, Pending> old;
	old.swap(pending_);
	for (auto &p : old) p.second.done(nullptr);
}

void AgentServer::endSession(const char *why) {
	for (auto &f : files_) close(f.second);  // AGT-24
	for (auto &d : dirs_) closedir(d.second);
	files_.clear();
	dirs_.clear();
	dirPaths_.clear();
	const bool was = session_;
	if (session_ && why) LOGI("agent: session ended (%s)", why);
	session_ = false;
	failPending();
	if (was && why && onSessionEnd) onSessionEnd();
}

bool AgentServer::sendToPsp(uint8_t type, const void *p1, size_t l1, const void *p2, size_t l2) {
	if (!session_) return false;
	MessageBuilder b(type, 0);
	b.append(p1, l1);
	if (l2) b.append(p2, l2);
	return link_->send(b.finish());
}

void AgentServer::onLinkDown() {
	endSession("link down");
}

void AgentServer::onHello(const Message &m) {
	pnou_agent_hello h{};
	if (!m.read(0, &h) || h.min_version > PNOU_AGENT_VERSION || h.max_version < PNOU_AGENT_VERSION) {
		LOGW("agent: A_HELLO with no common version");
		return;
	}
	if (session_) endSession("new A_HELLO");
	session_ = true;
	firmware_ = h.firmware;
	game_ = (h.flags & PNOU_A_HELLO_F_GAME) != 0;
	pspMaxPayload_ = h.max_payload;
	helloFlags_ = h.flags;
	pspChanWindow_ = h.chan_window;
	pnou_agent_hello_reply r{};
	r.ret = 0;
	r.max_payload = PNOU_NATIVE_PAYLOAD;
	r.chan_window = kHostChanWindow;
	reply(m, &r, sizeof(r));
	LOGI("agent: session open. Firmware %08x, %s, max payload %u, host0: = %s", firmware_,
		game_ ? "game" : "XMB", pspMaxPayload_, root_.c_str());
	if (onSession) onSession();
}

void AgentServer::handle(const Message &m) {
	const uint8_t t = m.hdr.type;
	switch (t) {
	case PNOU_A_HELLO:
		onHello(m);
		return;
	case PNOU_PING:
		if (!session_) {
			// G has a session from an earlier D (pnou-agentd restarted). BYE makes it send A_HELLO.
			const uint32_t reason = 0;
			MessageBuilder b(PNOU_BYE, 0);
			b.add(reason);
			link_->send(b.finish());
			return;
		}
		reply(m, m.payload.data(), m.payload.size());
		return;
	case PNOU_BYE:
		endSession("BYE from PSP");
		return;
	case PNOU_CHAN_DATA: {
		pnou_chan_hdr h{};
		if (session_ && m.read(0, &h) && onChanData) {
			onChanData(h.channel, m.payload.data() + sizeof(h), m.payload.size() - sizeof(h));
		}
		return;
	}
	case PNOU_CHAN_CREDIT: {
		pnou_chan_credit c{};
		if (session_ && m.read(0, &c) && onChanCredit) onChanCredit(c.channel, c.bytes);
		return;
	}
	case PNOU_LOG: {
		pnou_log_hdr lh{};
		if (m.read(0, &lh)) {
			const std::string text(m.payload.begin() + sizeof(lh), m.payload.end());
			LOGI("PSP[%s] %s", lh.source == PNOU_SRC_AGENT ? kAgentSource : "?", text.c_str());
		}
		return;
	}
	default:
		break;
	}
	if (m.isReply()) {
		auto it = pending_.find(m.hdr.seq);
		if (it != pending_.end() && it->second.type == m.baseType()) {
			Reply done = std::move(it->second.done);
			pending_.erase(it);
			done(&m);
		}
		return;
	}
	if (t >= PNOU_IO_OPEN && t <= PNOU_IO_RENAME) {
		if (!session_) {
			replyRet(m, PNOU_A_EIO);
			return;
		}
		onIo(m);
		return;
	}
	LOGD("agent: %s (0x%02x) not handled", pnou_type_name(t), t);
}

void AgentServer::onIo(const Message &m) {
	int32_t err = 0;
	switch (m.hdr.type) {
	case PNOU_IO_OPEN: {
		pnou_io_open o{};
		if (!m.read(0, &o)) return replyRet(m, PNOU_A_EIO);
		const int flags = host_flags(o.flags);
		const std::string p = resolve(pathAt(m, sizeof(o)), (flags & O_CREAT) != 0, &err);
		if (err) return replyRet(m, err);
		const int fd = open(p.c_str(), flags, o.mode ? (mode_t)(o.mode & 0777) : 0644);
		if (fd < 0) return replyRet(m, pspErrno(errno));
		struct stat st {};
		if (fstat(fd, &st) == 0 && S_ISDIR(st.st_mode)) {
			close(fd);
			return replyRet(m, PNOU_SCE_ERRNO(21));  // EISDIR
		}
		const uint32_t h = nextHandle_++;
		files_[h] = fd;
		LOGD("agent: open %s -> %u", p.c_str(), h);
		return replyRet(m, (int32_t)h);
	}
	case PNOU_IO_CLOSE: {
		pnou_io_handle h{};
		if (!m.read(0, &h) || !files_.count(h.handle)) return replyRet(m, PNOU_SCE_ERRNO(PNOU_EBADF));
		close(files_[h.handle]);
		files_.erase(h.handle);
		return replyRet(m, 0);
	}
	case PNOU_IO_READ: {
		pnou_io_read r{};
		if (!m.read(0, &r) || !files_.count(r.handle)) return replyRet(m, PNOU_SCE_ERRNO(PNOU_EBADF));
		// AGT-14: the reply must fit in the PSP max payload.
		const uint32_t limit = pspMaxPayload_ > 16 ? pspMaxPayload_ - 16 : 0;
		std::vector<uint8_t> buf(r.len < limit ? r.len : limit);
		const ssize_t n = read(files_[r.handle], buf.data(), buf.size());
		if (n < 0) return replyRet(m, pspErrno(errno));
		const int32_t ret = (int32_t)n;
		return reply(m, &ret, sizeof(ret), buf.data(), (size_t)n);
	}
	case PNOU_IO_WRITE: {
		pnou_io_write w{};
		if (!m.read(0, &w) || !files_.count(w.handle)) return replyRet(m, PNOU_SCE_ERRNO(PNOU_EBADF));
		const ssize_t n = write(files_[w.handle], m.payload.data() + sizeof(w), m.payload.size() - sizeof(w));
		return replyRet(m, n < 0 ? pspErrno(errno) : (int32_t)n);
	}
	case PNOU_IO_LSEEK: {
		pnou_io_lseek s{};
		pnou_io_lseek_reply r{};
		if (!m.read(0, &s) || !files_.count(s.handle)) {
			r.ret = PNOU_SCE_ERRNO(PNOU_EBADF);
		} else if (s.whence > 2) {
			r.ret = PNOU_SCE_ERRNO(PNOU_EINVAL);
		} else {
			const off_t pos = lseek(files_[s.handle], (off_t)s.offset, (int)s.whence);  // SEEK_* are 0, 1, 2
			if (pos < 0) {
				r.ret = pspErrno(errno);
			} else {
				r.position = pos;
			}
		}
		return reply(m, &r, sizeof(r));
	}
	case PNOU_IO_DOPEN: {
		const std::string p = resolve(pathAt(m, 0), false, &err);
		if (err) return replyRet(m, err);
		DIR *d = opendir(p.c_str());
		if (!d) return replyRet(m, pspErrno(errno));
		const uint32_t h = nextHandle_++;
		dirs_[h] = d;
		dirPaths_[h] = p;
		return replyRet(m, (int32_t)h);
	}
	case PNOU_IO_DREAD: {
		pnou_io_handle h{};
		if (!m.read(0, &h) || !dirs_.count(h.handle)) return replyRet(m, PNOU_SCE_ERRNO(PNOU_EBADF));
		errno = 0;
		struct dirent *e = readdir(dirs_[h.handle]);
		if (!e) return replyRet(m, errno ? pspErrno(errno) : 0);
		pnou_io_stat_reply r{};
		struct stat st {};
		if (stat((dirPaths_[h.handle] + "/" + e->d_name).c_str(), &st) == 0) to_stat(st, &r.stat);
		r.ret = 1;
		return reply(m, &r, sizeof(r), e->d_name, strlen(e->d_name) + 1);
	}
	case PNOU_IO_DCLOSE: {
		pnou_io_handle h{};
		if (!m.read(0, &h) || !dirs_.count(h.handle)) return replyRet(m, PNOU_SCE_ERRNO(PNOU_EBADF));
		closedir(dirs_[h.handle]);
		dirs_.erase(h.handle);
		dirPaths_.erase(h.handle);
		return replyRet(m, 0);
	}
	case PNOU_IO_GETSTAT: {
		pnou_io_stat_reply r{};
		const std::string p = resolve(pathAt(m, 0), false, &err);
		struct stat st {};
		if (err) {
			r.ret = err;
		} else if (stat(p.c_str(), &st) < 0) {
			r.ret = pspErrno(errno);
		} else {
			to_stat(st, &r.stat);
		}
		return reply(m, &r, sizeof(r));
	}
	case PNOU_IO_REMOVE: {
		const std::string p = resolve(pathAt(m, 0), false, &err);
		if (err) return replyRet(m, err);
		return replyRet(m, unlink(p.c_str()) < 0 ? pspErrno(errno) : 0);
	}
	case PNOU_IO_MKDIR: {
		pnou_io_mkdir d{};
		if (!m.read(0, &d)) return replyRet(m, PNOU_A_EIO);
		const std::string p = resolve(pathAt(m, sizeof(d)), true, &err);
		if (err) return replyRet(m, err);
		return replyRet(m, mkdir(p.c_str(), d.mode ? (mode_t)(d.mode & 0777) : 0755) < 0 ? pspErrno(errno) : 0);
	}
	case PNOU_IO_RMDIR: {
		const std::string p = resolve(pathAt(m, 0), false, &err);
		if (err) return replyRet(m, err);
		if (p == root_) return replyRet(m, PNOU_SCE_ERRNO(13));
		return replyRet(m, rmdir(p.c_str()) < 0 ? pspErrno(errno) : 0);
	}
	case PNOU_IO_RENAME: {
		const std::string from = pathAt(m, 0);
		const std::string to = pathAt(m, from.size() + 1);
		const std::string a = resolve(from, false, &err);
		if (err) return replyRet(m, err);
		const std::string b = resolve(to, true, &err);
		if (err) return replyRet(m, err);
		return replyRet(m, rename(a.c_str(), b.c_str()) < 0 ? pspErrno(errno) : 0);
	}
	default:
		return replyRet(m, PNOU_A_ENOTSUP);
	}
}
