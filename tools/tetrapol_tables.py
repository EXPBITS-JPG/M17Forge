#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 M17Forge contributors
"""TETRAPOL voice: the speech codec's tables, from the specification you download, into an image you build or download.

The decoder (core/tetrapol/tetrapol_voice.c) needs the gains, pulse gains and interpolation filter of PAS 0001-7
V1.0.3 (tables 5, 6 and 8). They are the TETRAPOL Forum's: they are not in this repository, nor in any image it
publishes, and a file this tool writes is for your own radio, not to pass on. Read the document's terms (its page 1):

    https://www.criticalcommunications.airbus.com/sites/g/files/jlcbta221/files/2024-10/17080916172323088_7v103.pdf

    tools/tetrapol_tables.py 17080916172323088_7v103.pdf -o tetrapol_tables.bin          the tables alone
    tools/tetrapol_tables.py 17080916172323088_7v103.pdf --image in.bin -o out.bin       an image with room, filled in

The layout is tetrapol_voice_tables_t's (core/tetrapol/tetrapol_voice.h).
"""
import argparse
import hashlib
import re
import struct
import sys
import zlib

KNOWN = {"241f3da25f7bc879602138fa7385aa3887785590c0aa7b98f72dc8a95d6e648a": "V1.0.3"}
MAGIC, VERSION, BODY = 0x4C505443, 1, 2 * (8 + 32 + 10)
STRING = rb"\(((?:\\.|[^\\()])*)\)"
OPS = re.compile(rb"\[((?:\((?:\\.|[^\\()])*\)|[^\]()])*)\]\s*TJ|" + STRING + rb"\s*Tj|\b(ET)\b")


class TablesError(Exception):
    pass


def lzw(data):
    """PDF's LZWDecode"""
    out, acc, bits, width, table, prev = bytearray(), 0, 0, 9, [], None
    for c in data:
        acc, bits = acc << 8 | c, bits + 8
        while bits >= width:
            bits -= width
            k, acc = acc >> bits, acc & ((1 << bits) - 1)
            if k == 256:
                table, width, prev = [bytes([i]) for i in range(256)] + [b"", b""], 9, None
                continue
            if k == 257:
                return bytes(out)
            if k > len(table) or (k == len(table) and prev is None):
                raise TablesError("damaged stream")
            e = table[k] if k < len(table) else prev + prev[:1]
            out += e
            if prev is not None:
                table.append(prev + e[:1])
            prev = e
            width = min(12, max(9, (len(table) + 1).bit_length()))
    return bytes(out)


def text(stream):
    """A page's text: a line a text block, its cells (far apart) by spaces"""
    out = []
    for m in OPS.finditer(stream):
        if m[1] is not None:
            for k in re.finditer(STRING + rb"|(-?[\d.]+)", m[1]):
                out.append(k[1].decode("latin1") if k[1] is not None else " " if float(k[2]) < -1000 else "")
        else:
            out.append(m[2].decode("latin1") if m[2] is not None else "\n")
    return "".join(out)


def pages(pdf):
    for m in re.finditer(rb"/Filter /LZWDecode\s*>>\s*stream\r?\n", pdf):
        end = pdf.find(b"endstream", m.end())
        try:
            yield text(lzw(pdf[m.end():end]))
        except TablesError:
            continue


def between(texts, start, end):
    for t in texts:
        j = t.find(end)
        i = t.rfind(start, 0, j) if j >= 0 else -1
        if i >= 0:
            return t[i:j]
    raise TablesError(f"{end!r} is not in the document")


def body_from(texts):
    third = re.findall(r"^(\d) (-?\d+) / 8192 -?\d+ / 8192", between(texts, "Table 3. ", "Table 5. "), re.M)
    gain = re.findall(r"^(\d)(?: \d\.\d{3})? (\d\.\d\d)\b(?!\d)", between(texts, "Table 5. ", "Table 6. "), re.M)
    pulse = {}
    for a, b, c, d in re.findall(r"^(\d+) (\d+) (\d+) (\d+)\b", between(texts, "Table 7. ", "Table 8. "), re.M):
        pulse[int(a)], pulse[int(c)] = int(b), int(d)
    if [int(i) for i, _ in third] != list(range(10)) or [int(i) for i, _ in gain] != list(range(8)) or \
            sorted(pulse) != list(range(32)):
        raise TablesError("the tables are not where they should be")
    return struct.pack("<40H10h", *(round(float(g) * 4096) for _, g in gain), *(pulse[i] for i in range(32)),
                       *(int(x) for _, x in third))


def pack(body):
    return struct.pack("<4I", MAGIC, VERSION, len(body), zlib.crc32(body)) + body


def from_document(data):
    if hashlib.sha256(data).hexdigest() not in KNOWN:
        raise TablesError("not the PAS 0001-7 document this tool knows (V1.0.3, 17080916172323088_7v103.pdf)")
    return pack(body_from(list(pages(data))))


def room(image):
    """Where an image keeps room for the tables: their header with an unset CRC and erased bytes, or tables already"""
    head, found = struct.pack("<3I", MAGIC, VERSION, BODY), []
    at = image.find(head)
    while at >= 0:
        body = image[at + 16:at + 16 + BODY]
        crc = struct.unpack_from("<I", image, at + 12)[0] if at + 16 <= len(image) else 0
        if at % 4 == 0 and len(body) == BODY and (body == b"\xff" * BODY or crc == zlib.crc32(body)):
            found.append(at)
        at = image.find(head, at + 1)
    if len(found) != 1:
        raise TablesError("the image has no room for TETRAPOL tables (CONFIG_APPS)" if not found else "more than one place")
    return found[0]


def merge(image, block):
    at = room(image)
    return image[:at] + block + image[at + len(block):]


def self_test():
    assert lzw(bytes([0x80, 0x0B, 0x60, 0x50, 0x22, 0x0C, 0x0C, 0x85, 0x01])) == b"-----A---B"  # the PDF reference's own
    page = "Table 3. x\n" + "".join(f"{i} {i * 100 - 300} / 8192 {i} / 8192\n" for i in range(10)) + "Table 5. y\n" + \
        "".join(f"{i} 0.{i}50 0.{i}5\n" for i in range(7)) + "7 1.25\nTable 6. z"
    last = "Table 7. x\n" + "".join(f"{i} {i * 3} {i + 16} {i * 7 + 48}\n" for i in range(16)) + "Table 8. y"
    body = body_from([page, last])
    v = struct.unpack("<40H10h", body)
    assert v[0] == 205 and v[7] == 5120 and v[8:11] == (0, 3, 6) and v[24] == 48 and v[40:42] == (-300, -200)
    assert text(b"BT [(1)5(2)-4702(304)-5012(2)5(8)-4250(5678)]TJ ET BT (a\\)) Tj ET") == "12 304 28 5678\na\\)\n"
    block, img = pack(body), b"\x11" * 400
    empty = struct.pack("<4I", MAGIC, VERSION, BODY, 0xFFFFFFFF) + b"\xff" * BODY
    out = merge(img + empty + b"\x22" * 100, block)
    assert out == img + block + b"\x22" * 100 and merge(out, block) == out
    for bad in (img, img + empty + empty, img + empty[:-1]):
        try:
            merge(bad, block)
        except TablesError:
            continue
        raise AssertionError("merged into an image without one place for them")
    try:
        from_document(b"%PDF-1.1")
    except TablesError:
        print("self test ok")
        return
    raise AssertionError("took an unknown document")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("document", nargs="?", help="17080916172323088_7v103.pdf (PAS 0001-7 V1.0.3)")
    ap.add_argument("--image", help="a built image to fill the tables into")
    ap.add_argument("-o", "--output")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        self_test()
        return 0
    if not a.document or not a.output:
        ap.error("needs the document and -o")
    try:
        with open(a.document, "rb") as f:
            block = from_document(f.read())
        if a.image:
            with open(a.image, "rb") as f:
                block = merge(f.read(), block)
        with open(a.output, "wb") as f:
            f.write(block)
    except (OSError, TablesError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    print(f"wrote {a.output}: {len(block)} bytes. The TETRAPOL Forum's tables: for your own radio, not to pass on")
    return 0


if __name__ == "__main__":
    sys.exit(main())
