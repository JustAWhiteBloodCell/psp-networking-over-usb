"""L2s: the dev agent (G, DOC-66) compiled for the host (tests/sim/agent_io_sim) against
pnou-agentd (D) on a TCP link. No PSP needed.

The C side checks the host0: driver through the normal sceIo* calls (AGT-11 to AGT-24).
"""
import os
import socket
import subprocess
import tempfile
import time
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
HOST_DIR = os.environ.get("PNOU_HOST_DIR", os.path.join(ROOT, "build", "host"))
AGENTD = os.path.join(HOST_DIR, "pnou-agentd")
SIM = os.path.join(HOST_DIR, "sim", "agent_io_sim")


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


class AgentSim(unittest.TestCase):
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
        self.log = open(os.path.join(self.tmp.name, "agentd.log"), "w+")
        self.agentd = None
        self.start_agentd()

    def start_agentd(self):
        self.agentd = subprocess.Popen(
            [AGENTD, "--link", "tcp-listen:%d" % self.port, "--root", self.root, "--log", "debug"],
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


if __name__ == "__main__":
    unittest.main()
