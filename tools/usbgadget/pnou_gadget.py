#!/usr/bin/env python3
"""pnou-gadget: a fake psp-nou USB device on this machine, for the USB link tests (DOC-60 L2u).

Linux only. Needs root (sudo): it loads dummy_hcd, libcomposite and usb_f_fs, and makes a configfs
gadget with one FunctionFS function that has the psp-nou descriptors (WIRE-01 to WIRE-04).

The gadget relays USB to a TCP port on 127.0.0.1. The PSP side of a test connects there with the
same stream protocol as the TCP test link (tests/wire/pnou_wire.py, or tests/sim with
PNOU_SIM_PORT). Rules:
  - The device is plugged in while a TCP client is connected, and unplugged when the client
    disconnects. Thus a TCP close is a USB detach for the host (HOST-12). The gadget stays bound
    to dummy_udc; "unplugged" is the host-side device with authorized=0 (its interface is removed,
    its transfers fail). Rebinding the UDC is not reliable with FunctionFS, and dummy_hcd ignores
    soft_connect.
  - Each message from TCP becomes one IN transfer (WIRE-05), with a zero-length packet if its
    length is a multiple of the packet size (WIRE-06).
  - Each OUT transfer goes to TCP as it is.

Usage:
  sudo python3 tools/usbgadget/pnou_gadget.py --port 19790 [--pid 01cb] [--owner UID]
Prints "ready <port>" on stdout when it listens. SIGTERM or Ctrl-C removes the gadget.
"""
import argparse
import glob
import os
import select
import signal
import socket
import struct
import subprocess
import sys
import threading
import time

CONFIGFS = "/sys/kernel/config/usb_gadget"
VID = 0x054C
HDR = struct.Struct("<IBBHII")
MAGIC = 0x554F4E50

# FunctionFS (include/uapi/linux/usb/functionfs.h)
DESC_MAGIC_V2 = 3
STRINGS_MAGIC = 2
HAS_FS_DESC, HAS_HS_DESC = 1, 2
EV_BIND, EV_UNBIND, EV_ENABLE, EV_DISABLE, EV_SETUP, EV_SUSPEND, EV_RESUME = range(7)
OPEN_EPS = set()  # endpoint fds, closed at teardown
EV_NAMES = ["BIND", "UNBIND", "ENABLE", "DISABLE", "SETUP", "SUSPEND", "RESUME"]


def log(msg):
    sys.stderr.write("[gadget] %s\n" % msg)
    sys.stderr.flush()


def write_file(path, value):
    with open(path, "w") as f:
        f.write(value)


def descriptors():
    def intf():  # WIRE-01: vendor class, 2 endpoints
        return struct.pack("<BBBBBBBBB", 9, 4, 0, 0, 2, 0xFF, 0x00, 0x00, 1)

    def ep(addr, mps):  # WIRE-02: bulk
        return struct.pack("<BBBBHB", 7, 5, addr, 2, mps, 0)

    fs = intf() + ep(0x81, 64) + ep(0x02, 64)
    hs = intf() + ep(0x81, 512) + ep(0x02, 512)
    body = struct.pack("<II", 3, 3) + fs + hs
    head = struct.pack("<III", DESC_MAGIC_V2, 12 + len(body), HAS_FS_DESC | HAS_HS_DESC)
    return head + body


def strings():
    s = struct.pack("<H", 0x0409) + b"psp-nou\0"
    return struct.pack("<IIII", STRINGS_MAGIC, 16 + len(s), 1, 1) + s


class Gadget:
    def __init__(self, pid, owner, name="pnou_test"):
        self.pid, self.owner, self.name = pid, owner, name
        self.g = os.path.join(CONFIGFS, name)
        self.mnt = "/run/pnou-ffs-" + name
        self.udc = None
        self.ep0 = None
        self.enabled = threading.Event()
        self.bound = False
        self.plugged = False
        self.host_dev = None
        self.lock = threading.Lock()

    # ---- setup and teardown ----
    def setup(self):
        for mod in ("dummy_hcd", "libcomposite", "usb_f_fs"):
            subprocess.run(["modprobe", mod], check=True)
        udcs = sorted(os.path.basename(p) for p in glob.glob("/sys/class/udc/dummy_udc.*"))
        if not udcs:
            raise SystemExit("no dummy_udc: dummy_hcd did not load")
        self.udc = udcs[0]
        if os.path.exists(self.g):
            self.teardown()
        os.makedirs(self.g)
        write_file(self.g + "/idVendor", "0x%04x" % VID)
        write_file(self.g + "/idProduct", "0x%04x" % self.pid)
        write_file(self.g + "/bcdUSB", "0x0200")
        os.makedirs(self.g + "/strings/0x409")
        write_file(self.g + "/strings/0x409/manufacturer", "psp-nou test")
        write_file(self.g + "/strings/0x409/product", "fake PSP (pnou-gadget)")
        write_file(self.g + "/strings/0x409/serialnumber", "PNOU0001")
        os.makedirs(self.g + "/configs/c.1/strings/0x409")
        write_file(self.g + "/configs/c.1/strings/0x409/configuration", "psp-nou")
        write_file(self.g + "/configs/c.1/MaxPower", "100")
        os.makedirs(self.g + "/functions/ffs.pnou")
        os.symlink(self.g + "/functions/ffs.pnou", self.g + "/configs/c.1/ffs.pnou")
        os.makedirs(self.mnt, exist_ok=True)
        subprocess.run(["mount", "-t", "functionfs", "pnou", self.mnt], check=True)
        self.ep0 = os.open(self.mnt + "/ep0", os.O_RDWR)
        os.write(self.ep0, descriptors())
        os.write(self.ep0, strings())
        threading.Thread(target=self.ep0_events, daemon=True).start()
        self.bind()
        log("gadget %s ready on %s (%04x:%04x)" % (self.name, self.udc, VID, self.pid))

    def teardown(self):
        if self.bound:
            try:
                write_file(self.g + "/UDC", "")
            except OSError:
                pass
            self.bound = False
        for fd in list(OPEN_EPS):
            try:
                os.close(fd)
            except OSError:
                pass
        OPEN_EPS.clear()
        if self.ep0 is not None:
            os.close(self.ep0)
            self.ep0 = None
        if os.path.ismount(self.mnt):
            subprocess.run(["umount", "-l", self.mnt])
        for p in (self.g + "/configs/c.1/ffs.pnou",):
            if os.path.islink(p):
                os.unlink(p)
        for d in ("/configs/c.1/strings/0x409", "/configs/c.1", "/functions/ffs.pnou", "/strings/0x409", ""):
            if os.path.isdir(self.g + d):
                os.rmdir(self.g + d)
        try:
            os.rmdir(self.mnt)
        except OSError:
            pass

    # ---- plug and unplug ----
    def bind(self):
        write_file(self.g + "/UDC", self.udc)
        self.bound = True
        self.host_dev = self.find_host_device()
        if not self.host_dev:
            raise SystemExit("the host does not see the gadget on %s" % self.udc)
        write_file(self.host_dev + "/authorized", "0")
        self.allow_host_access()

    def plug(self):
        with self.lock:
            if self.plugged:
                return
            write_file(self.host_dev + "/authorized", "1")
            self.plugged = True
        log("plugged in")

    def unplug(self):
        with self.lock:
            if not self.plugged:
                return
            self.enabled.clear()
            write_file(self.host_dev + "/authorized", "0")
            self.plugged = False
        log("unplugged")

    def find_host_device(self, timeout=3):
        deadline = time.time() + timeout
        while time.time() < deadline:
            for d in glob.glob("/sys/bus/usb/devices/*"):
                try:
                    with open(d + "/idVendor") as f:
                        v = int(f.read(), 16)
                    with open(d + "/idProduct") as f:
                        p = int(f.read(), 16)
                except (OSError, ValueError):
                    continue
                if (v, p) == (VID, self.pid):
                    return d
            time.sleep(0.05)
        return None

    def allow_host_access(self):
        """Gives the device node to --owner, so that psp-nou-host runs without root (HOST-03)."""
        if self.owner is None:
            return
        with open(self.host_dev + "/busnum") as f:
            bus = int(f.read())
        with open(self.host_dev + "/devnum") as f:
            dev = int(f.read())
        node = "/dev/bus/usb/%03d/%03d" % (bus, dev)
        os.chown(node, self.owner, -1)
        os.chmod(node, 0o600)
        log("device node %s for uid %d" % (node, self.owner))

    def ep0_events(self):
        while self.ep0 is not None:
            try:
                ev = os.read(self.ep0, 12)
            except OSError:
                return
            if len(ev) < 12:
                continue
            t = ev[8]
            if t == EV_ENABLE:
                self.enabled.set()
            elif t in (EV_DISABLE, EV_UNBIND):
                self.enabled.clear()
            elif t == EV_SETUP:
                # No class or vendor requests: stall them (read/write of 0 bytes in the wrong direction).
                req_type = ev[0]
                try:
                    if req_type & 0x80:
                        os.read(self.ep0, 0)
                    else:
                        os.write(self.ep0, b"")
                except OSError:
                    pass
            if t < len(EV_NAMES) and t != EV_SETUP:
                log("ep0 %s" % EV_NAMES[t])


class Relay:
    def __init__(self, gadget, port):
        self.g = gadget
        self.port = port
        self.client = None
        self.gen = 0  # one per client

    def serve(self):
        ls = socket.socket()
        ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        ls.bind(("127.0.0.1", self.port))
        ls.listen(1)
        print("ready %d" % ls.getsockname()[1], flush=True)
        while True:
            c, _ = ls.accept()
            c.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            self.gen += 1
            log("PSP side connected")
            self.client = c
            self.g.plug()
            gen = self.gen
            t_out = threading.Thread(target=self.usb_to_tcp, args=(c, gen), daemon=True)
            t_out.start()
            self.tcp_to_usb(c, gen)  # returns when the PSP side closes
            self.gen += 1  # Stops the threads of this client before the next plug.
            self.g.unplug()  # HOST-12: the host sees the device go away
            t_out.join(3)  # Its read ends with ESHUTDOWN at the unplug. It must not read for the next client.
            c.close()
            log("PSP side closed")

    def wait_enabled(self, gen):
        while self.gen == gen:
            if self.g.enabled.wait(0.2) and self.gen == gen:
                return True
        return False

    def tcp_to_usb(self, c, gen):
        buf = b""
        ep_in = None
        try:
            while True:
                chunk = c.recv(65536)
                if not chunk:
                    return
                buf += chunk
                while len(buf) >= HDR.size:
                    magic, _, _, _, _, length = HDR.unpack_from(buf, 0)
                    if magic != MAGIC:
                        buf = buf[1:]  # WIRE-70 on the stream side
                        continue
                    if len(buf) < HDR.size + length:
                        break
                    msg, buf = buf[:HDR.size + length], buf[HDR.size + length:]
                    while True:
                        if not self.wait_enabled(gen):
                            return
                        try:
                            if ep_in is None:
                                ep_in = os.open(self.g.mnt + "/ep1", os.O_RDWR)
                                OPEN_EPS.add(ep_in)
                            os.write(ep_in, msg)  # WIRE-05
                            if len(msg) % 512 == 0:
                                os.write(ep_in, b"")  # WIRE-06
                            break
                        except OSError as e:
                            log("IN write: %s" % e)
                            if ep_in is not None:
                                close_ep(ep_in)
                                ep_in = None
                            time.sleep(0.05)
        except OSError:
            return
        finally:
            if ep_in is not None:
                close_ep(ep_in)

    def usb_to_tcp(self, c, gen):
        ep_out = None
        while self.gen == gen:
            if not self.wait_enabled(gen):
                break
            try:
                if ep_out is None:
                    ep_out = os.open(self.g.mnt + "/ep2", os.O_RDWR)
                    OPEN_EPS.add(ep_out)
                data = os.read(ep_out, 65536 + 16)
            except OSError as e:
                if self.gen == gen and self.g.plugged:
                    log("OUT read: %s" % e)
                if ep_out is not None:
                    close_ep(ep_out)
                    ep_out = None
                time.sleep(0.05)
                continue
            if data:
                try:
                    c.sendall(data)
                except OSError:
                    break
        if ep_out is not None:
            close_ep(ep_out)


def close_ep(fd):
    OPEN_EPS.discard(fd)
    try:
        os.close(fd)
    except OSError:
        pass


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=19790)
    ap.add_argument("--pid", default="01cb")
    ap.add_argument("--owner", type=int, help="uid that gets the USB device node (default: SUDO_UID)")
    ap.add_argument("--name", default="pnou_test")
    a = ap.parse_args()
    if os.geteuid() != 0:
        raise SystemExit("pnou-gadget needs root: sudo python3 %s ..." % sys.argv[0])
    owner = a.owner if a.owner is not None else (int(os.environ["SUDO_UID"]) if "SUDO_UID" in os.environ else None)
    g = Gadget(int(a.pid, 16), owner, a.name)

    def stop(*_):
        g.teardown()
        log("gadget removed")
        os._exit(0)

    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    try:
        g.setup()
        Relay(g, a.port).serve()
    except BaseException:
        g.teardown()
        raise


if __name__ == "__main__":
    main()
