#!/usr/bin/env python3
"""pnou-harness: the development loop on a real PSP (component H, DOC-65).

PSPLINK does the PSP side: usbhostfs_pc serves build/ as host0:/, and pspsh loads and unloads
the modules. With --via agent, the dev agent does it (DOC-66): pnou-agentd serves build/, and its
command port takes the pspsh commands. The harness only orders the steps, starts the host
processes, and reads the results.

Commands:
  up                         start usbhostfs_pc (root build/, base port 10000) if it does not run
                             (--via agent: pnou-agentd, then wait for the agent in game mode)
  run CAP... [options]       DOC-65 section 4.2 for each capability, then report
  watch CAP...               run again each time a source file changes
  reset                      pspsh reset, then wait for PSPLINK
                             (--via agent: reset runner, then wait for a new agent session, DEV-52)
  reset --ctl [OP]           restart through the bridge control port (NATIVE mode, DEV-44).
                             OP: loadexec (default; --path, default PSPLINK_EBOOT), exit-vsh, cold-reset
  gen-expected CAP...        run on the psp-wlan target and write tests/expected/<cap>.expected
  run CAP... --native        the NATIVE loop through the agent (DOC-66 AGT-60): B-k with link=native
                             on its own USB device 054c:01cb, psp-nou-host --link usb
  agent-update               put build/psp/pnou_agent.prx on the memory stick through the running agent
                             (pnou_cp.prx, DEV-40), then reset runner: no card swap (DOC-66 phase 4)
  iso-copy FILE [--name N]   copy a .cso or .iso game to ms0:/ISO/ through the running agent (DEV-40)

CAP is a test module name (cap_tcp) or "all". Use --dry-run to print the pspsh commands only.
"""
import argparse
import glob
import os
import re
import shutil
import socket
import subprocess
import sys
import time
import xml.sax.saxutils

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BUILD = os.path.join(ROOT, "build")
EXPECTED = os.path.join(ROOT, "tests", "expected")
PSP_DIR = os.path.join(ROOT, "psp")
HOST_BIN = os.path.join(BUILD, "host", "psp-nou-host")
AGENTD_BIN = os.path.join(BUILD, "host", "pnou-agentd")
AGENT_PORT = int(os.environ.get("PNOU_AGENT_PORT", "10100"))  # pnou-agentd command port (AGT-51)
AGENTD_LINK = os.environ.get("PNOU_AGENTD_LINK", "usb")       # tests: tcp-listen:<port> (L2s)
PEER = os.path.join(ROOT, "tools", "peer", "pnou_peer.py")
BASE_PORT = 10000      # DEV-34
CHANNEL = 5            # DEV-05
PEER_BASE = 7000
STEP_TIMEOUT = 15      # seconds for one pspsh command
SOURCE_DIRS = ["psp", "host/src", "proto", "tools/peer"]
CTL_PORT = 10010       # bridge control port (DOC-40 8.1)
PSPLINK_EBOOT = "ms0:/PSP/GAME/PSPLINK/EBOOT.PBP"  # DEV-41

sys.path.insert(0, os.path.join(ROOT, "tools"))
import pnou_agent  # noqa: E402
import pnou_ctl  # noqa: E402

# DOC-65 4.2 and DEV-10: unload from the top, load from the bottom.
MODULE_ORDER = ["usbnet", "usbnet_shim", "usbnet_link"]  # B-u imports B-k; A loads B-u


class Fail(Exception):
    pass


def log(msg):
    sys.stderr.write("[harness] %s\n" % msg)
    sys.stderr.flush()


def lan_ip():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("192.0.2.1", 53))  # Selects a route only. Nothing is sent.
        return s.getsockname()[0]
    except OSError:
        return "127.0.0.1"
    finally:
        s.close()


def port_open(port, host="127.0.0.1"):
    try:
        socket.create_connection((host, port), timeout=0.5).close()
        return True
    except OSError:
        return False


class Psp:
    """PSP commands: pspsh through usbhostfs_pc (DEC-15), or the dev agent through pnou-agentd
    (DEV-50, DOC-66). Both give the pspsh text."""

    def __init__(self, dry_run, run_dir, via="psplink"):
        self.dry_run = dry_run
        self.via = via
        self.shell_log = open(os.path.join(run_dir, "pspsh.log"), "a") if run_dir else None  # DEV-13

    def sh(self, cmd, timeout=STEP_TIMEOUT, check=True):
        if self.dry_run:
            print(("agent %r" if self.via == "agent" else "pspsh -e %r") % cmd)
            return ""
        if self.via == "agent":
            try:
                # D has its own 10 s limit for each PSP request (AGT-33).
                out = pnou_agent.command(cmd, AGENT_PORT, max(timeout, 25))
            except OSError as e:
                raise Fail("pnou-agentd did not answer '%s': %s" % (cmd, e))
        else:
            try:
                r = subprocess.run(["pspsh", "-p", str(BASE_PORT), "-e", cmd], capture_output=True, text=True, timeout=timeout)
            except subprocess.TimeoutExpired:
                raise Fail("pspsh timed out: %s" % cmd)
            out = r.stdout + r.stderr
        if self.shell_log:
            self.shell_log.write("$ %s\n%s\n" % (cmd, out))
            self.shell_log.flush()
        if "Exception" in out:
            raise Fail("PSP exception during '%s' (see pspsh.log)" % cmd)  # DEV-13
        if check and re.search(r"(?i)failed|error", out):
            raise Fail("'%s' failed: %s" % (cmd, out.strip()[:300]))
        return out

    def unload(self, name):
        """Returns False when the module is loaded and does not unload (A, see load_stack)."""
        out = self.sh("modstun @%s" % name, check=False)
        return self.dry_run or "ERROR" not in out or "0x8002012E" in out  # 0x8002012E: not loaded

    def load(self, path, args=""):
        out = self.sh(("ldstart %s %s" % (path, args)).strip())
        if not self.dry_run and "UID" not in out:
            raise Fail("ldstart %s: %s" % (path, out.strip()[:300]))

    def reset(self):
        if self.via == "agent":
            return self.agent_reset()
        log("reset (DEV-11)")
        self.sh("reset", check=False, timeout=5)
        if self.dry_run:
            return
        time.sleep(3)
        self.wait_psplink()

    def agent_status(self):
        """The pnou-agentd status as a dict, or {} if it does not answer."""
        try:
            line = pnou_agent.command("status", AGENT_PORT, 5)
        except OSError:
            return {}
        return dict(w.split("=", 1) for w in line.split() if "=" in w)

    def agent_reset(self):
        """DEV-52: "reset runner", then wait for the new session in game mode."""
        log("reset runner (DEV-52)")
        if self.dry_run:
            print("agent 'reset runner'")
            return
        self.wait_agent(timeout=20)  # just after a boot, the A_HELLO can still be on its way
        out = self.sh("reset runner", check=False)
        if not out.startswith("OK"):
            raise Fail("agent reset: %s" % out.strip())
        deadline = time.time() + 5
        while time.time() < deadline and self.agent_status().get("session") == "1":
            time.sleep(0.2)  # WIRE-93: BYE, then the LoadExec
        self.wait_agent(game=True)

    def wait_agent(self, timeout=30, game=False):
        """Waits for an agent session (A_HELLO). game: also in game mode (AGT-43)."""
        log("waiting for the dev agent")
        deadline = time.time() + timeout
        while time.time() < deadline:
            st = self.agent_status()
            if st.get("session") == "1" and (not game or st.get("mode") == "game"):
                return st
            time.sleep(0.5)
        raise Fail("no dev agent session in %d s. Is pnou_agent.prx in the CFW plugin list, and "
                   "054c:%04x passed to this machine (DOC-66)?" % (timeout, pnou_agent_pid()))

    def wait_psplink(self, timeout=30):
        """Waits until PSPLINK answers pspsh again (after a reset or a LoadExec)."""
        log("waiting for PSPLINK")
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                if "UID" in self.sh("modlist", check=False, timeout=5):
                    return
            except Fail:
                pass
            time.sleep(1)
        raise Fail("PSPLINK did not come back after reset")


def ctl_reset(op, path, port=CTL_PORT, dry_run=False, wait=None):
    """DEV-44: restart through the bridge control port. LOADEXEC falls back to COLD_RESET.

    wait: what comes back after the restart.
      psplink  PSPLINK (pspsh answers). Default for "loadexec PSPLINK_EBOOT".
      session  a new HELLO from B-k. Default for loadexec of another EBOOT (a native test EBOOT).
      none     do not wait. Default for exit-vsh and cold-reset: they end at the XMB.
    """
    if wait is None:
        wait = ("psplink" if path == PSPLINK_EBOOT else "session") if op == "loadexec" else "none"
    line = op + (" " + path if op == "loadexec" else "")
    if dry_run:
        print("ctl %s (then wait: %s)" % (line, wait))
        return
    try:
        st = pnou_ctl.status(port)
    except (OSError, RuntimeError) as e:
        raise Fail("no bridge control port on %d: %s" % (port, e))
    if not st["session"]:
        raise Fail("no PSP session: CTL needs a running B-k. Do a power cycle (DEV-12)")
    if op == "loadexec" and op not in st["ctl"] and "cold-reset" in st["ctl"]:
        log("the PSP build has no loadexec: cold-reset (DEV-44)")
        op, line = "cold-reset", "cold-reset"
    log("ctl %s (DEV-44)" % line)
    r = pnou_ctl.ctl(line, port)
    if not r.startswith("ok") and op == "loadexec" and "cold-reset" in st["ctl"]:
        log("loadexec failed (%s): cold-reset (DEV-44)" % r)
        op, r = "cold-reset", pnou_ctl.ctl("cold-reset", port)
    if not r.startswith("ok"):
        raise Fail("ctl %s: %s" % (op, r))
    if op == "cold-reset" and wait == "psplink":
        wait = "none"  # A cold reset ends at the XMB (until a VSH plugin starts PSPLINK).

    # WIRE-93: B-k sends BYE before it restarts. Wait for it, so that the old PSPLINK does not answer.
    old = st["id"]
    deadline = time.time() + 5
    while time.time() < deadline:
        try:
            if not pnou_ctl.status(port)["session"]:
                break
        except (OSError, RuntimeError):
            break  # The bridge stopped with the link. That is also the end of the session.
        time.sleep(0.2)
    else:
        raise Fail("the PSP accepted ctl %s but the session did not end" % op)

    if wait == "psplink":
        time.sleep(2)  # LoadExec takes about 1 s before USB goes down.
        Psp(False, None).wait_psplink()
    elif wait == "session":
        deadline = time.time() + 30
        while time.time() < deadline:
            try:
                st = pnou_ctl.status(port)
                if st["session"] and st["id"] != old:
                    log("new session %s" % st["id"])
                    return
            except (OSError, RuntimeError):
                pass
            time.sleep(1)
        raise Fail("no new session 30 s after ctl %s (DEV-42)" % op)
    else:
        log("the PSP is at the XMB. Start PSPLINK by hand.")


def pnou_agent_pid():
    return 0x01CA  # PNOU_AGENT_PID, AGT-02


def ensure_agentd(dry_run, run_dir=None):
    """DEV-50: pnou-agentd serves build/ as host0:, as usbhostfs_pc does."""
    if dry_run:
        print("pnou-agentd --link %s --root %s --base %d" % (AGENTD_LINK, BUILD, AGENT_PORT))
        return
    if not port_open(AGENT_PORT):
        if not os.path.exists(AGENTD_BIN):
            raise Fail("no %s: build the host first" % AGENTD_BIN)
        log("starting pnou-agentd (root %s)" % BUILD)
        out = open(os.path.join(run_dir, "agentd.log"), "w") if run_dir else subprocess.DEVNULL
        subprocess.Popen([AGENTD_BIN, "--link", AGENTD_LINK, "--root", BUILD, "--base", str(AGENT_PORT)],
                         stdout=out, stderr=subprocess.STDOUT, start_new_session=True)
        for _ in range(50):
            if port_open(AGENT_PORT):
                break
            time.sleep(0.1)
        else:
            raise Fail("pnou-agentd did not start")
    psp = Psp(False, None, "agent")
    st = psp.wait_agent(timeout=20)
    if st.get("mode") != "game":
        # AGT-40: the test modules run in the runner EBOOT, not in the XMB.
        log("the agent runs in the XMB: starting the runner EBOOT")
        psp.agent_reset()


NATIVE_RUN_DIR = "ms0:/PSP/GAME/PNOURUN/"   # the test module, its cfg and its results (AGT-60)
NATIVE_MOD_DIR = "ms0:/seplugins/psp-nou/"  # B-k and B-u (DEV-40)


def pnou_cp(psp, src, dst, timeout=15, size=0):
    """One copy with pnou_cp.prx (DEV-40). Returns the byte count. With size, it shows progress."""
    result = os.path.join(BUILD, "__cp_result.txt")
    prog = os.path.join(BUILD, "__cp_progress.txt")
    if psp.dry_run:
        print("agent 'ldstart host0:/psp/pnou_cp.prx %s %s'" % (src, dst))
        return 0
    for f in (result, prog):
        if os.path.exists(f):
            os.unlink(f)
    psp.unload("pnou_cp")
    psp.load("host0:/psp/pnou_cp.prx", "%s %s" % (src, dst))
    start = time.time()
    deadline, shown = start + timeout, 0
    while not os.path.exists(result) and time.time() < deadline:
        time.sleep(0.1 if not size else 1)
        if size and os.path.exists(prog):
            try:
                done = int(open(prog).read().strip() or 0)
            except ValueError:
                continue
            if done > shown:
                shown = done
                log("%d of %d MiB, %.1f MiB/s" % (done >> 20, size >> 20, done / 1048576 / (time.time() - start)))
    time.sleep(0.1)
    text = open(result).read().strip() if os.path.exists(result) else "no result"
    psp.unload("pnou_cp")
    if not text.startswith("ok "):
        raise Fail("pnou_cp %s -> %s: %s" % (src, dst, text))
    return int(text.split()[1])


def run_native_cap(psp, cap, timeout, run_dir):
    """AGT-60: copy B-k, B-u, the test module and its cfg to the storage, then the agent gives USB to
    the run. B-k (link=native) connects to psp-nou-host --link usb. Returns the test output."""
    for src, dst in (("host0:/psp/usbnet_link.prx", NATIVE_MOD_DIR + "usbnet_link.prx"),
                     ("host0:/psp/usbnet.prx", NATIVE_MOD_DIR + "usbnet.prx"),
                     ("host0:/tests/%s.prx" % cap, NATIVE_RUN_DIR + cap + ".prx"),
                     ("host0:/pnou_test.cfg", NATIVE_RUN_DIR + "pnou_test.cfg")):
        pnou_cp(psp, src, dst)
    line = "native %d %s__testfinish.txt %susbnet_link.prx link=native | %susbnet.prx | %s%s.prx" % (
        timeout * 1000, NATIVE_RUN_DIR, NATIVE_MOD_DIR, NATIVE_MOD_DIR, NATIVE_RUN_DIR, cap)
    out = psp.sh(line)
    if psp.dry_run:
        return ""
    if not out.startswith("OK"):
        raise Fail("native: %s" % out.strip())
    log("%s: NATIVE run, the agent is away (up to %d s)" % (cap, timeout))
    deadline = time.time() + 5
    while time.time() < deadline and psp.agent_status().get("session") == "1":
        time.sleep(0.2)
    psp.wait_agent(timeout=timeout + 30, game=True)
    for name in ("__native.txt", "__testoutput.txt"):
        local = os.path.join(BUILD, "__native_" + name.strip("_"))
        if os.path.exists(local):
            os.unlink(local)
        try:
            pnou_cp(psp, NATIVE_RUN_DIR + name, "host0:/" + os.path.basename(local))
        except Fail as e:
            if name == "__native.txt":
                raise
            log("no test output: %s" % e)
    nlog = open(os.path.join(BUILD, "__native_native.txt")).read()
    if run_dir:
        open(os.path.join(run_dir, cap + ".native.txt"), "w").write(nlog)
    if "run finished 1" not in nlog:
        raise Fail("%s did not finish in the NATIVE run:\n%s" % (cap, nlog.strip()))
    path = os.path.join(BUILD, "__native_testoutput.txt")
    return open(path, encoding="utf-8", errors="backslashreplace").read() if os.path.exists(path) else ""


ISO_DIR = "ms0:/ISO/"  # the PRO ISO loader (DEV-40)


def iso_copy(path, name=None, dry_run=False):
    """Copies a .cso or .iso game to ms0:/ISO/ with pnou_cp.prx. The host0 server serves build/ only,
    so the file is hard-linked into build/iso/ (no second copy on the disk)."""
    if not os.path.isfile(path):
        raise Fail("no file %s" % path)
    name = name or os.path.basename(path)
    name = re.sub(r"[^A-Za-z0-9._()\-]+", "_", name)  # no spaces: the start argument splits on them
    if not name.lower().endswith((".cso", ".iso")):
        raise Fail("%s: only .cso and .iso files (DEV-40)" % name)
    if len(name) > 100:
        raise Fail("name too long, give --name")
    size = os.path.getsize(path)
    if size >= 1 << 31:
        raise Fail("%s is 2 GiB or more: pnou_cp counts in a 32-bit int" % path)
    stage = os.path.join(BUILD, "iso")
    os.makedirs(stage, exist_ok=True)
    link = os.path.join(stage, name)
    if os.path.lexists(link):
        os.unlink(link)
    try:
        os.link(path, link)
    except OSError:
        shutil.copyfile(path, link)  # another file system
    psp = Psp(dry_run, None, "agent")
    if not dry_run:
        ensure_agentd(False)
    log("copy %s (%d MiB) to %s%s" % (path, size >> 20, ISO_DIR, name))
    start = time.time()
    try:
        n = pnou_cp(psp, "host0:/iso/" + name, ISO_DIR + name, timeout=120 + size // (128 * 1024), size=size)
    finally:
        os.unlink(link)
    if not dry_run:
        if n != size:
            raise Fail("copied %d of %d bytes" % (n, size))
        log("done: %d bytes in %.0f s" % (n, time.time() - start))


def agent_update(dry_run=False):
    """Copies the staged agent over its own file on the card with pnou_cp.prx, then starts it."""
    src = os.path.join(BUILD, "psp", "pnou_agent.prx")
    if not os.path.exists(src):
        raise Fail("no %s: make -C psp stage" % src)
    psp = Psp(dry_run, None, "agent")
    if dry_run:
        print("agent 'ldstart host0:/psp/pnou_cp.prx host0:/psp/pnou_agent.prx ms0:/seplugins/psp-nou/pnou_agent.prx'")
        print("agent 'reset runner'")
        return
    ensure_agentd(False)
    result = os.path.join(BUILD, "__cp_result.txt")
    if os.path.exists(result):
        os.unlink(result)
    psp.unload("pnou_cp")
    psp.load("host0:/psp/pnou_cp.prx", "host0:/psp/pnou_agent.prx ms0:/seplugins/psp-nou/pnou_agent.prx")
    deadline = time.time() + 15
    while not os.path.exists(result) and time.time() < deadline:
        time.sleep(0.2)
    time.sleep(0.2)
    text = open(result).read().strip() if os.path.exists(result) else "no result"
    psp.unload("pnou_cp")
    size = os.path.getsize(src)
    if text != "ok %d" % size:
        raise Fail("pnou_cp: %s (want ok %d)" % (text, size))
    log("copied %d bytes to ms0:/seplugins/psp-nou/pnou_agent.prx" % size)
    psp.agent_reset()
    log("the new agent runs")


def ensure_host_side(via, dry_run, run_dir=None):
    if via == "agent":
        ensure_agentd(dry_run, run_dir)
    else:
        ensure_usbhostfs(dry_run)


def ensure_usbhostfs(dry_run):
    if dry_run:
        print("usbhostfs_pc -b %d %s" % (BASE_PORT, BUILD))
        return
    if port_open(BASE_PORT):
        return
    os.makedirs(BUILD, exist_ok=True)
    log("starting usbhostfs_pc (root %s)" % BUILD)
    subprocess.Popen(["usbhostfs_pc", "-b", str(BASE_PORT), BUILD], stdout=subprocess.DEVNULL,
                     stderr=subprocess.DEVNULL, start_new_session=True)
    for _ in range(50):
        if port_open(BASE_PORT):
            return
        time.sleep(0.1)
    raise Fail("usbhostfs_pc did not start")


def build_all(dry_run):
    cmds = [["make", "-C", PSP_DIR, "stage"],
            ["cmake", "-S", os.path.join(ROOT, "host"), "-B", os.path.join(BUILD, "host")],
            ["cmake", "--build", os.path.join(BUILD, "host"), "-j"]]
    for c in cmds:
        if dry_run:
            print(" ".join(c))
            continue
        r = subprocess.run(c, capture_output=True, text=True)
        if r.returncode:
            raise Fail("build failed: %s\n%s" % (" ".join(c), (r.stdout + r.stderr)[-2000:]))


def all_caps():
    return sorted(os.path.basename(p) for p in glob.glob(os.path.join(PSP_DIR, "tests", "cap_*")))


def write_config(target, peer_ip, shim):
    utility = 1 if target == "psp-wlan" or shim else 0
    with open(os.path.join(BUILD, "pnou_test.cfg"), "w") as f:  # TEST-11
        f.write("peer=%s\nbase=%d\nutility=%d\n" % (peer_ip, PEER_BASE, utility))
    with open(os.path.join(BUILD, "psp-nou.ini"), "w") as f:  # DOC-65 table 4.1
        # With A, the utility module loads B-u into its own memory block, and that load refuses
        # host0: (0x80020146): B-u and the stub must be on the storage (load_stack copies them).
        usbnet = NATIVE_MOD_DIR + "usbnet.prx" if shim else "host0:/psp/usbnet.prx"
        f.write("link=psplink\nusbnet_path=%s\nlog=wire\n" % usbnet)


SHIM_ARGS = "config=host0:/psp-nou.ini"  # SHIM-12


def compare(cap, output):
    """Returns a list of difference lines (empty: same as the expected file)."""
    path = os.path.join(EXPECTED, cap + ".expected")
    lines = [l for l in output.splitlines() if not l.startswith("[DONE]")]
    fails = [l for l in lines if l.startswith("[FAIL]")]
    if not os.path.exists(path):
        return fails + ["(no expected file: run gen-expected on psp-wlan, TEST-06)"]
    expected = [l for l in open(path).read().splitlines() if not l.startswith("[DONE]")]
    permitted = []
    ppath = os.path.join(EXPECTED, cap + ".permitted")  # TEST-08
    if os.path.exists(ppath):
        permitted = [re.compile(l.strip()) for l in open(ppath) if l.strip() and not l.startswith("#")]
    keep = lambda l: not any(p.search(l) for p in permitted)
    a, b = [l for l in expected if keep(l)], [l for l in lines if keep(l)]
    diffs = fails[:]
    import difflib
    for d in difflib.unified_diff(a, b, "expected", "got", lineterm="", n=0):
        if not d.startswith(("---", "+++", "@@")):
            diffs.append(d)
    return diffs


class Host:
    """psp-nou-host and pnou-peer for one run (DEV-31 logs)."""

    def __init__(self, run_dir, peer_ip, target, dry_run, via="psplink", native=False):
        self.procs = []
        # Channel 5 of usbhostfs_pc (DEV-05), or of pnou-agentd (DEV-51, AGT-51), or NATIVE USB.
        chan_port = (AGENT_PORT if via == "agent" else BASE_PORT) + CHANNEL
        link = "usb" if native else "tcp:127.0.0.1:%d" % chan_port
        if dry_run:
            print("%s --bind %s --base %d" % (PEER, peer_ip, PEER_BASE))
            if target == "psp-nou":
                print("%s --link %s --log debug --ctl-port %d" % (HOST_BIN, link, CTL_PORT))
            return
        peer_log = open(os.path.join(run_dir, "peer.log"), "w")
        p = subprocess.Popen([sys.executable, PEER, "--bind", peer_ip, "--base", str(PEER_BASE)],
                             stdout=subprocess.PIPE, stderr=peer_log, text=True)
        if p.stdout.readline().strip() != "ready":
            raise Fail("pnou-peer did not start (see peer.log)")
        self.procs.append(p)
        if target == "psp-nou":
            host_log = open(os.path.join(run_dir, "host.log"), "w")
            self.procs.append(subprocess.Popen([HOST_BIN, "--link", link, "--log", "debug", "--ctl-port", str(CTL_PORT)],
                                               stdout=host_log, stderr=host_log))

    def stop(self):
        for p in self.procs:
            p.terminate()
            try:
                p.wait(3)
            except subprocess.TimeoutExpired:
                p.kill()


def run_cap(psp, cap, target, timeout, dry_run):
    finish = os.path.join(BUILD, "__testfinish.txt")
    out = os.path.join(BUILD, "__testoutput.txt")
    for f in (finish, out):
        if os.path.exists(f):
            os.unlink(f)
    psp.unload("pnou_test_" + cap[4:])
    psp.load("host0:/tests/%s.prx" % cap)
    if dry_run:
        return ""
    deadline = time.time() + timeout  # TEST-14
    while not os.path.exists(finish):
        if time.time() > deadline:
            raise Fail("%s did not finish in %d s" % (cap, timeout))
        time.sleep(0.2)
    time.sleep(0.1)
    text = open(out, encoding="utf-8", errors="backslashreplace").read() if os.path.exists(out) else ""
    psp.unload("pnou_test_" + cap[4:])  # TEST-13, DEV-10
    return text


def load_stack(psp, target, shim):
    stuck = False
    for m in MODULE_ORDER:
        stuck |= not psp.unload(m)  # DEV-10: from the top
    if stuck:
        # usbnet_shim (A) does not stop on the PSP (modstun 0x80020136), so a new A needs a reset.
        log("a module did not unload: reset")
        psp.reset()
    if target != "psp-nou":
        return
    psp.load("host0:/psp/usbnet_link.prx", "link=agent" if psp.via == "agent" else "link=psplink")  # DEV-51
    if shim:
        for name in ("usbnet.prx", "usbnet_stub.prx"):  # see write_config
            pnou_cp(psp, "host0:/psp/" + name, NATIVE_MOD_DIR + name)
        # Component A loads usbnet.prx when the test module loads the network (SHIM-06).
        psp.load("host0:/psp/usbnet_shim.prx", SHIM_ARGS)
    else:
        psp.load("host0:/psp/usbnet.prx")  # Build order step 8: no A


def cmd_run(args, gen_expected=False):
    caps = all_caps() if args.caps == ["all"] else args.caps
    target = "psp-wlan" if gen_expected else args.target
    if target == "ppsspp":
        if not shutil.which("PPSSPPHeadless"):
            raise Fail("PPSSPPHeadless is not in PATH (DEV-32)")
        return run_ppsspp(caps, args)
    if not args.no_build:
        build_all(args.dry_run)
    run_dir = None
    if not args.dry_run:
        run_dir = os.path.join(BUILD, "runs", time.strftime("%Y%m%d-%H%M%S"))  # DEV-31
        n = 1
        while os.path.exists(run_dir):  # 2 runs in the same second
            n += 1
            run_dir = os.path.join(BUILD, "runs", time.strftime("%Y%m%d-%H%M%S") + "-%d" % n)
        os.makedirs(run_dir)
    ensure_host_side(args.via, args.dry_run, run_dir)
    peer_ip = lan_ip()
    if not args.dry_run:
        write_config(target, peer_ip, args.shim)
    psp = Psp(args.dry_run, run_dir, args.via)
    native = getattr(args, "native", False)
    if native and (args.via != "agent" or target != "psp-nou"):
        raise Fail("--native needs --via agent and --target psp-nou (AGT-60)")
    host = Host(run_dir, peer_ip, target, args.dry_run, args.via, native)
    results = {}
    resets = 0
    try:
        if native:
            for cap in caps:
                t0 = time.time()
                text = run_native_cap(psp, cap, args.timeout, run_dir)
                if args.dry_run:
                    continue
                if run_dir:
                    open(os.path.join(run_dir, cap + ".txt"), "w").write(text)
                results[cap] = (compare(cap, text), time.time() - t0)
            return report(results, args, run_dir)
        load_stack(psp, target, args.shim)
        if target == "psp-nou" and not args.dry_run:
            time.sleep(1.5)  # HELLO (DEV-07)
        for cap in caps:
            t0 = time.time()
            try:
                text = run_cap(psp, cap, target, args.timeout, args.dry_run)
            except Fail as e:
                if resets >= 1:
                    raise Fail("%s; second reset needed: do a power cycle%s (DEV-12)" % (
                        e, "" if args.via == "agent" else " and start PSPLINK"))
                resets += 1
                log("%s: %s" % (cap, e))
                psp.reset()
                load_stack(psp, target, args.shim)
                text = run_cap(psp, cap, target, args.timeout, args.dry_run)
            if args.dry_run:
                continue
            resets = 0
            if run_dir:
                open(os.path.join(run_dir, cap + ".txt"), "w").write(text)
            if gen_expected:
                os.makedirs(EXPECTED, exist_ok=True)
                open(os.path.join(EXPECTED, cap + ".expected"), "w").write(text)
                log("wrote tests/expected/%s.expected. Examine it before you commit it (DOC-60 3)." % cap)
                results[cap] = ([], time.time() - t0)
            else:
                results[cap] = (compare(cap, text), time.time() - t0)
        if not args.keep:
            for m in MODULE_ORDER:
                psp.unload(m)
    finally:
        host.stop()
    return report(results, args, run_dir)


def run_ppsspp(caps, args):
    results = {}
    for cap in caps:
        prx = os.path.join(PSP_DIR, "tests", cap, cap + ".prx")
        t0 = time.time()
        r = subprocess.run(["PPSSPPHeadless", "--timeout=%d" % args.timeout, prx], capture_output=True, text=True)
        results[cap] = (compare(cap, r.stdout), time.time() - t0)
    return report(results, args, None)


def report(results, args, run_dir):
    failed = 0
    for cap, (diffs, secs) in results.items():
        ok = not diffs
        failed += 0 if ok else 1
        print("[%s] %s (%.1f s)" % ("PASS" if ok else "FAIL", cap, secs))
        for d in diffs[:40]:
            print("    " + d)
    if run_dir:
        print("logs: %s" % run_dir)
    if args.junit:
        with open(args.junit, "w") as f:
            f.write('<testsuite name="psp-nou" tests="%d" failures="%d">\n' % (len(results), failed))
            for cap, (diffs, secs) in results.items():
                f.write('  <testcase name="%s" time="%.1f">' % (cap, secs))
                if diffs:
                    f.write('<failure>%s</failure>' % xml.sax.saxutils.escape("\n".join(diffs)))
                f.write("</testcase>\n")
            f.write("</testsuite>\n")
    return 1 if failed else 0  # DEV-30


def cmd_watch(args):
    def snapshot():
        stamp = {}
        for d in SOURCE_DIRS:
            for dirpath, _, files in os.walk(os.path.join(ROOT, d)):
                for f in files:
                    if f.endswith((".c", ".h", ".cpp", ".py", ".exp", "Makefile", ".mak")):
                        p = os.path.join(dirpath, f)
                        stamp[p] = os.stat(p).st_mtime
        return stamp
    last = None
    while True:
        now = snapshot()
        if now != last:
            last = now
            try:
                cmd_run(args)
            except Fail as e:
                print("[FAIL] %s" % e)
            last = snapshot()
            log("waiting for changes")
        time.sleep(1)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    via_help = "psplink: PSPLINK (pspsh, usbhostfs_pc); agent: the dev agent (pnou-agentd, DOC-66)"
    p = sub.add_parser("up")
    p.add_argument("--via", choices=["psplink", "agent"], default="psplink", help=via_help)
    p = sub.add_parser("reset")
    p.add_argument("--via", choices=["psplink", "agent"], default="psplink", help=via_help)
    p.add_argument("--ctl", nargs="?", const="loadexec", choices=["loadexec", "exit-vsh", "cold-reset"],
                   help="restart through the bridge control port, not pspsh (DEV-44)")
    p.add_argument("--path", default=PSPLINK_EBOOT, help="EBOOT for --ctl loadexec")
    p.add_argument("--ctl-port", type=int, default=CTL_PORT)
    p.add_argument("--wait", choices=["psplink", "session", "none"],
                   help="what to wait for after --ctl (default: from the op; see ctl_reset)")
    p.add_argument("--dry-run", action="store_true")
    p = sub.add_parser("agent-update")
    p.add_argument("--dry-run", action="store_true")
    p = sub.add_parser("iso-copy")
    p.add_argument("file")
    p.add_argument("--name", help="name on the PSP (default: the file name, spaces as _)")
    p.add_argument("--dry-run", action="store_true")
    for name in ("run", "watch", "gen-expected"):
        p = sub.add_parser(name)
        p.add_argument("caps", nargs="+")
        p.add_argument("--target", choices=["psp-nou", "psp-wlan", "ppsspp"], default="psp-nou")
        p.add_argument("--timeout", type=int, default=30)
        p.add_argument("--junit")
        p.add_argument("--keep", action="store_true", help="do not unload the modules at the end (for gdb)")
        p.add_argument("--no-build", action="store_true")
        p.add_argument("--shim", action="store_true", help="load Component A; the network loads through sceUtilityLoadNetModule")
        p.add_argument("--dry-run", action="store_true", help="print the commands; do not run them")
        p.add_argument("--via", choices=["psplink", "agent"], default="psplink", help=via_help)  # DEV-50
        p.add_argument("--native", action="store_true", help="the NATIVE loop through the agent (AGT-60)")
    args = ap.parse_args()
    try:
        if args.cmd == "up":
            ensure_host_side(args.via, False)
            return 0
        if args.cmd == "reset":
            if args.ctl:
                ctl_reset(args.ctl, args.path, args.ctl_port, args.dry_run, args.wait)
            else:
                Psp(args.dry_run, None, args.via).reset()
            return 0
        if args.cmd == "iso-copy":
            return iso_copy(args.file, args.name, args.dry_run)
        if args.cmd == "agent-update":
            agent_update(args.dry_run)
            return 0
        if args.cmd == "watch":
            return cmd_watch(args)
        return cmd_run(args, gen_expected=(args.cmd == "gen-expected"))
    except Fail as e:
        print("[FAIL] %s" % e)
        return 2


if __name__ == "__main__":
    sys.exit(main())
