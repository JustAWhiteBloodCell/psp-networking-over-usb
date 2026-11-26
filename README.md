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

## Run the bridge with PSPLINK

PSPLINK's `usbhostfs_pc` forwards async channel 5 to TCP port 10005 (DOC-65):

```bash
./build/host/psp-nou-host --link tcp:127.0.0.1:10005
```

The PSP modules are not built yet.

## License

The host bridge contains PPSSPP code (`host/third_party/ppsspp/`) and is GPL version 2 or later
(DEC-12).
