# DOC-65: Development harness

## 1. Purpose

The harness gives a fast change-and-test loop on a real PSP. It also runs the
test suites of DOC-60 with one command.

Target: from a source change to a test result on the PSP in 15 s or less.
No power cycle and no memory stick removal must be necessary in normal work.

## 2. Simplifier: PSPLINK does the PSP side

PSPLINK (psplinkusb) already has the functions that the loop needs:

| Function                       | PSPLINK part                                              |
|--------------------------------|-----------------------------------------------------------|
| PSP reads host files           | usbhostfs: `host0:/` is a host folder.                    |
| Load, start, stop, unload      | pspsh: `ldstart`, `modstop`, `modunld`, `modstun`.        |
| Return to a clean state        | pspsh: `reset` (LoadExec of PSPLINK, no power cycle).     |
| Crash report                   | PSPLINK exception handler prints EPC, cause and registers.|
| Debugger                       | usbgdb on async channel 1 (port 10001).                   |
| Byte stream PSP to host        | Async channels 4 to 7, each on TCP port 10000 + channel.  |
| PSP stdout and stderr          | Async channels 2 and 3.                                   |

The pspdev toolchain on the development host has `usbhostfs_pc` and `pspsh`.
The pspautotests runner (`gentest.py`) uses the same tools.

Thus, psp-nou adds only these parts to the loop:

1. A second link backend in Component B that uses a PSPLINK async channel (section 3).
2. Clean module stop in Component A and Component B (section 5).
3. The orchestrator `pnou-harness` (section 6).
4. The peer server `pnou-peer` (DOC-60 section 4).
5. The PSP test library `pnoutest` (DOC-60 section 5).
6. The copy tool `pnou_cp.prx` for native mode only (section 7).

## 3. Link modes

| Mode    | PSP side (B1)                          | Host side (C1)                             | Use                               |
|---------|----------------------------------------|--------------------------------------------|-----------------------------------|
| PSPLINK | usbhostfs async channel 5              | `--link tcp:127.0.0.1:10005` to usbhostfs_pc | Daily work. All functional tests. |
| NATIVE  | psp-nou USB bus driver (DOC-30 3)      | libusb (DOC-40 4)                          | B1 and C1 tests. Speed tests. Release. |

PSPLINK and NATIVE cannot run at the same time. Both own the USB port (RISK-02).

| ID      | Requirement                                                                                                |
|---------|------------------------------------------------------------------------------------------------------------|
| DEV-01  | B1 must have two backends behind one interface: `open`, `send`, `on_receive`, `close`.                      |
| DEV-02  | B must select the backend from `link=` in `psp-nou.ini`. Values: `native` (default), `psplink`, `agent` (DEV-51). |
| DEV-03  | In PSPLINK mode, B must import `usbAsyncRegister`, `usbAsyncWrite`, `usbAsyncRead` from library USBHostFS. |
| DEV-04  | In PSPLINK mode, B must import USBHostFS as a weak import. B must load without PSPLINK in NATIVE mode.      |
| DEV-05  | In PSPLINK mode, B must use channel 5. Channel 4 is free for other tools.                                  |
| DEV-06  | In PSPLINK mode, B must use max_payload 4096 or less in HELLO.                                             |
| DEV-07  | In PSPLINK mode, B must send HELLO again each 1 s until a reply arrives.                                   |
| DEV-08  | C must accept `--link tcp:<host>:<port>` as a client connection (not only a server, as in TEST-01).        |
| DEV-09  | In PSPLINK mode, B must send PING each 1 s. 3 PINGs with no reply mean link loss (UNET-24).               |

Note on DEV-07: usbhostfs_pc drops channel data when no TCP client is connected.
Thus, the first HELLO can be lost.

Note on DEV-09: In PSPLINK mode, the USB link stays up when C stops. Thus, B
cannot see link loss from USB. The PING timer finds it.

Note: An async channel is a byte stream. A message is not one USB transfer in
this mode. The receiver must use the header `length` to find the message end
(WIRE-70).

## 4. Normal loop (PSPLINK mode)

### 4.1 One-time preparation

1. Install PSPLINK on the PSP. Start it.
2. Install the udev rule `share/psplinkusb/50-psplink.rules` on the host.
3. Make sure that Component A is not in the CFW plugin list. The harness loads A.

The harness writes the ini file in `build/psp-nou.ini`. A reads it as
`host0:/psp-nou.ini` from its start argument (SHIM-12). Thus, the PSPLINK loop
writes nothing to the PSP storage.

Table 4.1: ini values for PSPLINK mode.

| Key           | Value                     |
|---------------|---------------------------|
| link          | psplink                   |
| usbnet_path   | host0:/psp/usbnet.prx     |
| log           | stdout                    |


### 4.2 Each change

The PSP reads the modules from `host0:/` directly. Thus, no file transfer is
necessary. Do the procedure that follows (the harness does it with `pnou-harness run`):

1. Build the changed components. `make -C psp stage` copies them to `build/` (this is `host0:/`).
2. Stop and unload the test module: `modstun @pnou_test_<name>`.
3. Stop and unload B-u, then A, then B-k: `modstun @usbnet`, `modstun @usbnet_shim`, `modstun @usbnet_link`.
4. Restart Component C. Restart `pnou-peer` if it changed.
5. Load and start B-k: `ldstart host0:/psp/usbnet_link.prx link=psplink`.
6. Without `--shim`: load and start B-u: `ldstart host0:/psp/usbnet.prx`.
   With `--shim`: load and start A: `ldstart host0:/psp/usbnet_shim.prx config=host0:/psp-nou.ini`.
7. Load and start the test module: `ldstart host0:/tests/<capability>.prx`.
8. With `--shim`, the test module loads the network modules, and A redirects them to B-u.
9. Read the results (DOC-60 section 5). Compare them with the expected file.

| ID      | Requirement                                                                                        |
|---------|----------------------------------------------------------------------------------------------------|
| DEV-10  | The harness must unload the modules in this order: test module, B-u, A, B-k. Load them in the reverse order. |
| DEV-11  | If a step does not complete in its time limit, the harness must do `reset`. Then it must do the loop again from step 6. |
| DEV-12  | After 2 resets in sequence, the harness must stop. It must tell the operator to do a power cycle.  |
| DEV-13  | The harness must keep the pspsh shell output of each run. It must keep each exception report.       |
| DEV-14  | The harness must not need a reset when all modules stop correctly.                                 |

Caution: Do not unload a module while a loaded module imports its libraries.
The imports then point to free memory. DEV-10 prevents this. See Q-12.

## 5. Clean module stop

| ID      | Requirement                                                                                     |
|---------|-------------------------------------------------------------------------------------------------|
| DEV-20  | `module_stop` of A must restore each patched instruction. Then it must clear the caches.        |
| DEV-21  | `module_stop` of A must fail with an error if B is loaded. The harness then unloads B first.    |
| DEV-22  | `module_stop` of B must stop all B threads, close the link, and free all memory.               |
| DEV-23  | `module_stop` of B must complete all waiting slots with ENETDOWN before it stops the threads.   |
| DEV-24  | B in PSPLINK mode must unregister channel 5 in `module_stop`.                                   |
| DEV-25  | After stop and unload of A and B, the free kernel memory must be the same as before the load. The harness must check this with `meminfo` (Q-13). |

## 6. Orchestrator: pnou-harness

`pnou-harness` is a Python 3 program on the host. It uses `pspsh -e` for PSP
commands. It starts and stops the host processes.

| Command                                  | Function                                                           |
|------------------------------------------|--------------------------------------------------------------------|
| `pnou-harness up`                        | Start usbhostfs_pc (root `build/`, base port 10000) if it does not run.|
| `pnou-harness run <cap...> [options]`    | Do the loop in section 4.2 for each capability. Report the results.|
| `pnou-harness watch <cap...>`            | Do `run` again each time a source file changes.                    |
| `pnou-harness reset`                     | Do `pspsh -e reset`. Wait for the PSPLINK connection.              |
| `pnou-harness reset --ctl [OP]`          | Send CTL through the bridge control port (DEV-44, DEV-46). OP: `loadexec` (default), `exit-vsh`, `cold-reset`. `--wait psplink|session|none`. |
| `pnou-harness gen-expected <cap...>`     | Run with target `psp-wlan`. Write the expected files.              |
| `pnou-harness native <cap...>`           | Do the native loop in section 7.                                   |

Options for `run`:

| Option                                   | Default   | Description                                              |
|------------------------------------------|-----------|----------------------------------------------------------|
| `--target psp-nou\|psp-wlan\|ppsspp`      | psp-nou   | System under test (DOC-60 section 3).                    |
| `--timeout <s>`                          | 30        | Time limit for one test module.                          |
| `--junit <file>`                         | none      | Write a JUnit XML report for CI.                         |
| `--keep`                                 | off       | Do not unload the modules after the run (for gdb).       |
| `--shim`                                 | off       | Load Component A. The test module loads the network with sceUtilityLoadNetModule (CAP-02 to CAP-04). |
| `--no-build`                             | off       | Do not build before the run.                             |
| `--dry-run`                              | off       | Print the commands. Do not run them.                     |
| `--via psplink\|agent`                    | psplink   | PSP side: PSPLINK, or the dev agent (DOC-66, DEV-50). Also for `up` and `reset`. |

| ID      | Requirement                                                                                     |
|---------|-------------------------------------------------------------------------------------------------|
| DEV-30  | `run` must give exit code 0 only if all selected tests pass.                                    |
| DEV-31  | `run` must write one log folder for each run: shell output, C log, peer log, results.          |
| DEV-32  | `run --target ppsspp` must not need a PSP. It must use PPSSPPHeadless.                          |
| DEV-33  | `watch` must rebuild only the changed components. It must reload only from the lowest changed module up (section 4.2). |
| DEV-34  | The harness must use only usbhostfs base port 10000. pspautotests uses 3000. Both can be installed. |

Note on DEV-33: A change in C or in `pnou-peer` only needs a host restart and a
test module reload. A change in B needs steps 2 to 9.

## 7. Native loop

The native loop tests B1 (native backend) and C1 (libusb). PSPLINK cannot run
in this loop. Thus, the PSP must read the files from its storage `<root>`
(`ms0:` or `ef0:`, DOC-20 section 5). `--root` sets it. The default is `ms0:`.

Do the procedure that follows (the harness does it with `pnou-harness native`):

1. In PSPLINK mode, copy `build/psp/*.prx` to `<root>/seplugins/psp-nou/` with `pnou_cp.prx`.
2. Copy the test EBOOT to `<root>/PSP/GAME/PNOUTEST/`.
3. Copy an ini with `link=native` and `log=wire`.
4. Start the test EBOOT with `pspsh -e "modexec <root>/PSP/GAME/PNOUTEST/EBOOT.PBP"`.
5. PSPLINK stops. The CFW loads Component A from `game.txt` (DEV-43).
6. Component C (libusb mode) receives HELLO. It writes the LOG messages to the run log.
7. The test EBOOT runs all selected tests. It sends the results as LOG messages.
8. At the end, the test EBOOT starts PSPLINK again with LoadExec.
9. The harness waits for PSPLINK. It restores the PSPLINK-mode ini.

| ID      | Requirement                                                                                     |
|---------|-------------------------------------------------------------------------------------------------|
| DEV-40  | `pnou_cp.prx` must copy one file from a source path to a destination path. It must write only in `<root>/seplugins/psp-nou/`, `<root>/PSP/GAME/PNOUTEST/`, `<root>/PSP/GAME/PNOURUN/`, `<root>/seplugins/psp-nou.ini`, `<root>/seplugins/game.txt` (to add A, SHIM-02, without a card swap), and `.cso` or `.iso` files directly in `<root>/ISO/` (`pnou-harness iso-copy`). It writes `host0:/__cp_progress.txt` each 16 MiB. It writes `<dst>.new`, checks the size, then renames it. The result is in `host0:/__cp_result.txt`. |
| DEV-41  | The test EBOOT must read the PSPLINK EBOOT path from its own ini. It must start PSPLINK at the end. |
| DEV-42  | If no HELLO arrives in 20 s, the harness must stop. It must tell the operator to start PSPLINK by hand. |
| DEV-43  | For native loop tests, A can have a `game.txt` entry. On PRO, the entry applies to each game, not to the PNOUTEST EBOOT only. To stop A, set the entry to 0, or set `enable=0` in `psp-nou.ini` (SHIM-10). Changed 2026-11-28: the first text permitted PNOUTEST only (Q-14). |
| DEV-44  | In NATIVE mode, `pnou-harness reset` must send CTL LOADEXEC with the PSPLINK EBOOT path through the bridge control port (DOC-10 section 10). If the PSP does not accept LOADEXEC, it must send COLD_RESET. |
| DEV-45  | If a native step does not complete in its time limit, the harness must do DEV-44. DEV-12 applies. |
| DEV-46  | After CTL, the harness must wait for BYE (WIRE-93). Then it must wait for what comes back: PSPLINK (pspsh answers) after LOADEXEC of the PSPLINK EBOOT, a new HELLO after LOADEXEC of another EBOOT, nothing after EXIT_VSH or COLD_RESET (they end at the XMB). `--wait` changes this. |

Warning: The native loop writes to the PSP storage. Make a backup of the storage
before the first native run. DEV-40 limits the folders that the harness can change.

The native loop takes approximately 60 s. Use it when B1, C1 or the wire
transport changes. Use it also before a release.

## 8. Debug

| Case                                      | Procedure                                                           |
|-------------------------------------------|---------------------------------------------------------------------|
| Kernel exception                          | Read the exception report in the run log. Find EPC in the `.map` file. |
| Hang with no exception                    | Run with `--keep`. Connect `psp-gdb` to port 10001. Get the thread list. |
| Wrong reply data                          | Run C with `--log trace`. Each message is in the C log.             |
| Test passes on psp-wlan, fails on psp-nou | Compare the two result files line by line (DOC-60 section 3).       |
| PSPLINK does not connect after a reset    | Do a power cycle. Start PSPLINK.                                    |
