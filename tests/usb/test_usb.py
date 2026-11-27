"""L2u (DOC-60): psp-nou-host with --link usb, against a fake PSP on dummy_hcd (tools/usbgadget).

The USB part is real: libusb, usbfs, the host controller driver (dummy_hcd), FunctionFS, bulk
transfers and zero-length packets. The PSP side is pnou_wire.py or the host simulation of B-k
and B-u (tests/sim), through the gadget's TCP relay. B1n (psp/link/backend_native.c) is NOT in
this test: it runs only on a PSP.

Needs: Linux, sudo with no password (the gadget loads dummy_hcd and makes a configfs gadget),
and a psp-nou-host built with libusb-1.0. Run:
    python3 -m unittest discover -s tests/usb -v
It is not part of tests/wire because of sudo.
"""
import os
import re
import socket
import struct
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "wire"))
import pnou_wire as W  # noqa: E402
import test_wire as TW  # noqa: E402

ROOT = TW.ROOT
GADGET = os.path.join(ROOT, "tools", "usbgadget", "pnou_gadget.py")
SIM_DIR = os.environ.get("PNOU_SIM_DIR", os.path.join(ROOT, "build", "host", "sim"))
GOLDEN = os.path.join(ROOT, "tests", "sim", "golden")
TEST_PID = "01cb"


class Gadget:
    proc = None
    port = 0
    log = None

    @classmethod
    def start(cls):
        cls.port = TW.free_port()
        cls.log = tempfile.NamedTemporaryFile(prefix="pnou-gadget-", suffix=".log", delete=False)
        cls.proc = subprocess.Popen(["sudo", "-n", sys.executable, GADGET, "--port", str(cls.port), "--pid", TEST_PID,
                                     "--owner", str(os.getuid())], stdout=subprocess.PIPE, stderr=cls.log, text=True)
        line = cls.proc.stdout.readline()
        if not line.startswith("ready"):
            cls.stop()
            raise unittest.SkipTest("pnou-gadget did not start: " + open(cls.log.name).read()[-500:])

    @classmethod
    def stop(cls):
        if cls.proc:
            subprocess.run(["sudo", "-n", "kill", "-TERM", str(cls.proc.pid)])
            try:
                cls.proc.wait(5)
            except subprocess.TimeoutExpired:
                subprocess.run(["sudo", "-n", "kill", "-KILL", str(cls.proc.pid)])
            cls.proc.stdout.close()
            cls.proc = None
        if cls.log:
            cls.log.close()
            if os.environ.get("PNOU_KEEP_LOGS"):
                sys.stderr.write("gadget log: %s\n" % cls.log.name)
            else:
                os.unlink(cls.log.name)


def setUpModule():
    if not sys.platform.startswith("linux"):
        raise unittest.SkipTest("Linux only (dummy_hcd)")
    if not os.path.exists(TW.HOST_BIN):
        raise unittest.SkipTest("build the host bridge first")
    with open(TW.HOST_BIN, "rb") as f:
        if b"libusb_init" not in f.read():
            raise unittest.SkipTest("psp-nou-host has no USB link (build with libusb-1.0)")
    if subprocess.run(["sudo", "-n", "true"], capture_output=True).returncode != 0:
        raise unittest.SkipTest("needs sudo with no password (for dummy_hcd and configfs)")
    TW.Peer.start()
    Gadget.start()


def tearDownModule():
    Gadget.stop()
    TW.Peer.stop()


class UsbBridge:
    """psp-nou-host --link usb. Same interface as test_wire.Bridge."""

    def __init__(self, extra=()):
        self.ctl_port = TW.free_port()
        self.log = tempfile.NamedTemporaryFile(prefix="pnou-host-usb-", suffix=".log", delete=False)
        self.proc = subprocess.Popen([TW.HOST_BIN, "--link", "usb", "--pid", TEST_PID, "--log", "debug",
                                      "--ctl-port", str(self.ctl_port)] + list(extra), stdout=self.log, stderr=self.log)
        self.port = Gadget.port  # The PSP side connects to the gadget.

    def client(self, timeout=10.0):
        c = W.WireClient(TW.LOCAL, Gadget.port, timeout=timeout)
        return c

    def text(self):
        with open(self.log.name) as f:
            return f.read()

    def wait_log(self, pattern, timeout=10.0):
        deadline = time.time() + timeout
        while time.time() < deadline:
            if re.search(pattern, self.text()):
                return True
            time.sleep(0.05)
        return False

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


class UsbTest(unittest.TestCase):
    def setUp(self):
        self.bridge = UsbBridge()
        self.addCleanup(self.bridge.stop)
        self.c = self.bridge.client()
        self.addCleanup(self.c.close)

    def echo(self, n):
        p = bytes((i * 13 + 7) & 0xFF for i in range(n))
        m = self.c.wait(self.c.send(W.PING, p), 5)
        return m is not None and m.payload == p


class Link(UsbTest):
    def test_hello_high_speed(self):  # WIRE-04, DOC-40 4
        s = self.c.hello(max_payload=16384)  # B1n (PNOU_NATIVE_PAYLOAD)
        self.assertEqual(s["max_payload"], 16384)
        self.assertTrue(self.bridge.wait_log(r"USB device open \(.*high speed, IN 0x81 max packet 512, OUT 0x02"),
                        self.bridge.text())

    def test_message_sizes_and_zlp(self):  # WIRE-05, WIRE-06, HOST-11
        self.c.hello()
        # Totals (16 + n) at, below and above multiples of 64 and 512, up to 64 KiB.
        for n in (0, 8, 47, 48, 49, 496, 497, 1008, 4080, 16368, 16384, 60000, 65520, 65536):
            self.assertTrue(self.echo(n), "PING echo of %d bytes" % n)

    def test_many_in_order(self):  # HOST-10: one OUT transfer at a time, in queue order
        self.c.hello()
        seqs = [self.c.send(W.PING, struct.pack("<Q", i)) for i in range(300)]
        for i, s in enumerate(seqs):
            m = self.c.wait(s, 5)
            self.assertEqual(m.payload, struct.pack("<Q", i))

    def test_tcp_echo_through_peer(self):  # TEST-22 over USB
        self.c.hello()
        fd = self.c.socket(W.SOCK_STREAM).ret
        self.assertEqual(self.c.connect(fd, TW.LOCAL, TW.Peer.base).ret, 0)
        self.assertEqual(self.c.sendto(fd, b"hello over usb").ret, 14)
        self.assertEqual(self.c.recv_all(fd, 14), b"hello over usb")

    def test_host_ping_when_idle(self):  # HOST-13
        self.c.hello()
        m = self.c.next_request(timeout=4)
        self.assertIsNotNone(m, "no PING from the host in 4 s")
        self.assertEqual(m.type, W.PING)
        self.assertGreaterEqual(m.seq, 0x7F000000)
        self.c.sock.sendall(W.HDR.pack(W.MAGIC, W.VERSION, W.PING | W.REPLY, 0, m.seq, len(m.payload)) + m.payload)
        self.assertTrue(self.echo(8))  # The PING reply does not go to the bridge as a message.

    def test_no_ping_reply_is_link_loss(self):  # HOST-13: 3 PINGs with no reply
        self.c.hello()
        self.assertTrue(self.bridge.wait_log(r"3 PINGs with no reply", timeout=12), self.bridge.text()[-800:])
        self.assertTrue(self.bridge.wait_log(r"session .* closed: link down", timeout=3))


class Detach(unittest.TestCase):
    def test_unplug_closes_session_and_replug_is_new(self):  # HOST-12, WIRE-61, WIRE-64
        b = UsbBridge()
        self.addCleanup(b.stop)
        c = b.client()
        s1 = c.hello()
        fd = c.socket(W.SOCK_STREAM).ret
        self.assertGreater(fd, 0)
        c.close()  # The gadget unplugs the device.
        self.assertTrue(b.wait_log(r"USB device lost"), b.text()[-800:])
        self.assertTrue(b.wait_log(r"session %016x closed: link down" % s1["session_id"]))
        c = b.client()
        self.addCleanup(c.close)
        s2 = c.hello()
        self.assertNotEqual(s2["session_id"], s1["session_id"])
        m = c.close_fd(fd)
        self.assertEqual((m.ret, m.err), (-1, W.EBADF))

    def test_bridge_restart_with_device_plugged(self):  # DOC-40 4: "after each disconnect"
        c = W.WireClient(TW.LOCAL, Gadget.port, timeout=10)
        self.addCleanup(c.close)
        b = UsbBridge()
        c.hello()
        b.stop()
        b2 = UsbBridge()
        self.addCleanup(b2.stop)
        self.assertTrue(b2.wait_log(r"USB device open"), b2.text())
        s = c.hello()  # B-k sends HELLO again (DEV-07); here the test does it.
        self.assertEqual(s["version"], 1)


class Sim(unittest.TestCase):
    """B-k and B-u (host simulation) over the USB link. The sim backend is a stream with credit, as
    PSPLINK; the gadget makes one IN transfer of each message."""

    def run_cap(self, cap):
        exe = os.path.join(SIM_DIR, cap + "_sim")
        if not os.path.exists(exe):
            self.skipTest("build the simulation first")
        b = UsbBridge()
        self.addCleanup(b.stop)
        with tempfile.TemporaryDirectory() as host0:
            with open(os.path.join(host0, "pnou_test.cfg"), "w") as f:
                f.write("peer=127.0.0.1\nbase=%d\nutility=0\n" % TW.Peer.base)
            env = dict(os.environ, PNOU_SIM_PORT=str(Gadget.port), PNOU_SIM_HOST0=host0)
            r = subprocess.run([exe], env=env, capture_output=True, text=True, timeout=120)
            out = ""
            path = os.path.join(host0, "__testoutput.txt")
            if os.path.exists(path):
                with open(path) as f:
                    out = f.read()
        self.assertEqual([l for l in out.splitlines() if l.startswith("[FAIL]")], [], out + r.stderr)
        self.assertRegex(out, r"\[DONE\] \d+ checks, 0 failed")
        with open(os.path.join(GOLDEN, cap + ".txt")) as f:
            self.assertEqual(out.splitlines(), f.read().splitlines())  # Same as over the TCP link

    def test_cap_pure(self):
        self.run_cap("cap_pure")

    def test_cap_tcp(self):
        self.run_cap("cap_tcp")

    def test_cap_apctl(self):
        self.run_cap("cap_apctl")

    def test_ctl_loadexec_over_usb(self):  # DOC-10 section 10 on the USB link
        b = UsbBridge()
        self.addCleanup(b.stop)
        with tempfile.TemporaryDirectory() as host0:
            env = dict(os.environ, PNOU_SIM_PORT=str(Gadget.port), PNOU_SIM_HOST0=host0)
            p = subprocess.Popen([os.path.join(SIM_DIR, "idle_sim")], env=env, stderr=subprocess.PIPE, text=True)
            ctl = TW.CtlClient(b.ctl_port)
            self.addCleanup(ctl.close)
            deadline = time.time() + 10
            while " session=1 " not in ctl.cmd("status") and time.time() < deadline:
                time.sleep(0.1)
            self.assertEqual(ctl.cmd("loadexec ms0:/PSP/GAME/PSPLINK/EBOOT.PBP"), "ok")
            _, err = p.communicate(timeout=10)
            self.assertEqual(p.returncode, 72, err)
        self.assertTrue(b.wait_log(r"session .* closed"))


class Speed(UsbTest):
    def test_report_throughput(self):  # CAP-20 on dummy_hcd: a smoke test, not a PSP number
        self.c.hello()
        p = bytes(16000)
        t = time.time()
        for _ in range(100):
            self.c.wait(self.c.send(W.PING, p), 5)
        dt = time.time() - t
        t = time.time()
        for _ in range(300):
            self.c.wait(self.c.send(W.PING, b"12345678"), 5)
        rtt = (time.time() - t) / 300
        sys.stderr.write("\n  dummy_hcd: 16000-byte echo %.1f MB/s each way, small round trip %.0f us " %
                         (100 * 16000 / dt / 1e6, rtt * 1e6))
        self.assertLess(rtt, 0.05)


if __name__ == "__main__":
    unittest.main()
