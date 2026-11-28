"""L2s: the dev agent (G, DOC-66) compiled for the host (tests/sim/agent_io_sim) against
pnou-agentd (D) on a TCP link. No PSP needed.

The C side checks the host0: driver through the normal sceIo* calls (AGT-11 to AGT-24).
"""
import os
import re
import socket
import sys
import subprocess
import tempfile
import time
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.dirname(__file__))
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


def proc_state(pid):
    """Each thread: state, wait channel, syscall (for a process that does not stop)."""
    out = []
    try:
        for t in sorted(os.listdir("/proc/%d/task" % pid)):
            base = "/proc/%d/task/%s/" % (pid, t)
            def rd(n):
                try:
                    with open(base + n) as f:
                        return f.read().strip()
                except OSError as e:
                    return "?(%s)" % e.strerror
            st = [l for l in rd("status").splitlines() if l.startswith(("Name", "State"))]
            out.append("%s %s wchan=%s syscall=%s" % (t, " ".join(st), rd("wchan"), rd("syscall").split(" ")[0]))
    except OSError as e:
        out.append(str(e))
    return "\n".join(out)


def free_base(span=8):
    """A base port with base + 0 to base + span - 1 free (command port and channels)."""
    for _ in range(50):
        base = free_port()
        if base + span > 65535:
            continue
        socks = []
        try:
            for i in range(span):
                s = socket.socket()
                s.bind(("127.0.0.1", base + i))
                socks.append(s)
            return base
        except OSError:
            pass
        finally:
            for s in socks:
                s.close()
    raise RuntimeError("no free port block")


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
        self.cmd_port = free_base()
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
            try:
                self.agentd.wait(5)
            except subprocess.TimeoutExpired:
                state = proc_state(self.agentd.pid)
                self.agentd.kill()
                self.agentd.wait()
                self.agentd = None
                self.fail("pnou-agentd did not stop on SIGTERM\n" + state + "\n--- log ---\n" + self.agentd_log()[-3000:])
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
        self.ms0 = os.path.join(self.tmp.name, "ms0")  # the memory stick (AGT-08)
        os.makedirs(os.path.join(self.ms0, "seplugins", "psp-nou"), exist_ok=True)
        env = dict(os.environ, PNOU_AGENT_SIM_PORT=str(self.port), PNOU_SIM_MS0=self.ms0)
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

    def test_diag(self):
        """AGT-09: the state text."""
        self.serve()
        out = self.cmd("diag")
        self.assertRegex(out, r"rx msgs=\d+ bytes=\d+ bad=0 ")
        self.assertIn("call waiting=0", out)
        self.assertRegex(out, r"sema lock=1/0 tx=1/0 call=1/0 done=0/0")
        self.assertIn("work busy=0", out)
        self.assertIn("io lock=1/0", out)

    def test_agent_update(self):
        """AGT-08: the agent copies host0:/psp/pnou_agent.prx over its own file on ms0:."""
        self.serve()
        os.makedirs(os.path.join(self.root, "psp"))
        new = b"\x7fELF" + bytes(range(256)) * 100
        with open(os.path.join(self.root, "psp", "pnou_agent.prx"), "wb") as f:
            f.write(new)
        self_path = os.path.join(self.ms0, "seplugins", "psp-nou", "pnou_agent.prx")
        with open(self_path, "wb") as f:
            f.write(b"\x7fELF old")
        out = self.cmd("agent-update")
        self.assertTrue(out.startswith("OK %d bytes written" % len(new)), out)
        with open(self_path, "rb") as f:
            self.assertEqual(f.read(), new)
        self.assertFalse(os.path.exists(self_path + ".new"))
        with open(os.path.join(self.root, "psp", "pnou_agent.prx"), "wb") as f:
            f.write(b"not a module" * 10)
        self.assertTrue(self.cmd("agent-update").startswith("ERROR: agent-update: 0x80010016"))  # EINVAL
        with open(self_path, "rb") as f:
            self.assertEqual(f.read(), new)  # unchanged

    def native_files(self):
        run = os.path.join(self.ms0, "PSP", "GAME", "PNOURUN")
        os.makedirs(run, exist_ok=True)
        with open(os.path.join(self.ms0, "seplugins", "psp-nou", "fakelink.prx"), "w") as f:
            f.write("name=usbnet_link\nstatus=0\n")
        with open(os.path.join(run, "faketest.prx"), "w") as f:
            f.write("name=pnou_test_fake\nstatus=0\ntouch=ms0:/PSP/GAME/PNOURUN/__testfinish.txt\n")
        with open(os.path.join(run, "nofinish.prx"), "w") as f:
            f.write("name=pnou_test_slow\nstatus=0\n")
        return run

    def native_line(self, test, timeout_ms=5000):
        return ("native %d ms0:/PSP/GAME/PNOURUN/__testfinish.txt ms0:/seplugins/psp-nou/fakelink.prx link=native | "
                "ms0:/PSP/GAME/PNOURUN/%s.prx" % (timeout_ms, test))

    def wait_session(self, want, seconds=10):
        deadline = time.time() + seconds
        while time.time() < deadline:
            if ("session=1" in self.cmd("status")) == want:
                return True
            time.sleep(0.05)
        return False

    def test_native(self):
        """AGT-60: G gives up its link, runs the modules from ms0:, then comes back."""
        self.serve()
        run = self.native_files()
        self.assertEqual(self.cmd(self.native_line("faketest")), "OK the agent gives USB to the run, then comes back\n")
        self.assertTrue(self.wait_session(False), "the session did not end")
        self.assertTrue(self.wait_session(True), "the agent did not come back\n" + self.agentd_log())
        with open(os.path.join(run, "__native.txt")) as f:
            log = f.read()
        self.assertRegex(log, r"start ms0:/seplugins/psp-nou/fakelink.prx uid 0x[0-9A-F]{8} ret 0x[0-9A-F]{8} status 0x00000000")
        self.assertIn("run finished 1", log)
        self.assertEqual(len(re.findall(r"^stop uid", log, re.M)), 2, log)
        self.assertNotIn("pnou_test_fake", self.cmd("modlist"))  # DEV-10: all unloaded
        self.p.kill()
        _, out = self.sim_exit()
        self.assertIn("sim: module_start usbnet_link args=ms0:/seplugins/psp-nou/fakelink.prx|link=native", out)
        self.assertLess(out.index("module_stop pnou_test_fake"), out.index("module_stop usbnet_link"))  # reverse order

    def test_native_timeout_and_errors(self):
        self.serve()
        run = self.native_files()
        self.assertTrue(self.cmd(self.native_line("nofinish", 600)).startswith("OK"))
        self.assertTrue(self.wait_session(False))
        self.assertTrue(self.wait_session(True))
        with open(os.path.join(run, "__native.txt")) as f:
            self.assertIn("run finished 0", f.read())
        self.assertTrue(self.cmd(self.native_line("missing")).startswith("OK"))
        self.assertTrue(self.wait_session(False))
        self.assertTrue(self.wait_session(True))
        with open(os.path.join(run, "__native.txt")) as f:
            log = f.read()
        self.assertRegex(log, r"load ms0:/PSP/GAME/PNOURUN/missing.prx failed 0x8001")
        self.assertEqual(len(re.findall(r"^stop uid", log, re.M)), 1, log)  # the first module only
        self.assertTrue(self.cmd("native 100 x").startswith("ERROR: native <timeout"))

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

    def test_psp_nou_commands(self):
        """DEV-51: with --via agent, B-k loads with link=agent and the bridge uses port base + 5."""
        h = self.harness("run", "cap_tcp", "--via", "agent", "--no-build", "--dry-run")
        out, _ = h.communicate(timeout=30)
        self.assertEqual(h.returncode, 0, out)
        self.assertIn("agent 'ldstart host0:/psp/usbnet_link.prx link=agent'", out)
        self.assertIn("--link tcp:127.0.0.1:%d " % (self.cmd_port + 5), out)
        self.assertIn("agent 'ldstart host0:/tests/cap_tcp.prx'", out)

class AgentChannel(AgentBase):
    """AGT-51: channel N listens on base + N. The data path is in AgentStack."""

    def test_no_client_port_layout(self):
        p = self.sim("serve")
        try:
            self.assertEqual(p.stdout.readline().strip(), "serving")
            for ch in range(1, 8):
                socket.create_connection(("127.0.0.1", self.cmd_port + ch), 2).close()  # AGT-51
        finally:
            p.kill()
            p.communicate()


class AgentStack(AgentBase):
    """DEV-51: B-k with link=agent over channel 5, psp-nou-host on TCP port base + 5, and the cap
    test modules. The output must be the same as with PSPLINK mode (tests/sim/golden)."""

    def run_cap(self, cap):
        import test_wire as TW
        exe = os.path.join(HOST_DIR, "sim", cap + "_agent_sim")
        self.assertTrue(os.path.exists(exe), exe)
        TW.Peer.start()
        bridge = TW.Bridge(["--link", "tcp:127.0.0.1:%d" % (self.cmd_port + 5)])
        try:
            with open(os.path.join(self.root, "pnou_test.cfg"), "w") as f:
                f.write("peer=127.0.0.1\nbase=%d\nutility=0\n" % TW.Peer.base)
            env = dict(os.environ, PNOU_AGENT_SIM_PORT=str(self.port))
            r = subprocess.run([exe], env=env, capture_output=True, text=True, timeout=90)
            out_path = os.path.join(self.root, "__testoutput.txt")
            self.assertTrue(os.path.exists(os.path.join(self.root, "__testfinish.txt")),
                            "no __testfinish.txt\n" + r.stdout + r.stderr + "\n--- agentd ---\n" + self.agentd_log())
            with open(out_path) as f:
                out = f.read()
        finally:
            bridge.stop()
            TW.Peer.stop()
        with open(os.path.join(ROOT, "tests", "sim", "golden", cap + ".txt")) as f:
            self.assertEqual(out.splitlines(), f.read().splitlines(), out)
        return out

    def test_cap_pure(self):
        self.run_cap("cap_pure")

    def test_cap_apctl(self):
        self.run_cap("cap_apctl")

    def test_cap_tcp(self):
        out = self.run_cap("cap_tcp")
        self.assertIn("recv = -1 errno 11, time in 230..400 ms = 1", out)



class AgentBoot(AgentBase):
    """AGT-04, AGT-07: in the PSPLINK game, the agent does not start (it would take the USB port)."""

    def start(self, initfile):
        env = dict(os.environ, PNOU_AGENT_SIM_PORT=str(self.port), PNOU_SIM_INITFILE=initfile)
        return subprocess.Popen([SIM, "serve"], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

    def test_skip_in_psplink(self):
        p = self.start("ms0:/PSP/GAME/PspLink/EBOOT.PBP")
        out, _ = p.communicate(timeout=10)
        self.assertEqual(p.returncode, 1, out)  # module_start returned 1: not resident
        self.assertNotIn("serving", out)
        self.assertNotIn("session open", self.agentd_log())

    def test_start_in_runner(self):
        p = self.start("ms0:/PSP/GAME/PNOURUN/EBOOT.PBP")
        try:
            self.assertEqual(p.stdout.readline().strip(), "serving")
        finally:
            p.kill()
            p.communicate()


class AgentNids(unittest.TestCase):
    """AGT-50: the NIDs in pnou_agent_lib.h are the SHA-1 NIDs that psp-build-exports makes."""

    def test_nids(self):
        import hashlib
        import re
        with open(os.path.join(ROOT, "psp", "include", "pnou_agent_lib.h")) as f:
            found = re.findall(r"#define NID_(\w+)\s+0x([0-9A-Fa-f]{8})u", f.read())
        self.assertEqual(len(found), 4)
        for name, nid in found:
            want = int.from_bytes(hashlib.sha1(name.encode()).digest()[:4], "little")
            self.assertEqual(int(nid, 16), want, name)


if __name__ == "__main__":
    unittest.main()
