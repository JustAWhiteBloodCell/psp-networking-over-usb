#!/usr/bin/env python3
"""pnou-agent: send one command to the dev agent through pnou-agentd (DOC-66 section 9).

Start pnou-agentd (command port 10100 by default). Then, as pspsh -e:
  pnou_agent.py ldstart host0:/tests/cap_pure.prx
  pnou_agent.py modstun @pnou_test_pure
  pnou_agent.py modlist
  pnou_agent.py reset [runner|exit-vsh|cold-reset|loadexec <path>]
  pnou_agent.py status

The answer uses the pspsh text. Exit status: 0 ok, 1 an "ERROR:" answer, 2 no pnou-agentd.
"""
import argparse
import socket
import sys

DEFAULT_PORT = 10100
# D waits 10 s for the PSP (AGT-33), and ldstart can do two requests.
DEFAULT_TIMEOUT = 25.0


def command(line, port=DEFAULT_PORT, timeout=DEFAULT_TIMEOUT):
    """Sends one command line. Returns the answer text, without the "." line."""
    with socket.create_connection(("127.0.0.1", port), timeout=timeout) as s:
        s.sendall((line.strip() + "\n").encode())
        buf = b""
        while not (buf == b".\n" or buf.endswith(b"\n.\n")):
            chunk = s.recv(4096)
            if not chunk:
                break
            buf += chunk
    text = buf.decode(errors="replace")
    if text.endswith(".\n"):
        text = text[:-2]
    return text


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-p", "--port", type=int, default=DEFAULT_PORT)
    ap.add_argument("--timeout", type=float, default=DEFAULT_TIMEOUT)
    ap.add_argument("words", nargs="+")
    a = ap.parse_args()
    try:
        out = command(" ".join(a.words), a.port, a.timeout)
    except OSError as e:
        print("pnou-agent: no pnou-agentd on port %d: %s" % (a.port, e), file=sys.stderr)
        return 2
    sys.stdout.write(out)
    return 1 if out.startswith("ERROR") else 0


if __name__ == "__main__":
    sys.exit(main())
