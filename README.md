# psp-nou

Online play for a Sony PSP through its USB cable, with no Wi-Fi.

PSP games expect the PSP's own WLAN, which on a PSP-1000 is 802.11b with old security that many
routers no longer accept. psp-nou makes the game think Wi-Fi is connected, sends its network calls
over USB, and has a computer make the real connections.

**It works, on one setup so far.** On 2026-11-28, SOCOM: U.S. Navy SEALs Fireteam Bravo 2 went online
from a real PSP-1001 (6.60 PRO custom firmware) through a Linux host, using a fan-run revival server.
Treat it as an early prototype: see [Status](#status).

## This project is vibe coded

The code, the tests and the documents here were written by an AI assistant (Claude Code). A human
directs it, owns the hardware and tests on a real PSP. Every commit so far is co-authored by Claude.

- Tests and design documents help, but they are not an expert review. Parts of this are kernel code
  for the PSP: a fault can freeze it, or stop it from booting until you disable the plugin.
- Back up your memory stick first. On PRO, hold R at power-on for the recovery menu, which can turn
  plugins off. Holding L at power-on keeps out the dev agent (but not the shim).
- The host makes connections on behalf of whatever game runs on the PSP, on your network.
- The design documents are the AI's working notes. Some are behind the code.

## How it works

psp-nou is a proxy for socket calls, not for network packets. The PSP never runs a TCP/IP stack.

```
 PSP                                          Computer
 +------------------------------------+       +------------------------------+
 | Game (unmodified)                  |       | psp-nou-host                 |
 |   sceNetInet, sceNetApctl,         |       |   real sockets, DNS lookups  |
 |   sceNetResolver calls             |       |   PSP <-> host translation   |
 |        |                           |       |        |                     |
 | usbnet.prx       (user module)     |       |        v                     |
 |        |                           |       |   Internet / LAN             |
 | usbnet_link.prx  (kernel) ---------+--USB--+                              |
 |                                    |       +------------------------------+
 | usbnet_shim.prx  (kernel plugin):  |
 |   gets the modules above loaded    |
 +------------------------------------+
```

1. **The shim** (`usbnet_shim.prx`) is a custom firmware plugin that loads with the game. It reports
   the WLAN switch as on and replaces the "choose a network" dialog with one that just succeeds.
   When the game loads Sony's network modules, the shim loads psp-nou's instead.
2. **The network module** (`usbnet.prx`) exports the libraries the game imports, with the same
   function IDs as the firmware. It holds almost no state: it packs each call into a message.
3. **The link** (`usbnet_link.prx`) is the kernel side. It sends the message over USB and makes the
   calling game thread wait for the reply.
4. **The host bridge** (`psp-nou-host`) keeps the socket table and all blocking and timeouts. It
   translates PSP values (constants, errno, addresses), makes the call on a real socket, and sends
   back the result and a PSP errno.

For example, `sceNetInetRecv()` becomes a `RECV` message. The host holds it until data arrives, then
replies, and the game's thread continues with its data. If USB is lost, waiting calls are meant to end
with an error. In one informal test, pulling the cable in a game gave "connection lost" at once.

There are three ways to carry the messages. The shim's link uses the first one it finds:

| Link    | What carries it                                              | Use |
|---------|--------------------------------------------------------------|-----|
| PSPLINK | A PSPLINK async channel                                      | Development |
| agent   | `pnou_agent.prx`, a resident dev plugin, with `pnou-agentd`   | Development, and the game test above |
| native  | psp-nou's own USB device                                     | Intended for normal use |

Translation rules come largely from [PPSSPP](https://www.ppsspp.org/), and the USB driver follows
PSPLINK's. The full design is in [docs/](docs/README.md); start with
[docs/00-overview.md](docs/00-overview.md).

## Status

| Part | State |
|------|-------|
| TCP, UDP, resolver and connection calls | Work in tests; `sendmsg`, `recvmsg` and connection statistics are not done |
| One commercial game online | SOCOM FTB2, shim + agent link, 2026-11-28 |
| Native USB link | Test modules pass on a PSP. Not yet tried with a game |
| Speed, native link | About 6.2 MiB/s TCP receive, 1 ms for a small round trip (one PSP, in a VM) |
| Custom firmware | Only 6.60 PRO is tested. There is ARK-4 code, not tested |
| PSP models | Only a PSP-1001 is tested |
| Host | Linux only |
| Ad hoc play, PSN/XMB functions, modern TLS, IPv6 | Out of scope |

Known risks and open questions: [docs/70-open-items.md](docs/70-open-items.md).

## Roadmap

1. **Windows support for the host bridge (next).** It does not build on Windows today. The work:
   - Winsock in place of POSIX sockets, including error codes and non-blocking mode.
   - A replacement for the Linux event loop (`ppoll`, `eventfd`, pipes, signals).
   - Finding the local IP address and DNS without `/proc` and `/etc/resolv.conf`.
   - libusb with the WinUSB driver (Zadig), and Windows build instructions.
   - The same for `pnou-agentd`, if the agent link is wanted there.
2. A game over the native link, so no dev agent is needed.
3. More games, PSP models and custom firmwares.
4. Per-game DNS from PPSSPP's `infra-dns.json` (HOST-50).

## Build

**Host bridge** (Linux; a C++17 compiler, CMake 3.16+, and `libusb-1.0-0-dev` for USB):

```bash
cmake -S host -B build/host
```

```bash
cmake --build build/host -j
```

**PSP modules** (the pspdev toolchain in `PATH`, and the PPSSPP source in `../ppsspp` if you
regenerate the function ID tables):

```bash
make -C psp stage
```

`make -C psp stage CTL=0` leaves out the restart-from-the-host commands. Modules go to `build/psp/`.

**USB access without root:**

```bash
sudo cp tools/udev/60-psp-nou.rules /etc/udev/rules.d/
```

```bash
sudo udevadm control --reload
```

## Use it with a game

These are the steps of the setup that worked, on 6.60 PRO with the dev agent.

1. Put the memory stick in the computer. Check, then install the agent (add `--card <path>` if needed):

   ```bash
   python3 tools/agent_install.py --dry-run
   ```

   ```bash
   python3 tools/agent_install.py
   ```

2. Copy `usbnet_shim.prx`, `usbnet_link.prx`, `usbnet.prx` and `usbnet_stub.prx` from `build/psp/` to
   `seplugins/psp-nou/` on the card.
3. Add this line to `seplugins/game.txt`, after the agent's line:

   ```
   ms0:/seplugins/psp-nou/usbnet_shim.prx 1
   ```

   The shim then loads in **every** game. Change the `1` to `0`, or put `enable=0` in
   `seplugins/psp-nou.ini`, to turn it off.
4. Put the card in the PSP, restart it, and connect USB. Start the agent's host side:

   ```bash
   ./build/host/pnou-agentd --link usb --root build --base 10100
   ```

5. In a second terminal, start the bridge. `--dns` is only for a server that needs its own DNS, such
   as a revival server:

   ```bash
   ./build/host/psp-nou-host --link tcp:127.0.0.1:10105 --dns <dns-server-ip>
   ```

6. Start the game and go online.

With no agent on the PSP, the link should pick native mode, with
`./build/host/psp-nou-host --link usb` on the host. That has not been tried in a game.

Ports 10100 and up are on 127.0.0.1, but any program on your computer can use them to control the PSP.

## Tests

Unit tests:

```bash
./build/host/pnou_unit_tests
```

Wire tests and the host simulation of the PSP modules. They need no PSP:

```bash
python3 -m unittest discover -s tests/wire -v
```

USB link tests with a fake PSP (`dummy_hcd`, needs passwordless sudo):

```bash
python3 -m unittest discover -s tests/usb -v
```

Tests on a real PSP use `tools/harness/pnou_harness.py`. See
[docs/65-dev-harness.md](docs/65-dev-harness.md) and [docs/66-dev-agent.md](docs/66-dev-agent.md).

## License

psp-nou is free software under the GNU General Public License, version 3 or (at your option) any later
version ([LICENSE](LICENSE)). It comes with no warranty. The host bridge contains PPSSPP code (GPL 2.0 or
later) and the PSP kernel modules use the PRO CFW headers (GPL 3.0 or later): see
[THIRD_PARTY.md](THIRD_PARTY.md).

Copyright (C) 2026 psp-nou contributors.

Not affiliated with Sony, PPSSPP, PRO CFW or any game server.
