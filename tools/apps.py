#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 M17Forge contributors
"""Tools kept in the radio's data flash (docs/spec/apps.md).

  apps.py pack --firmware fw.bin --objcopy OBJCOPY -o apps.bin ID:NAME:app.elf ...
  apps.py list apps.bin
  apps.py install apps.bin --port PORT      over the fast codeplug protocol; the radio runs the firmware of this build
"""
import argparse
import os
import struct
import subprocess
import sys
import tempfile
import zlib

MAGIC, VERSION, ALIGN = 0x4150374D, 1, 4096
HEAD = struct.Struct("<IHHIIIIII16s3I")		# core/apps/app_image.h, without head_crc
ROOM = 0x20000		# of the area's 0x70000: the rest is what the tools keep (core/apps/app_store.h)
AREA_OFFSET = 0xF80000 - 0x700000		# from the open-firmware image's start, what the protocol addresses


def symbols(elf):
    """Addresses from the ELF's symbol table"""
    d = open(elf, "rb").read()
    shoff, = struct.unpack_from("<I", d, 32)
    size, num = struct.unpack_from("<HH", d, 46)
    sec = [struct.unpack_from("<10I", d, shoff + i * size) for i in range(num)]
    out = {}
    for s in sec:
        if s[1] == 2:
            names = sec[s[6]][4]
            for o in range(s[4], s[4] + s[5], 16):
                n, v = struct.unpack_from("<II", d, o)
                out[d[names + n:d.index(b"\0", names + n)].decode()] = v
    return out


def pack(args):
    fw = zlib.crc32(open(args.firmware, "rb").read())
    out = b""
    for a in args.app:
        ident, name, elf = a.split(":", 2)
        with tempfile.TemporaryDirectory() as t:
            f = os.path.join(t, "app.bin")
            subprocess.run([args.objcopy, "-O", "binary", "-j", ".app", elf, f], check=True)
            code = open(f, "rb").read()
        code += b"\0" * (-len(code) % 4)
        s = symbols(elf)
        load, mem = s["__app_start_"], s["__app_end_"] - s["__app_start_"]
        h = HEAD.pack(MAGIC, VERSION, int(ident), fw, load, len(code), max(mem, len(code)), s["app_ops"], zlib.crc32(code),
                      name.encode()[:15], 0, 0, 0)
        out += h + struct.pack("<I", zlib.crc32(h)) + code
        out += b"\xff" * (-len(out) % ALIGN)
        print(f"app {name}: {len(code)} bytes stored, {mem} of RAM")
    if len(out) > ROOM:
        sys.exit("the apps do not fit their area")
    open(args.output, "wb").write(out)


def entries(d):
    o = 0
    while o + 64 <= len(d):
        h = HEAD.unpack_from(d, o)
        if h[0] != MAGIC or struct.unpack_from("<I", d, o + 60)[0] != zlib.crc32(d[o:o + 60]):
            break
        yield o, h
        o += (64 + h[5] + ALIGN - 1) & -ALIGN


def install(args):
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import cps_fast
    d = open(args.file, "rb").read()
    if not list(entries(d)):
        sys.exit("not an apps file")
    d += b"\xff" * ALIGN if len(d) % ALIGN == 0 else b"\xff" * (-len(d) % ALIGN)	# a blank block ends the list
    link = cps_fast.open_link(args.port)
    try:
        link.begin(cps_fast.MODE_DIRECT)
        # The first block last: until then the old list, or none, stands
        blocks = list(range(ALIGN, len(d), ALIGN)) + [0]
        for i in blocks:
            link.write_block(AREA_OFFSET + i, d[i:i + ALIGN])
        link.commit()
        for i in blocks:
            if link.read_block(AREA_OFFSET + i) != d[i:i + ALIGN]:
                sys.exit("block %d reads back wrong" % i)
    finally:
        link.close()
    print(f"{len(blocks)} blocks written and read back")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("pack")
    p.add_argument("--firmware", required=True)
    p.add_argument("--objcopy", required=True)
    p.add_argument("-o", "--output", required=True)
    p.add_argument("app", nargs="+")
    p = sub.add_parser("list")
    p.add_argument("file")
    p = sub.add_parser("install")
    p.add_argument("file")
    p.add_argument("--port")
    a = ap.parse_args()
    if a.cmd == "pack":
        pack(a)
    elif a.cmd == "install":
        install(a)
    else:
        for o, h in entries(open(a.file, "rb").read()):
            print(f"{o:#07x} id {h[2]} {h[9].rstrip(bytes(1)).decode()} {h[5]} bytes, {h[6]} RAM, firmware {h[3]:08x}")


if __name__ == "__main__":
    main()
