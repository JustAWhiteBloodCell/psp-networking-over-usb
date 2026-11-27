#!/usr/bin/env python3
"""pnou-ctl: send a restart command to the PSP through the bridge control port (DOC-40 8.1).

Start the bridge with --ctl-port (default here 10010). Then:
  pnou_ctl.py status
  pnou_ctl.py exit-vsh
  pnou_ctl.py loadexec ms0:/PSP/GAME/PSPLINK/EBOOT.PBP
  pnou_ctl.py cold-reset

The B-k build sets which commands the PSP accepts (make CTL=0 removes all; DOC-10 section 10).
Exit status: 0 ok, 1 the bridge or the PSP refused, 2 no bridge.
"""
import argparse
import socket
import sys

DEFAULT_PORT = 10010


def ctl(line, port=DEFAULT_PORT, timeout=5.0):
    """Sends one command. Returns the reply line ("ok ..." or "error ...")."""
    with socket.create_connection(("127.0.0.1", port), timeout=timeout) as s:
        s.sendall((line + "\n").encode())
        buf = b""
        while b"\n" not in buf:
            chunk = s.recv(512)
            if not chunk:
                break
            buf += chunk
    return buf.split(b"\n")[0].decode(errors="replace")


def status(port=DEFAULT_PORT):
    """Returns a dict: session (bool), id (str), ctl (list of op names)."""
    r = ctl("status", port)
    if not r.startswith("ok "):
        raise RuntimeError(r)
    kv = dict(f.split("=", 1) for f in r.split()[1:])
    ops = [] if kv.get("ctl") == "none" else kv.get("ctl", "").split(",")
    return {"session": kv.get("session") == "1", "id": kv.get("id"), "ctl": ops}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=DEFAULT_PORT)
    ap.add_argument("command", choices=["status", "exit-vsh", "loadexec", "cold-reset"])
    ap.add_argument("path", nargs="?")
    a = ap.parse_args()
    if a.command == "loadexec" and not a.path:
        ap.error("loadexec needs a path")
    try:
        r = ctl(a.command + (" " + a.path if a.path else ""), a.port)
    except OSError as e:
        print("error no bridge on 127.0.0.1:%d: %s" % (a.port, e))
        return 2
    print(r)
    return 0 if r.startswith("ok") else 1


if __name__ == "__main__":
    sys.exit(main())
