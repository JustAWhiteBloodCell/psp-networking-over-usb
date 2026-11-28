"""L2s: the dev agent (G, DOC-66) compiled for the host (tests/sim/agent_io_sim) against
pnou-agentd (D) on a TCP link. No PSP needed.

The C side checks the host0: driver through the normal sceIo* calls (AGT-11 to AGT-24).
"""
import os
import socket
import sys
import subprocess
import tempfile
import time
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
HOST_DIR = os.environ.get("PNOU_HOST_DIR", os.path.join(ROOT, "build", "host"))
AGENTD = os.path.join(HOST_DIR, "pnou-agentd")
SIM = os.path.join(HOST_DIR, "sim", "agent_io_sim")
sys.path.insert(0, os.path.join(ROOT, "tools"))
import pnou_agent  # noqa: E402


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def setUpModule():
    for p in (AGENTD, SIM):
        if not os.path.exists(p):
            raise unittest.SkipTest("build first: cmake --build build/host (%s)" % p)


class AgentBase(unittest.TestCase):
    """A root folder with test files, and pnou-agentd on free ports."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = os.path.join(self.tmp.name, "root")
        os.makedirs(os.path.join(self.root, "out"))
        with open(os.path.join(self.root, "hello.txt"), "w") as f:
            f.write("hello agent\n")
        with open(os.path.join(self.root, "big.bin"), "wb") as f:
            f.write(bytes((i * 7) & 0xFF for i in range(100000)))
        outside = os.path.join(self.tmp.name, "outside")
        os.makedirs(outside)
        with open(os.path.join(outside, "passwd"), "w") as f:
            f.write("secret\n")
        os.symlink(outside, os.path.join(self.root, "link_out"))  # AGT-23
        self.port = free_port()
        self.cmd_port = free_port()
        self.log = open(os.path.join(self.tmp.name, "agentd.log"), "w+")
        self.agentd = None
        self.start_agentd()

    def start_agentd(self):
        self.agentd = subprocess.Popen(
            [AGENTD, "--link", "tcp-listen:%d" % self.port, "--root", self.root, "--base", str(self.cmd_port),
             "--log", "debug"],
            stdout=self.log, stderr=subprocess.STDOUT)
        for _ in range(100):
            try:
                socket.create_connection(("127.0.0.1", self.port), 0.1).close()
                break
            except OSError:
                time.sleep(0.02)
        # The probe connection above is the link: agentd sees it close and listens again.
        time.sleep(0.1)

    def stop_agentd(self):
        if self.agentd:
            self.agentd.terminate()
            self.agentd.wait(5)
            self.agentd = None

    def tearDown(self):
        self.stop_agentd()
        self.log.close()
        self.tmp.cleanup()

    def agentd_log(self):
        self.log.flush()
        self.log.seek(0)
        return self.log.read()

    def sim(self, *args):
        env = dict(os.environ, PNOU_AGENT_SIM_PORT=str(self.port))
        return subprocess.Popen([SIM] + list(args), env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)



class AgentFiles(AgentBase):
    """Section 5: the host0: driver (agent_io_main.c test_files and test_loss)."""

    def test_files(self):
        p = self.sim()
        out, _ = p.communicate(timeout=60)
        self.assertEqual(p.returncode, 0, out + "\n--- agentd ---\n" + self.agentd_log())
        self.assertIn("ok read split", out)
        self.assertIn("done 0 failed", out)
        log = self.agentd_log()
        self.assertIn("agent: session open", log)
        self.assertIn("PSP[agent] pnou_agent: session started", log)
        self.assertFalse(os.path.exists(os.path.join(self.root, "d1")))
        with open(os.path.join(self.tmp.name, "outside", "passwd")) as f:
            self.assertEqual(f.read(), "secret\n")

    def test_link_loss(self):
        p = self.sim("loss")
        lines = []
        deadline = time.time() + 10
        while time.time() < deadline:
            line = p.stdout.readline()
            if not line:
                break
            lines.append(line)
            if line.strip() == "ready":
                break
        self.assertIn("ready\n", lines, "".join(lines))
        self.stop_agentd()
        time.sleep(1.0)
        self.start_agentd()
        out, _ = p.communicate(timeout=30)
        out = "".join(lines) + out
        self.assertEqual(p.returncode, 0, out + "\n--- agentd ---\n" + self.agentd_log())
        self.assertIn("ok eio without session", out)
        self.assertIn("ok old handle closed", out)



class AgentCommands(AgentBase):
    """Section 6, 7 and 9: the command port, MOD_* and A_RESET, against sim_modules.c."""

    def setUp(self):
        super().setUp()
        os.makedirs(os.path.join(self.root, "tests"))
        self.module("fake.prx", "name=pnou_test_fake\nstatus=0\nstopstatus=0\n")
        self.module("bad.prx", "name=pnou_test_bad\nstatus=1\nstartret=0x80020321\n")
        self.p = None

    def module(self, name, text):
        with open(os.path.join(self.root, "tests", name), "w") as f:
            f.write(text)

    def serve(self, args=""):
        self.p = self.sim("serve", args)
        self.assertEqual(self.p.stdout.readline().strip(), "serving")
        for _ in range(100):
            if "session=1" in self.cmd("status"):
                return
            time.sleep(0.05)
        self.fail("no session: " + self.agentd_log())

    def cmd(self, line):
        return pnou_agent.command(line, self.cmd_port, 20)

    def sim_exit(self):
        out, _ = self.p.communicate(timeout=10)
        return self.p.returncode, out

    def tearDown(self):
        if self.p and self.p.poll() is None:
            self.p.kill()
            self.p.communicate()
        super().tearDown()

    def test_ldstart_modstun(self):
        self.serve()
        out = self.cmd("ldstart host0:/tests/fake.prx link=psplink x=1")
        self.assertRegex(out, r"^Load/Start host0:/tests/fake.prx UID: 0x[0-9A-F]{8} Name: pnou_test_fake\n$")
        self.assertIn("Name: pnou_test_fake", self.cmd("modlist"))
        self.assertRegex(self.cmd("modstun @pnou_test_fake"), r"^Module Stop/Unload 0x00000000/0x[0-9A-F]{8} Status 0x00000000\n$")
        self.assertTrue(self.cmd("modstun @pnou_test_fake").startswith("ERROR: Invalid argument @pnou_test_fake"))
        self.assertNotIn("pnou_test_fake", self.cmd("modlist"))
        self.p.kill()
        _, out = self.sim_exit()
        # AGT-30: the arguments as PSPLINK gives them: path NUL arg NUL ...
        self.assertIn("sim: module_start pnou_test_fake args=host0:/tests/fake.prx|link=psplink|x=1", out)
        self.assertIn("sim: module_stop pnou_test_fake", out)

    def test_errors(self):
        self.serve()
        self.assertEqual(self.cmd("ldstart host0:/tests/missing.prx"),
                         "ERROR: Load/Start host0:/tests/missing.prx failed: 0x80010002\n")
        out = self.cmd("ldstart host0:/tests/bad.prx")
        self.assertRegex(out, r"^ERROR: Load/Start host0:/tests/bad.prx UID: 0x[0-9A-F]{8} start failed: 0x80020321 status 0x00000001")
        self.assertNotIn("pnou_test_bad", self.cmd("modlist"))  # unloaded after the failed start
        self.assertTrue(self.cmd("modstun 0x1234").startswith("ERROR: Invalid argument 0x1234"))
        self.assertTrue(self.cmd("nonsense").startswith("ERROR: commands:"))
        self.assertTrue(self.cmd("reset loadexec ms0:/bad.txt").startswith("ERROR: reset loadexec: 0x80010016"))  # WIRE-94

    def test_queue(self):
        """AGT-32: commands from two clients run one at a time, each gets its own answer."""
        self.serve()
        socks = []
        for i in range(4):
            s = socket.create_connection(("127.0.0.1", self.cmd_port), 5)
            s.sendall(b"ldstart host0:/tests/fake.prx n=%d\n" % i)
            socks.append(s)
        answers = []
        for s in socks:
            buf = b""
            while not buf.endswith(b"\n.\n"):
                buf += s.recv(4096)
            answers.append(buf.decode())
            s.close()
        for a in answers:
            self.assertRegex(a, r"^Load/Start host0:/tests/fake.prx UID: 0x[0-9A-F]{8} Name: pnou_test_fake\n\.\n$")
        self.assertEqual(len(set(answers)), 4)  # 4 different UIDs

    def test_no_session(self):
        self.assertEqual(self.cmd("ldstart host0:/tests/fake.prx"), "ERROR: no session\n")
        self.assertIn("session=0", self.cmd("status"))

    def test_reset_runner(self):
        self.serve("runner=ms0:/PSP/GAME/MYRUN/EBOOT.PBP")
        self.assertEqual(self.cmd("reset"), "OK\n")
        code, out = self.sim_exit()
        self.assertEqual(code, 72, out)  # psp_sim: LOADEXEC
        self.assertIn("sim: ctl loadexec ms0:/PSP/GAME/MYRUN/EBOOT.PBP", out)
        time.sleep(0.2)
        self.assertIn("agent: session ended (BYE from PSP)", self.agentd_log())  # WIRE-93
        self.assertEqual(self.cmd("modlist"), "ERROR: no session\n")

    def test_reset_exit_vsh(self):
        self.serve()
        self.assertEqual(self.cmd("reset exit-vsh"), "OK\n")
        code, out = self.sim_exit()
        self.assertEqual(code, 71, out)


class HarnessVia(AgentBase):
    """DEV-50, DEV-52: pnou-harness --via agent against the simulated agent."""

    HARNESS = os.path.join(ROOT, "tools", "harness", "pnou_harness.py")

    def harness(self, *args, timeout=60):
        env = dict(os.environ, PNOU_AGENT_PORT=str(self.cmd_port))
        return subprocess.Popen([sys.executable, self.HARNESS] + list(args), env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

    def test_reset(self):
        p = self.sim("serve")
        self.assertEqual(p.stdout.readline().strip(), "serving")
        h = self.harness("reset", "--via", "agent")
        code, out = p.wait(15), p.stdout.read()
        p.stdout.close()
        self.assertEqual(code, 72, out)  # the LoadExec of the runner EBOOT
        self.assertIn("sim: ctl loadexec ms0:/PSP/GAME/PNOURUN/EBOOT.PBP", out)
        # The runner starts: the CFW loads the agent again (AGT-01). The harness sees the new session.
        p2 = self.sim("serve")
        try:
            hout, _ = h.communicate(timeout=40)
            self.assertEqual(h.returncode, 0, hout + "\n--- agentd ---\n" + self.agentd_log())
            self.assertIn("reset runner (DEV-52)", hout)
        finally:
            p2.kill()
            p2.communicate()

    def test_psp_nou_needs_phase3(self):
        p = self.sim("serve")
        try:
            self.assertEqual(p.stdout.readline().strip(), "serving")
            time.sleep(0.5)
            h = self.harness("run", "cap_pure", "--via", "agent", "--no-build")
            out, _ = h.communicate(timeout=40)
            self.assertNotEqual(h.returncode, 0)
            self.assertIn("needs the agent channels (DOC-66 phase 3)", out)
        finally:
            p.kill()
            p.communicate()


if __name__ == "__main__":
    unittest.main()
