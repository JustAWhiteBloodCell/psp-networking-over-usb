#!/usr/bin/env python3
"""Compares the NIDs in the PSPSDK import stub libraries with the export table of usbnet.prx.

A game imports by NID. If PSPSDK (what homebrew links against) and PPSSPP (where the export table
comes from, DEC-11) disagree on a NID, that import is not resolved. Exit code 1 on a mismatch.

Usage: tools/check_nids.py [--sdk-lib DIR]
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
LIBS = {"sceNet": "libpspnet.a", "sceNetInet": "libpspnet_inet.a",
        "sceNetApctl": "libpspnet_apctl.a", "sceNetResolver": "libpspnet_resolver.a"}


def exports():
    out, lib = {}, None
    for line in open(os.path.join(ROOT, "psp", "usbnet", "exports.exp")):
        m = re.match(r"PSP_EXPORT_START\((\w+),", line)
        if m:
            lib = m.group(1)
        m = re.match(r"PSP_EXPORT_FUNC_NID\((\w+), 0x([0-9A-F]+)\)", line)
        if m:
            out.setdefault(lib, {})[m.group(1)] = int(m.group(2), 16)
    return out


def stub_nids(archive):
    """name -> NID from a PSPSDK stub archive (one object per function, NID in .rodata.sceNid)."""
    out = {}
    with tempfile.TemporaryDirectory() as d:
        subprocess.run(["psp-ar", "x", os.path.abspath(archive)], cwd=d, check=True)
        for obj in sorted(os.listdir(d)):
            path = os.path.join(d, obj)
            syms = subprocess.run(["psp-nm", path], capture_output=True, text=True).stdout
            names = [l.split()[-1] for l in syms.splitlines() if " T " in l]
            dump = subprocess.run(["psp-objdump", "-s", "-j", ".rodata.sceNid", path], capture_output=True, text=True).stdout
            words = []
            for l in dump.splitlines():
                m = re.match(r"\s*[0-9a-f]{4,}\s+((?:[0-9a-f]{8}\s?)+)", l)
                if m:
                    for w in m.group(1).split():
                        words.append(int.from_bytes(bytes.fromhex(w), "little"))
            if len(names) == 1 and len(words) == 1:
                out[names[0]] = words[0]
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sdk-lib", default=os.path.expanduser("~/pspdev/psp/sdk/lib"))
    args = ap.parse_args()
    exp = exports()
    bad = 0
    for lib, archive in LIBS.items():
        stubs = stub_nids(os.path.join(args.sdk_lib, archive))
        mine = exp.get(lib, {})
        same = missing = 0
        for name, nid in sorted(stubs.items()):
            if name not in mine:
                missing += 1
                continue
            if mine[name] != nid:
                print("MISMATCH %s %s: PSPSDK 0x%08X, usbnet 0x%08X" % (lib, name, nid, mine[name]))
                bad += 1
            else:
                same += 1
        print("%-15s %3d same, %d mismatched, %d in PSPSDK but not exported" % (lib, same, bad, missing))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
