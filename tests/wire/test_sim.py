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
import time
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
        stable = lambda text: [l for l in text.splitlines() if not l.startswith("speed: ")]  # CAP-20 values
        with open(golden) as f:
            self.assertEqual(stable(out), stable(f.read()))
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


    def test_cap_speed(self):
        out = self.run_cap("cap_speed")
        self.assertIn("got 52428800 of 52428800 bytes, 0 bad", out)  # TEST-47


class ShimHook(unittest.TestCase):
    def test_own_hook_instructions(self):  # DEC-25: the hook of A on a CFW with no sctrlHENHijackFunction
        exe = os.path.join(SIM_DIR, "shim_hook_tests")
        self.assertTrue(os.path.exists(exe), exe)
        r = subprocess.run([exe], capture_output=True, text=True, timeout=10)
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertRegex(r.stdout, r"\[DONE\] \d+ checks, 0 failed")


class SimCtl(unittest.TestCase):
    """DOC-10 section 10 with the real B-k code (WIRE-90 to WIRE-95). The simulated restart functions
    write "sim: ctl ..." to stderr and exit with status 70 + op (tests/sim/psp_sim.c)."""

    def start(self, variant=""):
        exe = os.path.join(SIM_DIR, "idle%s_sim" % variant)
        self.assertTrue(os.path.exists(exe), exe)
        self.bridge = TW.Bridge(ctl=True)
        self.addCleanup(self.bridge.stop)
        self.host0 = tempfile.TemporaryDirectory()
        self.addCleanup(self.host0.cleanup)
        env = dict(os.environ, PNOU_SIM_PORT=str(self.bridge.port), PNOU_SIM_HOST0=self.host0.name)
        self.proc = subprocess.Popen([exe], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        self.addCleanup(self.stop_proc)
        self.ctl = TW.CtlClient(self.bridge.ctl_port)
        self.addCleanup(self.ctl.close)
        deadline = time.time() + 5
        while time.time() < deadline:
            st = self.ctl.cmd("status")
            if " session=1 " in st:
                return st
            time.sleep(0.05)
        self.fail("no session: " + st)

    def stop_proc(self):
        if self.proc.poll() is None:
            self.proc.kill()
        self.proc.communicate()

    def finish(self):
        try:
            _, err = self.proc.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            self.fail("the simulated PSP did not restart")
        return self.proc.returncode, err

    def test_full_build_ops(self):
        self.assertTrue(self.start().endswith("ctl=exit-vsh,loadexec,cold-reset"))

    def test_loadexec(self):
        self.start()
        self.assertEqual(self.ctl.cmd("loadexec ms0:/PSP/GAME/PSPLINK/EBOOT.PBP"), "ok")
        code, err = self.finish()
        self.assertEqual(code, 72, err)
        self.assertIn("sim: ctl loadexec ms0:/PSP/GAME/PSPLINK/EBOOT.PBP argp=ms0:/PSP/GAME/PSPLINK/EBOOT.PBP key=game", err)
        self.assertRegex(self.ctl.cmd("status"), r"session=0 ")  # BYE came (WIRE-93)

    def test_loadexec_bad_path(self):  # WIRE-94
        self.start()
        for path in ("host0:/x.PBP", "ms0:/PSP/GAME/X/EBOOT.ELF", "ms0:/" + "a" * 130 + ".PBP"):
            self.assertRegex(self.ctl.cmd("loadexec " + path), r"^error ", path)
        self.assertEqual(self.ctl.cmd("loadexec ef0:/PSP/GAME/X/eboot.pbp"), "ok")
        self.assertEqual(self.finish()[0], 72)

    def test_exit_vsh(self):
        self.start()
        self.assertEqual(self.ctl.cmd("exit-vsh"), "ok")
        code, err = self.finish()
        self.assertEqual(code, 71, err)
        self.assertIn("sim: ctl exit-vsh", err)

    def test_cold_reset(self):
        self.start()
        self.assertEqual(self.ctl.cmd("cold-reset"), "ok")
        code, err = self.finish()
        self.assertEqual(code, 73, err)

    def test_exit_only_build(self):  # PNOU_ENABLE_CTL_LOADEXEC=0, PNOU_ENABLE_CTL_COLD_RESET=0
        self.assertTrue(self.start("_exitonly").endswith("ctl=exit-vsh"))
        self.assertRegex(self.ctl.cmd("cold-reset"), r"^error the PSP build does not have cold-reset")
        self.assertEqual(self.ctl.cmd("exit-vsh"), "ok")
        self.assertEqual(self.finish()[0], 71)

    def test_no_ctl_build(self):  # PNOU_ENABLE_CTL=0 (make CTL=0)
        self.assertTrue(self.start("_noctl").endswith("ctl=none"))
        for cmd in ("exit-vsh", "cold-reset", "loadexec ms0:/PSP/GAME/X/EBOOT.PBP"):
            self.assertRegex(self.ctl.cmd(cmd), r"^error the PSP build does not have ")
        self.assertIsNone(self.proc.poll())


if __name__ == "__main__":
    unittest.main()
