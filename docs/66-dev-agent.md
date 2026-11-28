# DOC-66: Dev agent

Status: PROTOTYPE. Phases 1 to 4 pass in the host simulation (L2s) and on a PSP-1001 with 6.60 PRO
(L3, 2026-11-27, section 12).

## 1. Purpose

The dev agent replaces PSPLINK in the development loop (DOC-65). It is a
resident PSP kernel module. The CFW loads it at boot. Thus, the operator does
not start PSPLINK by hand after each restart.

The agent gives the same functions to the loop as PSPLINK (DOC-65 section 2):

| Function                       | PSPLINK                         | Dev agent                                      |
|--------------------------------|---------------------------------|------------------------------------------------|
| PSP reads host files           | usbhostfs `host0:/`             | `host0:/` I/O driver (section 5)               |
| Load, start, stop, unload      | pspsh `ldstart`, `modstun`      | MOD messages (section 6)                       |
| Return to a clean state        | pspsh `reset`                   | RESET message (section 7)                      |
| Byte stream PSP to host        | async channels                  | CHAN messages (section 8). B-k uses channel 5. |
| PSP stdout                     | async channel 2                 | LOG messages                                   |
| Crash report                   | PSPLINK exception handler       | EXC message (phase 5)                          |
| Debugger                       | usbgdb                          | None. Use PSPLINK for gdb.                     |

PSPLINK stays available. The harness can use the agent or PSPLINK (DEV-50).

Note: DEC-15 rejected a dev agent in the psp-nou USB driver. The link then
stops when B reloads. The dev agent is a separate module. B-k does not own USB
in agent mode. Thus, the link stays up when B reloads (DEC-26).

## 2. Parts

| ID | Name            | Runs on    | Function                                                          |
|----|-----------------|------------|-------------------------------------------------------------------|
| G  | pnou_agent.prx  | PSP kernel | USB device, `host0:` driver, module commands, channels, reset.   |
| D  | pnou-agentd     | Host, C++  | USB host side. Serves a host folder as `host0:`. Command port. Channel ports. |
| G1 | runner EBOOT    | PSP user   | An empty game. It gives the test modules game mode (section 7).   |

The parts of the psp-nou host code that D uses again:

1. The message header and the stream split of DOC-10 (`wire.cpp`).
2. The USB link (`link_usb.cpp`) with the agent PID, and the TCP links for the simulation.

The PSP USB driver of G is the B1n driver (`backend_native.c`). G compiles it
with its own PID and driver name (AGT-02).

## 3. Boot and safety

| ID     | Requirement                                                                                      |
|--------|--------------------------------------------------------------------------------------------------|
| AGT-01 | G must be a kernel module. The CFW must load it from `seplugins/vsh.txt` and from `seplugins/game.txt` (PRO). |
| AGT-02 | G must use VID 0x054C and PID `PNOU_AGENT_PID` (0x01CA). The driver name must be `PnouAgentDriver`. |
| AGT-03 | If the L trigger is down at module start, G must not start. It must return an error from `module_start`. |
| AGT-04 | If the `host` I/O driver is already added (PSPLINK), G must not start.                          |
| AGT-05 | G must not write to the PSP storage. Writes to `host0:` go to the host folder.                    |
| AGT-06 | G must not stop the boot. `module_start` must return in 100 ms or less. G does its work in its own threads. |
| AGT-08 | A_UPDATE (development): G must copy `host0:/psp/pnou_agent.prx` over its own file `ms0:/seplugins/psp-nou/pnou_agent.prx` only. It must check the file (ELF or `~PSP`), write `.new`, check the size, then rename. This is the only write of G to the storage (AGT-05). The new G runs after the next LoadExec. `pnou-harness agent-update` uses `pnou_cp.prx` (DEV-40) for the same result with any agent version. |
| AGT-09 | A_DIAG (development): the rx thread of G must answer at once with its state as text: counters, the waiting call, the semaphores, the USB driver, the work thread and the channels. It must not wait for a lock other than the send lock. |
| AGT-07 | If the EBOOT of the game is PSPLINK (its path has `/PSPLINK/`, any case), G must not start. In a game, the CFW starts the plugins before the EBOOT modules: AGT-04 alone cannot see PSPLINK yet. |

Caution: A fault in a boot plugin can stop each boot. To recover, hold R at
power-on. The PRO recovery menu can disable plugins. AGT-03 is a second method.

Note on AGT-01: A LoadExec unloads all kernel plugins. `game.txt` loads G again
in the new game. Thus, the agent is present in the XMB and in each game.

## 4. Protocol

G and D use the message header of DOC-10 section 3 (magic, version 1, type,
flags, seq, length). The types are in the range 0x40 to 0x6F. PING (0x02),
BYE (0x03) and LOG (0x06) are the same as in DOC-10.

Both sides send requests. Each side gives seq values to its own requests. A
reply has bit 7 of the type set and the seq of its request.

| Type | Name        | Direction    | Reply | Request payload                               | Reply payload            |
|------|-------------|--------------|-------|-----------------------------------------------|--------------------------|
| 0x40 | A_HELLO     | PSP to host  | Yes   | `pnou_agent_hello`                            | `pnou_agent_hello_reply` |
| 0x41 | IO_OPEN     | PSP to host  | Yes   | u32 flags, u32 mode, path                     | ret = handle             |
| 0x42 | IO_CLOSE    | PSP to host  | Yes   | u32 handle                                    | ret                      |
| 0x43 | IO_READ     | PSP to host  | Yes   | u32 handle, u32 len                           | ret = count, data        |
| 0x44 | IO_WRITE    | PSP to host  | Yes   | u32 handle, data                              | ret = count              |
| 0x45 | IO_LSEEK    | PSP to host  | Yes   | u32 handle, u32 whence, s64 offset            | ret, s64 position        |
| 0x46 | IO_DOPEN    | PSP to host  | Yes   | path                                          | ret = handle             |
| 0x47 | IO_DREAD    | PSP to host  | Yes   | u32 handle                                    | ret (1 entry, 0 end), `pnou_agent_stat`, name |
| 0x48 | IO_DCLOSE   | PSP to host  | Yes   | u32 handle                                    | ret                      |
| 0x49 | IO_GETSTAT  | PSP to host  | Yes   | path                                          | ret, `pnou_agent_stat`   |
| 0x4A | IO_REMOVE   | PSP to host  | Yes   | path                                          | ret                      |
| 0x4B | IO_MKDIR    | PSP to host  | Yes   | u32 mode, path                                | ret                      |
| 0x4C | IO_RMDIR    | PSP to host  | Yes   | path                                          | ret                      |
| 0x4D | IO_RENAME   | PSP to host  | Yes   | old path, NUL, new path                       | ret                      |
| 0x50 | CHAN_DATA   | Both         | No    | u32 channel, data                             | -                        |
| 0x51 | CHAN_CREDIT | Both         | No    | u32 channel, u32 bytes                        | -                        |
| 0x58 | MOD_LDSTART | Host to PSP  | Yes   | `pnou_mod_ldstart`, then the start arguments  | `pnou_mod_reply`: ret = UID |
| 0x59 | MOD_STUN    | Host to PSP  | Yes   | u32 UID (0: use name), name[32]               | `pnou_mod_reply`: ret = unload result |
| 0x5A | MOD_LIST    | Host to PSP  | Yes   | none                                          | ret = count, {u32 UID, name[32]} each |
| 0x5B | A_RESET     | Host to PSP  | Yes   | `pnou_ctl_req` (DOC-10 section 10), op 0 = runner | ret                  |
| 0x5C | EXC         | PSP to host  | No    | exception report (phase 5)                    | -                        |

Each reply starts with s32 `ret`. A negative `ret` is a PSP error code. The I/O
error codes are `0x80010000 | errno`, with the PSP (newlib) errno numbers.

| ID     | Requirement                                                                                      |
|--------|--------------------------------------------------------------------------------------------------|
| AGT-10 | G must send A_HELLO each 1 s until a reply arrives. Then it must send PING each 1 s.             |
| AGT-11 | 3 PINGs with no reply mean link loss. All waiting I/O calls must then return 0x80010005 (EIO).  |
| AGT-12 | A path in the protocol is the part after `host0:`, with the leading `/`. It must have fewer than 256 bytes. |
| AGT-13 | D must translate host errno values to PSP errno values. ENAMETOOLONG is 91 and ENOTEMPTY is 90 on the PSP. |
| AGT-14 | The payload of IO_READ and IO_WRITE must not be more than `max_payload - 16`. G must split larger calls. |

## 5. host0: I/O driver

G adds the I/O driver `host` with `sceIoAddDrv`. The PSP then gives `host0:` to
it. Each driver function sends one IO request and waits for its reply.

| ID     | Requirement                                                                                      |
|--------|--------------------------------------------------------------------------------------------------|
| AGT-20 | G must implement IoOpen, IoClose, IoRead, IoWrite, IoLseek, IoDopen, IoDread, IoDclose, IoGetstat, IoRemove, IoMkdir, IoRmdir and IoRename. The other functions must return 0x80020323 (not supported). |
| AGT-21 | While no session is up, each driver function must return 0x80010005 (EIO) at once. It must not wait. |
| AGT-22 | One I/O call at a time must be on the link. A lock in G does this.                               |
| AGT-23 | D must give access only to files in its root folder (`--root`). It must refuse `..` and links out of the root with EACCES. |
| AGT-24 | D must close all open handles of a session when the session ends.                                |
| AGT-25 | The driver functions must not run in the G receive thread. The receive thread only gives replies to the waiting call. |

Note on AGT-25: MOD_LDSTART loads a module from `host0:`. The load calls the
driver. If the receive thread did the load, it could not receive the replies.
Thus, G does the host commands in a work thread.

## 6. Module commands

| ID     | Requirement                                                                                      |
|--------|--------------------------------------------------------------------------------------------------|
| AGT-30 | MOD_LDSTART must load the module with `sceKernelLoadModule` and start it with `sceKernelStartModule`, with the arguments of the request. |
| AGT-31 | MOD_STUN must stop the module, then unload it. A name selects the module when UID is 0.          |
| AGT-32 | G must do one host command at a time, in its work thread. A command that arrives while one runs gets EBUSY. D must queue the commands of all clients and send one at a time. |
| AGT-33 | D must wait 10 s or less for the reply to a command. Then it must tell the client that the command timed out. G has no time limit: a module start that does not return keeps the work thread. Then the harness does a reset (DEV-11). |
| AGT-34 | MOD_LDSTART must give the start arguments as PSPLINK does: the path, then each argument, each with a NUL. If the start fails, G must unload the module. |
| AGT-35 | G must make the work thread free before it sends the reply. The next command can arrive at once after the reply. |

## 7. Reset and game mode

The XMB has less user memory than a game. The network utility modules need game
mode (Q-15). Thus, the test modules run in the runner EBOOT, not in the XMB.

| ID     | Requirement                                                                                      |
|--------|--------------------------------------------------------------------------------------------------|
| AGT-40 | A_RESET op 0 must start the runner EBOOT with LoadExec. The path comes from the G start argument. Default: `ms0:/PSP/GAME/PNOURUN/EBOOT.PBP`. |
| AGT-41 | A_RESET ops 1 to 3 must do the CTL operations of DOC-10 section 10. WIRE-93 and WIRE-94 apply.   |
| AGT-42 | The runner EBOOT must do nothing. It must exit when the operator pushes HOME. It must keep its heap small (64 KiB): the test modules need the user memory. |
| AGT-43 | A_HELLO must tell if G runs in the XMB or in a game (`sceKernelInitKeyConfig`).                   |

## 8. Channels

A channel is a byte stream between a PSP module and a TCP port on the host. B-k
uses channel 5 for the psp-nou messages (backend `agent`, DEV-51).

| ID     | Requirement                                                                                      |
|--------|--------------------------------------------------------------------------------------------------|
| AGT-50 | G must export the library `PnouAgent` with `pnouAgentChanOpen`, `pnouAgentChanClose`, `pnouAgentChanRead` and `pnouAgentChanWrite`. |
| AGT-51 | D must forward channel N to TCP port `<base> + N` on 127.0.0.1. The default base is 10100.      |
| AGT-52 | Each side must send CHAN_DATA only within the credit of the other side. The start credit is the receive buffer size in A_HELLO. |
| AGT-53 | G must give channel data to the module in order, with no loss.                                   |
| AGT-54 | G must have a receive ring of 8 KiB for each open channel. Two channels can be open at one time (RISK-16). G gives credit back when the module reads, in steps of 2 KiB. |
| AGT-55 | D must give credit back to G when it has written the data to its TCP client. With no client, D must drop the data and give the credit back at once (as usbhostfs_pc). |
| AGT-56 | At each new session, G must empty the rings. Both sides must start the credit again from the A_HELLO values. |
| AGT-57 | D must accept one TCP client for each channel. A new client replaces the old one. |

## 9. Host command port and harness

D listens on 127.0.0.1 port `<base>`. Each command is one text line. Each answer
is text lines, then a line `.`. The commands and answers use the pspsh text, so
the harness can use the agent or PSPLINK with the same checks.

| Command                      | Answer (example)                                               |
|------------------------------|----------------------------------------------------------------|
| `ldstart <path> [args]`      | `Load/Start host0:/tests/cap_pure.prx UID: 0x0494841D Name: pnou_test_pure` |
| `modstun <uid or @name>`     | `Module Stop/Unload 0x00000000/0x0494841D Status 0x00000000`   |
| `modlist`                    | One line for each module: UID and name.                        |
| `reset [runner\|exit-vsh\|cold-reset\|loadexec <path>]` | `OK`, or `ERROR: <reason>`              |
| `native <ms> <finish> <path> [args] \| <path> [args] ...` | `OK` after the run, then the result text (`__native.txt`). G gives USB to B-k for one run (AGT-60). |
| `status`                     | `session=1 firmware=06060010 mode=game reset=runner,loadexec,exit-vsh,cold-reset handles=0` |

A failed command gives one line that starts with `ERROR:`. Examples: `ERROR: no session`,
`ERROR: Load/Start <path> failed: 0x80010002`, `ERROR: Invalid argument @name (0x8002012E)`.

`tools/pnou_agent.py` is the command client.

| ID     | Requirement                                                                                      |
|--------|--------------------------------------------------------------------------------------------------|
| DEV-50 | The harness must accept `--via psplink` (default) and `--via agent`. With `agent`, it must start D, not usbhostfs_pc, and use `tools/pnou_agent.py`, not pspsh. |
| DEV-51 | B-k must accept `link=agent`. Then it must use channel 5 of G (AGT-50). The rules of PSPLINK mode apply (DEV-06, DEV-07, DEV-09). |
| DEV-52 | In agent mode, `pnou-harness reset` must send `reset runner` and wait for a new A_HELLO.          |
| AGT-60 | On A_NATIVE, G must reply, send BYE and close its USB. Then it must load and start up to 4 modules in order, wait for the finish file or the time limit, stop and unload them in the reverse order, write `__native.txt` next to the finish file, and open its USB again. `pnou-harness run --via agent --native` uses it. |

## 10. Phases

| Phase | Content                                                                                  | Test                          |
|-------|------------------------------------------------------------------------------------------|-------------------------------|
| 1     | Protocol header. G: link, A_HELLO, PING, `host0:` driver. D: file server.                | L2s: G in the simulation, D over TCP. |
| 2     | MOD commands. Command port. `pnou_agent.py`. Harness `--via agent`.                      | L2s, then L3 from the XMB.    |
| 3     | Channels. B-k backend `agent`.                                                           | L2s with cap_tcp, then L3.    |
| 4     | Boot from `vsh.txt` and `game.txt`. AGT-03. Runner EBOOT. A_RESET.                       | L3: power cycle, reset loop.  |
| 5     | Exception report.                                                                        | L3 with a test fault module.  |

Each phase ends with a commit. Until phase 4 passes on the PSP, PSPLINK stays the default (DEV-50).

Phase 1 status (2026-11-27):

| Item | Status |
|------|--------|
| `proto/pnou_agent.h` | Done. Size checks in C, C++ and psp-gcc. |
| G: link, A_HELLO, PING, link loss, `host0:` driver (`psp/agent/`) | Done. Builds with psp-gcc: 9 KiB code, 97 KiB bss (RISK-16). |
| D: `pnou-agentd`, file server, root check (AGT-23) | Done. |
| L2s: 30 file checks and a link-loss test, also with ASan and UBSan | Pass. |
| L3 on a PSP | Not done. G cannot load under PSPLINK (AGT-04). It needs the boot entry of phase 4, or a manual `vsh.txt` line. |
| IoIoctl and IoDevctl | Not supported. G writes the first 16 calls to the host log. The module loader can need some. Find them in the first L3 run. |

Phase 2 status (2026-11-27):

| Item | Status |
|------|--------|
| G: work thread, MOD_LDSTART, MOD_STUN, MOD_LIST, A_RESET (`psp/agent/cmd.c`, `ctl.c` of B-k) | Done. 12.5 KiB code, 110 KiB bss. |
| D: command port, request time limit, command queue (`host/src/agent_commands.cpp`) | Done. |
| `tools/pnou_agent.py` | Done. |
| Harness `--via agent` (DEV-50, DEV-52) | Done for `up`, `reset`, and `run` or `gen-expected` with `--target psp-wlan`. `--target psp-nou` needs phase 3. |
| L2s: commands, errors, queue, reset, harness reset | Pass, also with ASan and UBSan. The sim loads fake modules (`tests/sim/sim_modules.c`) through `host0:`. |
| L3 on a PSP | Not done (see phase 1). |

Phase 3 status (2026-11-27):

| Item | Status |
|------|--------|
| G: channels and the `PnouAgent` library (`psp/agent/chan.c`, `exports.exp`) | Done. The NIDs are the SHA-1 NIDs (`psp/include/pnou_agent_lib.h`). 15 KiB code, 126 KiB bss. |
| B-k: backend `agent` (`psp/link/backend_agent.c`), `link=agent` | Done. Without `link=`, B-k takes PSPLINK, then the agent, then NATIVE. |
| D: channel ports `<base>` + 1 to 7 (`host/src/agent_channels.cpp`) | Done. |
| Harness `--via agent --target psp-nou` | Done: B-k loads with `link=agent`. psp-nou-host connects to port 10105. |
| L2s: cap_pure, cap_apctl and cap_tcp with B-k over the agent channel (`<cap>_agent_sim`) | Pass. Their output is the same as the PSPLINK-mode golden files. Also with ASan and UBSan. |
| L3 on a PSP | Not done (see phase 1). |

Note: The ASan runs found a lost SIGTERM in the main loop of D and of psp-nou-host (a signal between
the stop check and `poll`). Both now wait with `ppoll` and the stop signals blocked outside it.

Phase 4 status (2026-11-27):

| Item | Status |
|------|--------|
| AGT-03 (hold L), AGT-04, AGT-07 (not in the PSPLINK game) | Done. AGT-07 is tested in L2s. AGT-03 needs L3. |
| Runner EBOOT `psp/runner/` (G1), staged as `build/psp/PNOURUN/EBOOT.PBP` | Done. Not run on a PSP. |
| `tools/agent_install.py`: copies G and the runner, edits the PRO or ARK-4 plugin list | Done. 9 tests on fake cards (`tests/wire/test_agent_install.py`). |
| L3: the procedure of section 11 | Not done. |

## 11. First run on a PSP (L3)

Caution: The agent then starts at each boot. Hold L at power-on to keep it out once (AGT-03). Hold R
at power-on for the PRO recovery menu, which can disable all plugins.

1. Build and stage: `make -C psp stage`.
2. Put the memory stick in the host reader. Mount it.
3. Do `tools/agent_install.py --dry-run`. Examine the actions. Then do `tools/agent_install.py`.
4. Unmount the card. Put it in the PSP. Restart the PSP.
5. In the virtual machine, pass through USB device 054c:01ca (the agent). Keep 054c:01c9 for PSPLINK.
6. Do `tools/harness/pnou_harness.py up --via agent`. It must show the session, then start the runner.
7. Do `tools/harness/pnou_harness.py run cap_pure --via agent`. Compare with the PSPLINK result.
8. Read `agentd.log` in the run folder. Find the `host0: ioctl` and `devctl` lines (AGT-20).
9. Do `tools/harness/pnou_harness.py run cap_tcp --via agent` (B-k over the agent channel, DEV-51).
10. Start PSPLINK from the XMB. The agent must stay out (AGT-07): PSPLINK must work as before.

To remove the agent: `tools/agent_install.py --uninstall`.

## 12. L3 results (2026-11-27, PSP-1001, 6.60 PRO)

| Step of section 11 | Result |
|--------------------|--------|
| Install, boot | The agent starts in the XMB. USB device 054c:01ca, high speed. |
| `up --via agent` | Session in the XMB, LoadExec of the runner, new session in game mode after about 6 s. |
| `cap_pure`, `cap_tcp`, `cap_apctl` with `--via agent` | Pass. The output is the same as the golden files. cap_tcp 0.7 s. 5 runs of cap_tcp in sequence, no send errors. |
| `host0:` ioctls | The module loader sends 0x00208006, 0x00208081 and 0x00208082 for each load. G answers "not supported". The loads work. |
| PSPLINK from the agent (`reset loadexec`) | PSPLINK starts. The agent stays out (AGT-07). `exit` in PSPLINK goes to the XMB, and the agent starts again. |
| `agent-update` | The agent updates itself through `pnou_cp.prx`, with no card change. |

Faults found and fixed in this run:

1. B1n lost a received transfer when the completion came between two read() calls (UNET-19). Effect: lost channel data and lost commands under load.
2. B1n sent a zero-length packet, which the PSP refuses (UNET-17, WIRE-06). Effect: one failed send for each 64-multiple message.
3. D answered the PINGs of a G session from an earlier D. G then did not send A_HELLO. D now answers with BYE when it has no session.
4. Open: RISK-17 (the agent did not start once after a LoadExec).
5. Fixed after the run: D opened the device again in a tight loop while the PSP did a LoadExec (several hundred "IN transfer: error" lines). The USB link now waits before each new open (HOST-16). Two resets now give 18 log lines in all.

