"""Wire client library (component T, DOC-60 section 6).

Plays the PSP side (Component B) of the psp-nou protocol over a TCP stream link, so the host
bridge can be tested with no PSP. Layouts are those of proto/pnou_proto.h (DOC-10).
"""
import select
import socket
import struct
import time

MAGIC = 0x554F4E50
VERSION = 1
HDR = struct.Struct("<IBBHII")
REPLY = 0x80
FLAG_ERROR = 0x0001
ERR_KEEP = -1

HELLO, PING, BYE, EVENT, CANCEL, LOG, CREDIT = 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07
HELLO_F_CREDIT = 0x0001
CTL = 0x08
HELLO_F_CTL_EXIT_VSH, HELLO_F_CTL_LOADEXEC, HELLO_F_CTL_COLD_RESET = 0x0002, 0x0004, 0x0008
HELLO_F_CTL_ALL = 0x000E
CTL_EXIT_VSH, CTL_LOADEXEC, CTL_COLD_RESET = 1, 2, 3
CTL_REQ = struct.Struct("<II128s")
PSPLINK_WINDOW = 3072
(SOCKET, BIND, LISTEN, ACCEPT, CONNECT, SENDTO, RECVFROM, SENDMSG, RECVMSG, SETSOCKOPT,
 GETSOCKOPT, GETNAME, SHUTDOWN, CLOSE, ABORT, POLL, SELECT, INET_TERM, CBSTAT) = range(0x10, 0x23)
RES_NTOA, RES_ATON = 0x30, 0x31

# PSP constants (NetInetConstants.h)
AF_INET = 2
SOCK_STREAM, SOCK_DGRAM = 1, 2
SOL_SOCKET = 0xFFFF
SO_REUSEADDR, SO_BROADCAST = 0x0004, 0x0020
SO_SNDBUF, SO_RCVBUF, SO_RCVTIMEO, SO_SNDTIMEO, SO_ERROR, SO_TYPE, SO_NBIO = 0x1001, 0x1002, 0x1006, 0x1005, 0x1007, 0x1008, 0x1009
IPPROTO_IP, IPPROTO_TCP = 0, 6
TCP_NODELAY = 1
IP_TTL = 4
MSG_DONTWAIT = 0x80
POLLIN, POLLOUT, POLLNVAL = 0x001, 0x004, 0x020
SHUT_WR = 1

# PSP errno values (ERROR_INET_*)
EINTR, EBADF, EAGAIN, EINVAL, EMFILE = 4, 9, 11, 22, 24
EOPNOTSUPP, ECONNRESET, EAFNOSUPPORT, ENOPROTOOPT, ENETDOWN = 95, 104, 106, 109, 115
ECONNREFUSED, EADDRINUSE, EINPROGRESS, EMSGSIZE, EPROTONOSUPPORT, ENOTCONN = 111, 112, 119, 122, 123, 128

RES_ERR_TIMEOUT = 0x80410410
RES_ERR_INVALID_HOST = 0x80410414


def s32(v):
    return struct.unpack("<i", struct.pack("<I", v & 0xFFFFFFFF))[0]


def sockaddr(ip, port, family=AF_INET):
    return struct.pack("<BBH4s8x", 16, family, socket.htons(port), socket.inet_aton(ip))


def parse_sockaddr(b):
    ln, fam, port, addr = struct.unpack("<BBH4s8x", b[:16])
    return {"len": ln, "family": fam, "port": socket.ntohs(port), "ip": socket.inet_ntoa(addr)}


class Msg:
    def __init__(self, type_, flags, seq, payload):
        self.type, self.flags, self.seq, self.payload = type_, flags, seq, payload

    @property
    def ret(self):
        return struct.unpack_from("<i", self.payload, 0)[0]

    @property
    def err(self):
        return struct.unpack_from("<i", self.payload, 4)[0]

    @property
    def data(self):
        return self.payload[8:]

    def __repr__(self):
        return "Msg(type=0x%02x seq=%d ret=%d err=%d len=%d)" % (self.type, self.seq, self.ret, self.err, len(self.payload))


class WireClient:
    def __init__(self, host, port, timeout=5.0):
        deadline = time.time() + timeout
        while True:
            try:
                self.sock = socket.create_connection((host, port), timeout=timeout)
                break
            except OSError:
                if time.time() > deadline:
                    raise
                time.sleep(0.05)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.buf = b""
        self.seq = 0
        self.pending = {}

    def close(self):
        self.sock.close()

    # ---- framing ----
    def send(self, type_, payload=b"", seq=None, version=VERSION):
        if seq is None:
            self.seq += 1
            seq = self.seq
        self.sock.sendall(HDR.pack(MAGIC, version, type_, 0, seq, len(payload)) + payload)
        return seq

    def send_raw(self, data):
        self.sock.sendall(data)

    def _read_one(self, timeout):
        deadline = time.time() + timeout
        while True:
            if len(self.buf) >= HDR.size:
                magic, ver, type_, flags, seq, length = HDR.unpack_from(self.buf, 0)
                assert magic == MAGIC, "bad magic from host"
                if len(self.buf) >= HDR.size + length:
                    payload = self.buf[HDR.size:HDR.size + length]
                    self.buf = self.buf[HDR.size + length:]
                    return Msg(type_, flags, seq, payload)
            left = deadline - time.time()
            if left <= 0:
                return None
            r, _, _ = select.select([self.sock], [], [], left)
            if not r:
                return None
            chunk = self.sock.recv(65536 + HDR.size)
            if not chunk:
                raise ConnectionError("host closed the link")
            self.buf += chunk

    def wait(self, seq, timeout=5.0):
        """Waits for the reply with this seq. Other replies are kept for later."""
        if seq in self.pending:
            return self.pending.pop(seq)
        deadline = time.time() + timeout
        while True:
            m = self._read_one(max(0.0, deadline - time.time()))
            if m is None:
                return None
            if m.seq == seq and m.type & REPLY:
                return m
            self.pending[m.seq] = m

    def next_reply(self, timeout=5.0):
        if self.pending:
            k = sorted(self.pending)[0]
            return self.pending.pop(k)
        return self._read_one(timeout)

    def call(self, type_, payload=b"", timeout=5.0):
        m = self.wait(self.send(type_, payload), timeout)
        if m is None:
            raise TimeoutError("no reply to type 0x%02x" % type_)
        assert m.type == type_ | REPLY, m
        if m.ret < 0:
            assert m.flags & FLAG_ERROR and len(m.payload) == 8, "WIRE-43: %r" % m
        return m

    # ---- control ----
    def hello(self, max_payload=65536, game_id=b"PNOU00000", flags=0):
        p = struct.pack("<HHI6sHIIQ16s", 1, 1, max_payload, b"\x00\x11\x22\x33\x44\x55", flags, 0x06060010, 1, 0x1234, game_id)
        assert len(p) == 48
        m = self.call(HELLO, p)
        f = struct.unpack("<HHIQIIIII6sH33s3x32s", m.payload)
        return {
            "version": f[0], "max_payload": f[2], "session_id": f[3], "ip": socket.inet_ntoa(struct.pack("<I", f[4])),
            "ssid": f[11].split(b"\0")[0].decode(),
        }

    def reply(self, type_, seq, ret, err):
        """Sends a reply as B-k does (WIRE-43 for an error)."""
        flags = FLAG_ERROR if ret < 0 else 0
        payload = struct.pack("<ii", ret, err)
        self.sock.sendall(HDR.pack(MAGIC, VERSION, type_ | REPLY, flags, seq, len(payload)) + payload)

    def next_request(self, timeout=5.0):
        """The next message from the host that is not a reply (for example CTL)."""
        deadline = time.time() + timeout
        while True:
            m = self._read_one(max(0.0, deadline - time.time()))
            if m is None or not m.type & REPLY:
                return m
            self.pending[m.seq] = m

    # ---- sockets ----
    def socket(self, type_=SOCK_STREAM, proto=0, domain=AF_INET):
        return self.call(SOCKET, struct.pack("<iii", domain, type_, proto))

    def bind(self, fd, ip, port, addrlen=16):
        return self.call(BIND, struct.pack("<iI", fd, addrlen) + sockaddr(ip, port))

    def listen(self, fd, backlog=5):
        return self.call(LISTEN, struct.pack("<ii", fd, backlog))

    def accept_send(self, fd, want_addr=1):
        return self.send(ACCEPT, struct.pack("<iI", fd, want_addr))

    def connect_send(self, fd, ip, port):
        return self.send(CONNECT, struct.pack("<iI", fd, 16) + sockaddr(ip, port))

    def connect(self, fd, ip, port, timeout=5.0):
        m = self.wait(self.connect_send(fd, ip, port), timeout)
        assert m is not None, "no CONNECT reply"
        return m

    def sendto_send(self, fd, data, flags=0, ip=None, port=0):
        addr = sockaddr(ip, port) if ip else bytes(16)
        return self.send(SENDTO, struct.pack("<iiI", fd, flags, 16 if ip else 0) + addr + data)

    def sendto(self, fd, data, flags=0, ip=None, port=0, timeout=5.0):
        m = self.wait(self.sendto_send(fd, data, flags, ip, port), timeout)
        assert m is not None, "no SENDTO reply"
        return m

    def recvfrom_send(self, fd, length, flags=0, want_addr=0):
        return self.send(RECVFROM, struct.pack("<iiII", fd, flags, length, want_addr))

    def recvfrom(self, fd, length, flags=0, want_addr=0, timeout=5.0):
        m = self.wait(self.recvfrom_send(fd, length, flags, want_addr), timeout)
        assert m is not None, "no RECVFROM reply"
        return m

    def recv_all(self, fd, n, timeout=10.0):
        data = b""
        deadline = time.time() + timeout
        while len(data) < n:
            m = self.recvfrom(fd, n - len(data), timeout=max(0.1, deadline - time.time()))
            assert m.ret > 0, "recv failed or EOF: %r" % m
            data += m.data
        return data

    def setsockopt(self, fd, level, name, value):
        optval = struct.pack("<I", value) if isinstance(value, int) else value
        return self.call(SETSOCKOPT, struct.pack("<iiiI", fd, level, name, len(optval)) + optval)

    def getsockopt(self, fd, level, name, optlen=4):
        m = self.call(GETSOCKOPT, struct.pack("<iiiI", fd, level, name, optlen))
        if m.ret < 0:
            return m, None
        (n,) = struct.unpack_from("<I", m.data, 0)
        return m, m.data[4:4 + n]

    def getname(self, fd, peer=False):
        return self.call(GETNAME, struct.pack("<iI", fd, 1 if peer else 0))

    def shutdown(self, fd, how):
        return self.call(SHUTDOWN, struct.pack("<ii", fd, how))

    def close_fd(self, fd, rst=0):
        return self.call(CLOSE, struct.pack("<iI", fd, rst))

    def abort(self, fd):
        return self.call(ABORT, struct.pack("<i", fd))

    def credit(self, nbytes):
        self.send(CREDIT, struct.pack("<I", nbytes), seq=0)

    def cancel(self, seq):
        self.send(CANCEL, struct.pack("<I", seq), seq=0)

    def poll_send(self, entries, timeout_ms):
        p = struct.pack("<iI", timeout_ms, len(entries))
        for fd, ev in entries:
            p += struct.pack("<ihh", fd, ev, 0)
        return self.send(POLL, p)

    def select_send(self, nfds, read=(), write=(), timeout=None):
        sets = [bytearray(32), bytearray(32), bytearray(32)]
        for fd in read:
            sets[0][fd >> 3] |= 1 << (fd & 7)
        for fd in write:
            sets[1][fd >> 3] |= 1 << (fd & 7)
        mask = (1 if read else 0) | (2 if write else 0)
        sec, usec = (timeout if timeout is not None else (0, 0))
        p = struct.pack("<iIIII", nfds, 1 if timeout is not None else 0, sec, usec, mask) + bytes(sets[0]) + bytes(sets[1]) + bytes(sets[2])
        return self.send(SELECT, p)

    @staticmethod
    def fdset_members(b):
        return [i for i in range(256) if b[i >> 3] & (1 << (i & 7))]

    # ---- resolver ----
    def resolve_send(self, name, timeout_s=2, retries=1):
        n = name.encode() + b"\0"
        return self.send(RES_NTOA, struct.pack("<III", timeout_s, retries, len(n)) + n)
