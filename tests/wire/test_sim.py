"""L2s: the PSP modules (B-k, B-u) and the L3 test modules, compiled for the host (tests/sim), run
against psp-nou-host and pnou-peer. No PSP needed.

The golden files (tests/sim/golden/<cap>.txt) are a regression record of the simulation only. They
are NOT the expected files of DOC-60 section 3: those come from the psp-wlan target (TEST-06).
Set PNOU_SIM_UPDATE=1 to write the golden files again (examine the diff before you commit it).
"""
import os
import re
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(__file__))
import test_wire as TW  # noqa: E402

SIM_DIR = os.environ.get("PNOU_SIM_DIR", os.path.join(TW.ROOT, "build", "host", "sim"))
GOLDEN = os.path.join(TW.ROOT, "tests", "sim", "golden")


def setUpModule():
    if not os.path.isdir(SIM_DIR):
        raise unittest.SkipTest("build the simulation first: cmake --build build/host")
    TW.setUpModule()


def tearDownModule():
    TW.tearDownModule()


class Sim(unittest.TestCase):
    def run_cap(self, cap):
        exe = os.path.join(SIM_DIR, cap + "_sim")
        self.assertTrue(os.path.exists(exe), exe)
        bridge = TW.Bridge()
        try:
            with tempfile.TemporaryDirectory() as host0:
                with open(os.path.join(host0, "pnou_test.cfg"), "w") as f:
                    f.write("peer=127.0.0.1\nbase=%d\nutility=0\n" % TW.Peer.base)
                env = dict(os.environ, PNOU_SIM_PORT=str(bridge.port), PNOU_SIM_HOST0=host0)
                r = subprocess.run([exe], env=env, capture_output=True, text=True, timeout=90)
                path = os.path.join(host0, "__testoutput.txt")
                out = ""
                if os.path.exists(path):
                    with open(path) as f:
                        out = f.read()
                self.assertTrue(os.path.exists(os.path.join(host0, "__testfinish.txt")), "no __testfinish.txt\n" + r.stderr)
        finally:
            bridge.stop()
        fails = [l for l in out.splitlines() if l.startswith("[FAIL]")]
        self.assertEqual(fails, [], out)
        self.assertRegex(out, r"\[DONE\] \d+ checks, 0 failed")
        golden = os.path.join(GOLDEN, cap + ".txt")
        if os.environ.get("PNOU_SIM_UPDATE"):
            os.makedirs(GOLDEN, exist_ok=True)
            with open(golden, "w") as f:
                f.write(out)
        self.assertTrue(os.path.exists(golden), "no golden file: run with PNOU_SIM_UPDATE=1")
        with open(golden) as f:
            self.assertEqual(out.splitlines(), f.read().splitlines())
        return out

    def test_cap_pure(self):
        out = self.run_cap("cap_pure")
        self.assertIn('aton("1.2.3") = 1 1.2.0.3', out)  # 4.4BSD forms (PPSSPP InetParseAton)

    def test_cap_apctl(self):
        out = self.run_cap("cap_apctl")
        events = re.findall(r"event (\d) -> (\d), event (\d), error", out)
        self.assertEqual(events, [("0", "2", "0"), ("2", "3", "3"), ("3", "4", "4")])  # TEST-42

    def test_cap_tcp(self):
        out = self.run_cap("cap_tcp")
        self.assertIn("connect = -1 errno 111", out)
        self.assertIn("recv = -1 errno 11, time in 230..400 ms = 1", out)  # TEST-23


if __name__ == "__main__":
    unittest.main()
