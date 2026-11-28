"""L2 wire suites (DOC-60 section 6): Component C through the TCP test link, with no PSP.

Run:  python3 -m unittest discover -s tests/wire -v
      (pytest also collects these: python3 -m pytest tests/wire)
Needs: build/host/psp-nou-host (cmake -S host -B build/host && cmake --build build/host).
"""
import os
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest

sys.path.insert(0, os.path.dirname(__file__))
import pnou_wire as W  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
HOST_BIN = os.environ.get("PNOU_HOST_BIN", os.path.join(ROOT, "build", "host", "psp-nou-host"))
PEER = os.path.join(ROOT, "tools", "peer", "pnou_peer.py")
LOCAL = "127.0.0.1"


def free_port():
    s = socket.socket()
    s.bind((LOCAL, 0))
    p = s.getsockname()[1]
    s.close()
    return p


class Peer:
    """pnou-peer on a free block of ports (TEST-17)."""
    proc = None
    base = 0

    @classmethod
    def start(cls):
        if cls.proc:
            return
        for _ in range(20):
            base = free_port() // 100 * 100
            if base + 20 > 65535:
                continue
            proc = subprocess.Popen([sys.executable, PEER, "--bind", LOCAL, "--base", str(base)],
                                    stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
            if proc.stdout.readline().strip() == "ready":
                cls.proc, cls.base = proc, base
                return
            proc.kill()
            proc.wait()
            proc.stdout.close()
        raise RuntimeError("cannot start pnou-peer")

    @classmethod
    def stop(cls):
        if cls.proc:
            cls.proc.kill()
            cls.proc.wait()
            cls.proc.stdout.close()
            cls.proc = None


def setUpModule():
    if not os.path.exists(HOST_BIN):
        raise unittest.SkipTest("build the host bridge first: " + HOST_BIN)
    Peer.start()


def tearDownModule():
    Peer.stop()


class Bridge:
    def __init__(self, extra=(), ctl=False):
        self.port = free_port()
        self.ctl_port = free_port() if ctl else None
        if ctl:
            extra = list(extra) + ["--ctl-port", str(self.ctl_port)]
        self.log = tempfile.NamedTemporaryFile(prefix="pnou-host-", suffix=".log", delete=False)
        self.proc = subprocess.Popen([HOST_BIN, "--link", "tcp-listen:%d" % self.port, "--log", "debug"] + list(extra),
                                     stdout=self.log, stderr=self.log)

    def client(self):
        return W.WireClient(LOCAL, self.port)

    def stop(self):
        self.proc.terminate()
        try:
            self.proc.wait(3)
        except subprocess.TimeoutExpired:
            self.proc.kill()
        self.log.close()
        if os.environ.get("PNOU_KEEP_LOGS"):
            sys.stderr.write("bridge log: %s\n" % self.log.name)
        else:
            os.unlink(self.log.name)


class WireTest(unittest.TestCase):
    extra_args = ()

    def setUp(self):
        self.bridge = Bridge(self.extra_args)
        self.c = self.bridge.client()
        self.session = self.c.hello()

    def tearDown(self):
        self.c.close()
        self.bridge.stop()

    # helpers
    def port(self, offset):
        return Peer.base + offset

    def tcp(self, offset=0):
        fd = self.c.socket(W.SOCK_STREAM).ret
        self.assertGreater(fd, 0)
        m = self.c.connect(fd, LOCAL, self.port(offset))
        self.assertEqual(m.ret, 0, m)
        return fd

    def udp(self, bind_port=0):
        fd = self.c.socket(W.SOCK_DGRAM).ret
        self.assertGreater(fd, 0)
        if bind_port is not None:
            self.assertEqual(self.c.bind(fd, "0.0.0.0", bind_port).ret, 0)
        return fd

    def local_port(self, fd):
        m = self.c.getname(fd)
        self.assertEqual(m.ret, 0)
        return W.parse_sockaddr(m.data)["port"]

    def assertFails(self, m, errno):
        self.assertEqual(m.ret, -1, m)
        self.assertEqual(m.err, errno, m)


class Session(WireTest):
    def test_hello_reply(self):
        self.assertEqual(self.session["version"], 1)
        self.assertEqual(self.session["max_payload"], 65536)
        self.assertEqual(self.session["ssid"], "psp-nou")

    def test_ping_echo(self):
        m = self.c.call(W.PING, b"12345678")
        self.assertEqual(m.payload, b"12345678")

    def test_unknown_type_is_eopnotsupp(self):  # HOST-24
        self.assertFails(self.c.call(0x7E), W.EOPNOTSUPP)

    def test_short_payload_is_einval(self):  # DOC-40 5.2 step 1
        self.assertFails(self.c.call(W.SOCKET, b"\x02\x00"), W.EINVAL)

    def test_new_hello_new_session(self):  # WIRE-31, WIRE-64
        fd = self.tcp()
        s2 = self.c.hello()
        self.assertNotEqual(s2["session_id"], self.session["session_id"])
        self.assertFails(self.c.close_fd(fd), W.EBADF)

    def test_garbage_before_message_is_skipped(self):  # WIRE-70
        self.c.send_raw(b"\x01\x02junk-junk-junk-junk")
        m = self.c.call(W.PING, b"abcdefgh")
        self.assertEqual(m.payload, b"abcdefgh")


class CreditFlow(unittest.TestCase):
    """WIRE-80: in PSPLINK mode the host must not send more than the window before it gets CREDIT."""

    def test_window_holds_replies_until_credit(self):
        b = Bridge()
        try:
            c = b.client()
            s = c.hello(max_payload=2048, flags=W.HELLO_F_CREDIT)
            self.assertEqual(s["max_payload"], 2048)
            used = 16 + 112  # the HELLO reply
            fd = c.socket(W.SOCK_STREAM).ret
            used += 16 + 8
            self.assertEqual(c.connect(fd, LOCAL, Peer.base + 1).ret, 0)
            used += 16 + 8
            c.sendto(fd, struct.pack("<I", 20000))
            used += 16 + 12
            c.credit(used)  # Give back all that was used: the window is full again.
            time.sleep(0.2)  # tcp-source has sent its data
            seqs = [c.recvfrom_send(fd, 2000) for _ in range(3)]
            first = c.wait(seqs[0], timeout=2)
            self.assertEqual(first.ret, 2000)
            # 2 x (16 + 8 + 2000) = 4048 > 3072: the second reply must wait for credit.
            self.assertIsNone(c.wait(seqs[1], timeout=0.5))
            c.credit(16 + 8 + 2000)
            self.assertEqual(c.wait(seqs[1], timeout=2).ret, 2000)
            self.assertIsNone(c.wait(seqs[2], timeout=0.5))
            c.credit(16 + 8 + 2000)
            self.assertEqual(c.wait(seqs[2], timeout=2).ret, 2000)
            c.close()
        finally:
            b.stop()

    def test_max_payload_capped_by_window(self):
        b = Bridge()
        try:
            c = b.client()
            s = c.hello(max_payload=65536, flags=W.HELLO_F_CREDIT)
            self.assertEqual(s["max_payload"], W.PSPLINK_WINDOW - 16)
            c.close()
        finally:
            b.stop()


class CtlClient:
    """One connection to the bridge control port (DOC-40 8.1)."""

    def __init__(self, port):
        deadline = time.time() + 5
        while True:
            try:
                self.sock = socket.create_connection((LOCAL, port), timeout=10)
                break
            except OSError:
                if time.time() > deadline:
                    raise
                time.sleep(0.05)
        self.buf = b""

    def send(self, line):
        self.sock.sendall((line + "\n").encode())

    def line(self):
        while b"\n" not in self.buf:
            chunk = self.sock.recv(512)
            if not chunk:
                raise ConnectionError("control port closed")
            self.buf += chunk
        l, self.buf = self.buf.split(b"\n", 1)
        return l.decode()

    def cmd(self, line):
        self.send(line)
        return self.line()

    def close(self):
        self.sock.close()


class Ctl(unittest.TestCase):
    """DOC-10 section 10: restart commands from the control port to the PSP."""

    def setUp(self):
        self.bridge = Bridge(ctl=True)
        self.c = self.bridge.client()
        self.ctl = CtlClient(self.bridge.ctl_port)

    def tearDown(self):
        self.ctl.close()
        self.c.close()
        self.bridge.stop()

    def test_status_without_session(self):  # HOST-71
        self.assertRegex(self.ctl.cmd("status"), r"^ok session=0 id=[0-9a-f]{16} ctl=none$")
        self.assertEqual(self.ctl.cmd("exit-vsh"), "error no session")

    def test_status_shows_hello_ops(self):  # WIRE-91
        self.c.hello(flags=W.HELLO_F_CTL_ALL | W.HELLO_F_CREDIT)
        self.assertRegex(self.ctl.cmd("status"), r"^ok session=1 id=[0-9a-f]{16} ctl=exit-vsh,loadexec,cold-reset$")

    def test_loadexec_round_trip(self):  # WIRE-93
        self.c.hello(flags=W.HELLO_F_CTL_ALL)
        self.ctl.send("loadexec ms0:/PSP/GAME/PSPLINK/EBOOT.PBP")
        m = self.c.next_request()
        self.assertEqual(m.type, W.CTL)
        self.assertNotEqual(m.seq, 0)
        op, arg, path = W.CTL_REQ.unpack(m.payload)
        self.assertEqual((op, arg), (W.CTL_LOADEXEC, 0))
        self.assertEqual(path.rstrip(b"\0"), b"ms0:/PSP/GAME/PSPLINK/EBOOT.PBP")
        self.c.reply(W.CTL, m.seq, 0, W.ERR_KEEP)
        self.assertEqual(self.ctl.line(), "ok")
        self.c.send(W.BYE, struct.pack("<I", 1), seq=0)
        self.assertRegex(self.ctl.cmd("status"), r"^ok session=0 ")

    def test_op_not_in_hello_is_not_sent(self):  # WIRE-92
        self.c.hello(flags=W.HELLO_F_CTL_EXIT_VSH)
        self.assertEqual(self.ctl.cmd("cold-reset"), "error the PSP build does not have cold-reset")
        self.assertIsNone(self.c.next_request(timeout=0.3))
        self.ctl.send("exit-vsh")
        m = self.c.next_request()
        self.assertEqual(W.CTL_REQ.unpack(m.payload)[0], W.CTL_EXIT_VSH)

    def test_psp_refuses(self):  # WIRE-94, WIRE-95
        self.c.hello(flags=W.HELLO_F_CTL_ALL)
        self.ctl.send("loadexec host0:/x.prx")
        m = self.c.next_request()
        self.c.reply(W.CTL, m.seq, -1, W.EINVAL)
        self.assertRegex(self.ctl.line(), r"^error the PSP refused the request \(EINVAL")
        self.ctl.send("cold-reset")
        m = self.c.next_request()
        self.c.reply(W.CTL, m.seq, -1, W.EOPNOTSUPP)
        self.assertRegex(self.ctl.line(), r"^error the PSP does not support this operation")

    def test_no_reply_is_timeout(self):  # HOST-72
        self.c.hello(flags=W.HELLO_F_CTL_ALL)
        t0 = time.time()
        self.ctl.send("exit-vsh")
        self.assertIsNotNone(self.c.next_request())
        self.assertEqual(self.ctl.line(), "error timeout")
        self.assertGreater(time.time() - t0, 2.5)

    def test_session_end_fails_pending(self):
        self.c.hello(flags=W.HELLO_F_CTL_ALL)
        self.ctl.send("exit-vsh")
        self.assertIsNotNone(self.c.next_request())
        self.c.close()
        self.assertRegex(self.ctl.line(), r"^error session closed")

    def test_bad_commands(self):
        self.assertRegex(self.ctl.cmd("reboot"), r"^error unknown command")
        self.assertEqual(self.ctl.cmd("loadexec"), "error loadexec needs a path")
        self.assertRegex(self.ctl.cmd("status"), r"^ok ")  # The connection stays usable.


class NoSession(unittest.TestCase):
    def test_rpc_before_hello_is_enetdown(self):  # UNET-25, WIRE-30
        b = Bridge()
        try:
            c = b.client()
            m = c.call(W.SOCKET, struct.pack("<iii", 2, 1, 0))
            self.assertEqual((m.ret, m.err), (-1, W.ENETDOWN))
            c.close()
        finally:
            b.stop()


class Tcp(WireTest):
    def test22_echo_round_trip(self):  # TEST-22
        fd = self.c.socket(W.SOCK_STREAM)
        self.assertEqual(fd.err, 0)
        fd = fd.ret
        m = self.c.connect(fd, LOCAL, self.port(0))
        self.assertEqual(m.ret, 0)
        m = self.c.sendto(fd, b"hello psp")
        self.assertEqual(m.ret, 9)
        self.assertEqual(m.err, W.ERR_KEEP)  # WIRE-42
        self.assertEqual(struct.unpack("<I", m.data)[0], 1)  # may_continue: blocking stream
        self.assertEqual(self.c.recv_all(fd, 9), b"hello psp")
        m = self.c.close_fd(fd)
        self.assertEqual((m.ret, m.err), (0, 0))

    def test_large_receive_through_payload_limit(self):  # WIRE-51
        fd = self.tcp(1)
        n = 1 << 20
        self.c.sendto(fd, struct.pack("<I", n))
        data = self.c.recv_all(fd, n, timeout=20)
        self.assertEqual(len(data), n)
        self.assertEqual(data[:300], bytes(i & 0xFF for i in range(300)))
        m = self.c.recvfrom(fd, 100)
        self.assertEqual(m.ret, 0)  # EOF

    def test_blocking_stream_send_sends_all(self):  # HOST-46
        fd = self.tcp(2)
        n = 60000
        m = self.c.sendto(fd, b"z" * n, timeout=10)
        self.assertEqual(m.ret, n)
        self.assertEqual(self.c.shutdown(fd, W.SHUT_WR).ret, 0)
        (count,) = struct.unpack("<Q", self.c.recv_all(fd, 8))
        self.assertEqual(count, n)

    def test_connect_refused(self):
        dead = free_port()
        fd = self.c.socket(W.SOCK_STREAM).ret
        self.assertFails(self.c.connect(fd, LOCAL, dead), W.ECONNREFUSED)
        # A failed connect throws the TCP state away (pspautotests net/inet/errors).
        self.assertFails(self.c.bind(fd, "0.0.0.0", 0), W.EINVAL)

    def test_nonblocking_connect_and_so_error(self):
        dead = free_port()
        fd = self.c.socket(W.SOCK_STREAM).ret
        self.assertEqual(self.c.setsockopt(fd, W.SOL_SOCKET, W.SO_NBIO, 1).ret, 0)
        m = self.c.connect(fd, LOCAL, dead)
        if m.ret == -1 and m.err == W.EINPROGRESS:
            time.sleep(0.1)
            _, v = self.c.getsockopt(fd, W.SOL_SOCKET, W.SO_ERROR)
            # An SCE code, not an errno: ECONNREFUSED reads as 0x8001006F.
            self.assertEqual(struct.unpack("<I", v)[0], 0x8001006F)
        else:
            self.assertFails(m, W.ECONNREFUSED)

    def test_listen_accept(self):
        fd = self.c.socket(W.SOCK_STREAM).ret
        self.assertEqual(self.c.bind(fd, "0.0.0.0", 0).ret, 0)
        self.assertEqual(self.c.listen(fd).ret, 0)
        port = self.local_port(fd)
        seq = self.c.accept_send(fd)
        time.sleep(0.1)
        py = socket.create_connection((LOCAL, port))
        m = self.c.wait(seq)
        self.assertGreater(m.ret, 0, m)
        addr = W.parse_sockaddr(m.data)
        self.assertEqual(addr["ip"], LOCAL)
        self.assertEqual(addr["port"], py.getsockname()[1])
        py.sendall(b"from-host")
        self.assertEqual(self.c.recv_all(m.ret, 9), b"from-host")
        py.close()

    def test_connect_on_listener_is_eopnotsupp(self):
        fd = self.c.socket(W.SOCK_STREAM).ret
        self.c.bind(fd, "0.0.0.0", 0)
        self.c.listen(fd)
        self.assertFails(self.c.connect(fd, LOCAL, self.port(0)), W.EOPNOTSUPP)

    def test_bind_twice_einval_and_addrinuse(self):
        a = self.c.socket(W.SOCK_STREAM).ret
        b = self.c.socket(W.SOCK_STREAM).ret
        self.assertEqual(self.c.bind(a, "0.0.0.0", 0).ret, 0)
        port = self.local_port(a)
        self.assertFails(self.c.bind(a, "0.0.0.0", 0), W.EINVAL)
        m = self.c.bind(b, "0.0.0.0", 0)  # port 0 never conflicts
        self.assertEqual(m.ret, 0)
        c = self.c.socket(W.SOCK_STREAM).ret
        # Port in use by a: as 4.4BSD in_pcbbind() (the host socket has SO_REUSEPORT, so the bridge decides).
        a2 = self.c.socket(W.SOCK_STREAM).ret
        self.c.close_fd(a)
        self.assertEqual(self.c.bind(a2, "0.0.0.0", port).ret, 0)
        self.assertFails(self.c.bind(c, "0.0.0.0", port), W.EADDRINUSE)

    def test_bind_short_namelen_einval(self):
        fd = self.c.socket(W.SOCK_STREAM).ret
        self.assertFails(self.c.bind(fd, "0.0.0.0", 0, addrlen=8), W.EINVAL)


class Blocking(WireTest):
    def test23_rcvtimeo(self):  # TEST-23
        fd = self.tcp(0)
        self.assertEqual(self.c.setsockopt(fd, W.SOL_SOCKET, W.SO_RCVTIMEO, 250000).ret, 0)
        t0 = time.time()
        m = self.c.recvfrom(fd, 100)
        dt = time.time() - t0
        self.assertFails(m, W.EAGAIN)
        self.assertGreaterEqual(dt, 0.230)
        self.assertLessEqual(dt, 0.290)

    def test_rcvtimeo_under_one_tick_is_no_timeout(self):  # PPSSPP SocketWaitUs
        fd = self.tcp(0)
        self.c.setsockopt(fd, W.SOL_SOCKET, W.SO_RCVTIMEO, 5000)
        seq = self.c.recvfrom_send(fd, 100)
        self.assertIsNone(self.c.wait(seq, timeout=0.4))
        self.c.sendto(fd, b"x")
        m = self.c.wait(seq)
        self.assertEqual((m.ret, m.data), (1, b"x"))

    def test_nonblocking_recv_eagain(self):
        fd = self.tcp(0)
        self.c.setsockopt(fd, W.SOL_SOCKET, W.SO_NBIO, 1)
        self.assertFails(self.c.recvfrom(fd, 10), W.EAGAIN)
        _, v = self.c.getsockopt(fd, W.SOL_SOCKET, W.SO_NBIO)
        self.assertEqual(struct.unpack("<I", v)[0], 0x80)

    def test_dontwait_flag(self):
        fd = self.tcp(0)
        self.assertFails(self.c.recvfrom(fd, 10, flags=W.MSG_DONTWAIT), W.EAGAIN)

    def test24_parked_call_does_not_stop_others(self):  # TEST-24, HOST-22
        a = self.tcp(0)
        b = self.tcp(0)
        seq_a = self.c.recvfrom_send(a, 100)
        m = self.c.sendto(b, b"ping")
        self.assertEqual(m.ret, 4)
        self.assertNotIn(seq_a, self.c.pending)  # a is still parked
        self.c.sendto(a, b"wake")
        m = self.c.wait(seq_a)
        self.assertEqual(m.data, b"wake")

    def test25_abort(self):  # TEST-25, HOST-42
        fd = self.tcp(0)
        seq = self.c.recvfrom_send(fd, 100)
        time.sleep(0.05)
        self.assertEqual(self.c.abort(fd).ret, 0)
        self.assertFails(self.c.wait(seq), W.EINTR)

    def test26_cancel(self):  # TEST-26, WIRE-60
        fd = self.tcp(0)
        seq = self.c.recvfrom_send(fd, 100)
        time.sleep(0.05)
        self.c.cancel(seq)
        self.c.sendto(fd, b"late")
        self.assertIsNone(self.c.wait(seq, timeout=0.5))
        # The data is still there for the next receive.
        self.assertEqual(self.c.recvfrom(fd, 100).data, b"late")

    def test_close_completes_parked_with_ebadf(self):  # HOST-43
        fd = self.tcp(0)
        seq = self.c.recvfrom_send(fd, 100)
        time.sleep(0.05)
        self.assertEqual(self.c.close_fd(fd).ret, 0)
        self.assertFails(self.c.wait(seq), W.EBADF)

    def test_slow_server_blocking_recv(self):
        fd = self.tcp(4)
        self.c.sendto(fd, struct.pack("<I", 300))
        self.c.sendto(fd, b"after-delay")
        t0 = time.time()
        data = self.c.recv_all(fd, 11)
        self.assertEqual(data, b"after-delay")
        self.assertGreaterEqual(time.time() - t0, 0.25)


class LinkLoss(unittest.TestCase):
    def test27_link_close_closes_sockets(self):  # TEST-27, WIRE-61
        b = Bridge()
        try:
            c = b.client()
            s1 = c.hello()
            fd = c.socket(W.SOCK_STREAM).ret
            self.assertEqual(c.connect(fd, LOCAL, Peer.base).ret, 0)
            c.recvfrom_send(fd, 100)
            local = W.parse_sockaddr(c.getname(fd).data)["port"]
            c.close()
            time.sleep(0.2)
            # The host socket is closed: its local port is free again.
            s = socket.socket()
            s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            s.bind((LOCAL, local))
            s.close()
            c = b.client()
            s2 = c.hello()
            self.assertNotEqual(s1["session_id"], s2["session_id"])
            self.assertEqual((c.close_fd(fd).ret, c.close_fd(fd).err), (-1, W.EBADF))
            c.close()
        finally:
            b.stop()


class PollSelect(WireTest):
    def test28_select(self):  # TEST-28
        a = self.udp()
        b = self.udp()
        pb = self.local_port(b)
        seq = self.c.select_send(max(a, b) + 1, read=[a, b], timeout=(1, 0))

        def later():
            time.sleep(0.1)
            u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            u.sendto(b"hi", (LOCAL, pb))
            u.close()
        threading.Thread(target=later).start()
        t0 = time.time()
        m = self.c.wait(seq, timeout=3)
        self.assertEqual(m.ret, 1, m)
        self.assertLess(time.time() - t0, 0.9)
        self.assertEqual(W.WireClient.fdset_members(m.data[0:32]), [b])

    def test_select_timeout_zero_sets(self):
        a = self.udp()
        t0 = time.time()
        m = self.c.wait(self.c.select_send(a + 1, read=[a], timeout=(0, 200000)), timeout=3)
        self.assertEqual(m.ret, 0)
        self.assertGreaterEqual(time.time() - t0, 0.18)
        self.assertEqual(m.data, bytes(96))

    def test_select_bad_fd_ebadf(self):
        self.assertFails(self.c.wait(self.c.select_send(50, read=[42], timeout=(0, 0))), W.EBADF)

    def test_select_bad_usec_einval(self):
        a = self.udp()
        self.assertFails(self.c.wait(self.c.select_send(a + 1, read=[a], timeout=(0, 1000000))), W.EINVAL)

    def test_poll_nval_and_writable(self):
        fd = self.tcp(0)
        m = self.c.wait(self.c.poll_send([(fd, W.POLLOUT), (200, W.POLLIN)], 0))
        self.assertEqual(m.ret, 2)
        rev = struct.unpack("<hh", m.data)
        self.assertTrue(rev[0] & W.POLLOUT)
        self.assertEqual(rev[1], W.POLLNVAL)

    def test_poll_waits_for_data(self):
        fd = self.tcp(0)
        seq = self.c.poll_send([(fd, W.POLLIN)], 2000)
        self.assertIsNone(self.c.wait(seq, timeout=0.2))
        self.c.sendto(fd, b"d")
        m = self.c.wait(seq)
        self.assertEqual(m.ret, 1)
        self.assertTrue(struct.unpack("<h", m.data)[0] & W.POLLIN)

    def test_poll_timeout(self):
        fd = self.tcp(0)
        m = self.c.wait(self.c.poll_send([(fd, W.POLLIN)], 150), timeout=2)
        self.assertEqual((m.ret, m.data), (0, b"\0\0"))


class Udp(WireTest):
    def test_udp_echo_with_address(self):
        fd = self.udp()
        m = self.c.sendto(fd, b"dgram", ip=LOCAL, port=self.port(10))
        self.assertEqual(m.ret, 5)
        self.assertEqual(struct.unpack("<I", m.data)[0], 0)  # may_continue: not a stream
        m = self.c.recvfrom(fd, 100, want_addr=1)
        self.assertEqual(m.ret, 5)
        addr = W.parse_sockaddr(m.data[:16])
        self.assertEqual((addr["len"], addr["family"], addr["ip"], addr["port"]), (16, W.AF_INET, LOCAL, self.port(10)))
        self.assertEqual(m.data[16:], b"dgram")

    def test29_datagram_larger_than_sndbuf(self):  # TEST-29, WIRE-52
        fd = self.udp()
        self.assertFails(self.c.sendto(fd, b"x" * 10000, ip=LOCAL, port=self.port(10)), W.EMSGSIZE)
        self.assertEqual(self.c.setsockopt(fd, W.SOL_SOCKET, W.SO_SNDBUF, 20000).ret, 0)
        self.assertEqual(self.c.sendto(fd, b"x" * 10000, ip=LOCAL, port=self.port(10)).ret, 10000)

    def test_udp_send_without_address_edestaddrreq(self):
        fd = self.udp()
        m = self.c.sendto(fd, b"x")
        self.assertEqual(m.ret, -1)
        self.assertEqual(m.err, 121)  # EDESTADDRREQ


class Sockopt(WireTest):
    def test30_rcvtimeo_reads_as_ticks(self):  # TEST-30
        fd = self.c.socket(W.SOCK_STREAM).ret
        m = self.c.setsockopt(fd, W.SOL_SOCKET, W.SO_RCVTIMEO, 250000)
        self.assertEqual((m.ret, m.err), (0, 0))
        _, v = self.c.getsockopt(fd, W.SOL_SOCKET, W.SO_RCVTIMEO)
        self.assertEqual(struct.unpack("<I", v)[0], 25)

    def test_defaults(self):  # XLAT-26
        t = self.c.socket(W.SOCK_STREAM).ret
        u = self.c.socket(W.SOCK_DGRAM).ret
        def get(fd, name):
            return struct.unpack("<I", self.c.getsockopt(fd, W.SOL_SOCKET, name)[1])[0]
        self.assertEqual((get(t, W.SO_SNDBUF), get(t, W.SO_RCVBUF)), (16384, 16384))
        self.assertEqual((get(u, W.SO_SNDBUF), get(u, W.SO_RCVBUF)), (9216, 41600))
        self.assertEqual(get(t, W.SO_TYPE), W.SOCK_STREAM)
        _, v = self.c.getsockopt(t, W.IPPROTO_IP, W.IP_TTL)
        self.assertEqual(struct.unpack("<I", v)[0], 64)

    def test_tcp_nodelay_reads_as_bsd_flag(self):
        fd = self.c.socket(W.SOCK_STREAM).ret
        self.assertEqual(self.c.setsockopt(fd, W.IPPROTO_TCP, W.TCP_NODELAY, 1).ret, 0)
        _, v = self.c.getsockopt(fd, W.IPPROTO_TCP, W.TCP_NODELAY)
        self.assertEqual(struct.unpack("<I", v)[0], 4)

    def test_flag_option_kept(self):
        fd = self.c.socket(W.SOCK_DGRAM).ret
        self.c.setsockopt(fd, W.SOL_SOCKET, W.SO_BROADCAST, 1)
        _, v = self.c.getsockopt(fd, W.SOL_SOCKET, W.SO_BROADCAST)
        self.assertEqual(struct.unpack("<I", v)[0], W.SO_BROADCAST)

    def test_short_optlen_copies_part(self):
        fd = self.c.socket(W.SOCK_STREAM).ret
        _, v = self.c.getsockopt(fd, W.SOL_SOCKET, W.SO_SNDBUF, optlen=2)
        self.assertEqual(len(v), 2)

    def test_errors(self):
        fd = self.c.socket(W.SOCK_DGRAM).ret
        self.assertFails(self.c.setsockopt(fd, W.SOL_SOCKET, 0x7777, 1), W.ENOPROTOOPT)
        self.assertFails(self.c.setsockopt(fd, W.IPPROTO_TCP, W.TCP_NODELAY, 1), W.EINVAL)  # UDP socket
        self.assertFails(self.c.setsockopt(fd, W.SOL_SOCKET, W.SO_SNDBUF, 0), W.EINVAL)
        self.assertFails(self.c.setsockopt(fd, W.SOL_SOCKET, W.SO_SNDBUF, 1 << 24), 105)  # ENOBUFS
        self.assertFails(self.c.setsockopt(99, W.SOL_SOCKET, W.SO_SNDBUF, 1), W.EBADF)


class SocketCalls(WireTest):
    def test_bad_socket_args(self):
        self.assertFails(self.c.socket(W.SOCK_STREAM, domain=3), W.EPROTONOSUPPORT)
        self.assertFails(self.c.socket(W.SOCK_STREAM, proto=17), W.EPROTONOSUPPORT)
        self.assertFails(self.c.socket(7), W.EPROTONOSUPPORT)

    def test_fd_numbers_round_robin(self):
        a = self.c.socket().ret
        b = self.c.socket().ret
        self.assertEqual((a, b), (1, 2))
        self.c.close_fd(a)
        self.assertEqual(self.c.socket().ret, 3)

    def test_getpeername_not_connected(self):
        fd = self.c.socket().ret
        self.assertFails(self.c.getname(fd, peer=True), W.ENOTCONN)

    def test_bad_fd(self):
        self.assertFails(self.c.recvfrom(77, 10), W.EBADF)
        self.assertFails(self.c.close_fd(77), W.EBADF)


class Resolver(WireTest):
    def setUp(self):
        self.hosts = tempfile.NamedTemporaryFile("w", suffix=".hosts", delete=False)
        self.hosts.write("10.20.30.40 game.example.test other.example.test\n")
        self.hosts.close()
        self.extra_args = ("--hosts", self.hosts.name)
        super().setUp()

    def tearDown(self):
        super().tearDown()
        os.unlink(self.hosts.name)

    def test31_hosts_file_override(self):  # TEST-31, HOST-51
        m = self.c.wait(self.c.resolve_send("GAME.example.test"))
        self.assertEqual(m.ret, 0)
        self.assertEqual(socket.inet_ntoa(m.data[:4]), "10.20.30.40")

    def test_localhost(self):
        m = self.c.wait(self.c.resolve_send("localhost"), timeout=5)
        self.assertEqual(m.ret, 0)
        self.assertEqual(socket.inet_ntoa(m.data[:4]), "127.0.0.1")

    def test_invalid_name(self):
        m = self.c.wait(self.c.resolve_send("no-such-host.invalid"), timeout=10)
        self.assertEqual(W.s32(m.ret), W.s32(W.RES_ERR_INVALID_HOST))


class FakeDns:
    """A DNS server on 127.0.0.1 that answers A queries from a table (with a CNAME first)."""
    def __init__(self, table):
        self.table, self.names = table, []
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("127.0.0.1", 0))
        self.port = self.sock.getsockname()[1]
        self.thread = threading.Thread(target=self.loop, daemon=True)
        self.thread.start()

    def loop(self):
        while True:
            try:
                q, peer = self.sock.recvfrom(1500)
            except OSError:
                return
            p, labels = 12, []
            while q[p]:
                labels.append(q[p + 1:p + 1 + q[p]].decode())
                p += 1 + q[p]
            name, question = ".".join(labels).lower(), q[12:p + 5]
            self.names.append(name)
            addr = self.table.get(name)
            flags = 0x8180 if addr else 0x8183  # NOERROR or NXDOMAIN
            ans = b""
            if addr:  # CNAME to the question name, then the A record
                ans = (b"\xc0\x0c" + struct.pack(">HHIH", 5, 1, 60, 2) + b"\xc0\x0c" +
                       b"\xc0\x0c" + struct.pack(">HHIH", 1, 1, 60, 4) + socket.inet_aton(addr))
            self.sock.sendto(q[:2] + struct.pack(">HHHHH", flags, 1, 2 if addr else 0, 0, 0) + question + ans, peer)

    def close(self):
        self.sock.close()


class ResolverDns(WireTest):  # HOST-52
    def setUp(self):
        self.dns = FakeDns({"gs.example.test": "67.222.156.250"})
        self.hosts = tempfile.NamedTemporaryFile("w", suffix=".hosts", delete=False)
        self.hosts.write("10.20.30.40 hosts.example.test\n")
        self.hosts.close()
        self.extra_args = ("--dns", "127.0.0.1", "--dns-port", str(self.dns.port), "--hosts", self.hosts.name)
        super().setUp()

    def tearDown(self):
        super().tearDown()
        self.dns.close()
        os.unlink(self.hosts.name)

    def test_query_goes_to_dns_server(self):
        m = self.c.wait(self.c.resolve_send("GS.example.test"), timeout=5)
        self.assertEqual(m.ret, 0)
        self.assertEqual(socket.inet_ntoa(m.data[:4]), "67.222.156.250")
        self.assertEqual(self.dns.names, ["gs.example.test"])

    def test_nxdomain(self):
        m = self.c.wait(self.c.resolve_send("none.example.test"), timeout=5)
        self.assertEqual(W.s32(m.ret), W.s32(W.RES_ERR_INVALID_HOST))

    def test_hosts_file_first(self):  # HOST-51: a hosts entry has priority
        m = self.c.wait(self.c.resolve_send("hosts.example.test"), timeout=5)
        self.assertEqual(socket.inet_ntoa(m.data[:4]), "10.20.30.40")
        self.assertEqual(self.dns.names, [])

    def test_address_literal(self):
        m = self.c.wait(self.c.resolve_send("1.2.3.4"), timeout=5)
        self.assertEqual(socket.inet_ntoa(m.data[:4]), "1.2.3.4")
        self.assertEqual(self.dns.names, [])


if __name__ == "__main__":
    unittest.main()
