# psp-nou

Network access for a Sony PSP through its USB cable. The PSP sends socket calls to a
host bridge, and the host does the calls on real sockets.

The design is in [docs/](docs/README.md). The status of each part is in
[docs/01-components.md](docs/01-components.md).

## Build the host bridge

Needs a C++17 compiler and CMake 3.16 or later.

```bash
cmake -S host -B build/host
```

```bash
cmake --build build/host -j
```

## Run the tests

Unit tests (L1):

```bash
./build/host/pnou_unit_tests
```

Wire tests (L2). They start the bridge and `tools/peer/pnou_peer.py` themselves:

```bash
python3 -m unittest discover -s tests/wire -v
```

Set `PNOU_HOST_BIN` to test another build of the bridge (for example a sanitizer build), and
`PNOU_KEEP_LOGS=1` to keep the bridge logs.

## Build the PSP modules

Needs the pspdev toolchain (`psp-gcc`, PSPSDK with the ARK-4 SDK headers) in `PATH`, and the
PPSSPP source next to this folder (`../ppsspp`) for the NID tables.

```bash
make -C psp stage
```

This builds `usbnet_link.prx` (kernel), `usbnet.prx` (user), `usbnet_shim.prx`, `usbnet_stub.prx`
and the test modules, and copies them to `build/` (served as `host0:/` by PSPLINK).

Check the NIDs against PSPSDK:

```bash
python3 tools/check_nids.py
```

## Run the PSP code with no PSP (host simulation)

`cmake --build build/host` also builds `build/host/sim/cap_*_sim`: the PSP modules and test modules
compiled for the host. `tests/wire/test_sim.py` runs them against the bridge (it is part of the wire
tests above).

## Run on a PSP

Start PSPLINK on the PSP and connect the USB cable. Then:

```bash
python3 tools/harness/pnou_harness.py run all
```

Add `--shim` to also test Component A, and `--dry-run` to see the commands first. See
[docs/65-dev-harness.md](docs/65-dev-harness.md).

## Run the bridge with PSPLINK

PSPLINK's `usbhostfs_pc` forwards async channel 5 to TCP port 10005 (DOC-65):

```bash
./build/host/psp-nou-host --link tcp:127.0.0.1:10005
```

## Run the bridge on the USB link (native mode)

```bash
./build/host/psp-nou-host --link usb
```

It needs libusb-1.0 at build time (`libusb-1.0-0-dev`). To run it without root, install the udev rule:

```bash
sudo cp tools/udev/60-psp-nou.rules /etc/udev/rules.d/
```

```bash
sudo udevadm control --reload
```

Test the USB link with no PSP (L2u: a fake PSP on `dummy_hcd`; needs sudo with no password):

```bash
python3 -m unittest discover -s tests/usb -v
```

The PSP side of native mode (`psp/link/backend_native.c`) has not run on a PSP yet.

## Restart the PSP from the host

Start the bridge with `--ctl-port 10010` (the harness does this). Then:

```bash
python3 tools/pnou_ctl.py loadexec ms0:/PSP/GAME/PSPLINK/EBOOT.PBP
```

The other commands are `status`, `exit-vsh` and `cold-reset`. Each one is in `usbnet_link.prx` only
if its define is 1 (`PNOU_ENABLE_CTL_EXIT_VSH`, `_LOADEXEC`, `_COLD_RESET`). Build with `make -C psp
CTL=0` for a release with no restart commands. See DOC-10 section 10.

## License

The host bridge contains PPSSPP code (`host/third_party/ppsspp/`) and is GPL version 2 or later
(DEC-12).
