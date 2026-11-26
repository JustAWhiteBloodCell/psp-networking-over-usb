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

## License

The host bridge contains PPSSPP code (`host/third_party/ppsspp/`) and is GPL version 2 or later
(DEC-12).
