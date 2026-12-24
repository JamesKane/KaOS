#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# golden.inc: the bytes of one flat message for each type (LLD-04.1 §3, §8 `flat.golden`), written
# from the design and not from libbe. `golden.py --check golden.inc` compares; without arguments it
# prints. The messages are those that golden.hpp builds, in its order.
import os
import struct
import sys


def fnv(name):
    h = 0x811C9DC5
    for b in name:
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


def pad(b):
    return b + bytes(-len(b) % 8)


def code(c):
    return int.from_bytes(c.encode(), "big")


# A field: name, type, fixed, items; capability types have FLAG 2. Items are bytes.
def message(what, fields, caps=0, specifier=0):
    names_off = 64 + 32 * len(fields)
    names = pad(b"".join(f[0].encode() + b"\0" for f in fields))
    data_off = names_off + len(names)
    entries, data, name_off = b"", b"", names_off
    for name, kind, fixed, items in fields:
        at = data_off + len(data)
        if fixed:
            body = b"".join(items)
        else:
            pairs, blob = b"", b""
            for i in items:
                pairs += struct.pack("<II", at + 8 * len(items) + len(blob), len(i))
                blob += pad(i)
            body = pairs + blob
        flags = (1 if fixed else 0) | (2 if kind in ("MSNG", "HNDL", "NREF", "RREF") else 0)
        n = name.encode()
        entries += struct.pack("<8I", code(kind), flags, name_off, len(n), len(items), at, len(body), fnv(n))
        name_off += len(n) + 1
        data += pad(body)
    total = data_off + len(data)
    head = struct.pack("<IHHIIIIIIIIHHIIIHHI", 0x4B4D5347, 1, 64, total, 0, code(what), len(fields), 64, names_off,
                       data_off, len(data), caps, specifier, 0, 0, 0, 0, 0, 0)
    return head + entries + names + data


def fixed(name, kind, fmt, *values):
    return (name, kind, True, [struct.pack("<" + fmt, *(v if isinstance(v, tuple) else (v,))) for v in values])


NONE = 0xFFFFFFFF


def messages():
    count = fixed("count", "LONG", "i", 7, -1)
    path = ("path", "CSTR", False, [b"/boot\0"])
    yield "example", message("Test", [count, path])
    yield "empty", message("\0\0\0\0", [])
    yield "bool", message("Test", [fixed("b", "BOOL", "B", 1, 0, 1)])
    yield "int8", message("Test", [fixed("v", "BYTE", "b", -3)])
    yield "uint8", message("Test", [fixed("v", "UBYT", "B", 200)])
    yield "int16", message("Test", [fixed("v", "SHRT", "h", -300)])
    yield "uint16", message("Test", [fixed("v", "USHT", "H", 40000)])
    yield "uint32", message("Test", [fixed("v", "ULNG", "I", 0xDEADBEEF)])
    yield "int64", message("Test", [fixed("v", "LLNG", "q", -5, 1 << 40)])
    yield "uint64", message("Test", [fixed("v", "ULLG", "Q", 1 << 63)])
    yield "float", message("Test", [fixed("v", "FLOT", "f", 1.5)])
    yield "double", message("Test", [fixed("v", "DBLE", "d", -0.25)])
    yield "point", message("Test", [fixed("v", "BPNT", "ff", (1.0, 2.0))])
    yield "rect", message("Test", [fixed("v", "RECT", "ffff", (1.0, 2.0, 3.0, 4.0))])
    yield "size", message("Test", [fixed("v", "SIZE", "ff", (5.0, 6.0))])
    yield "alignment", message("Test", [fixed("v", "ALGN", "ii", (2, 0x20))])
    yield "color", message("Test", [fixed("v", "RGBC", "BBBB", (1, 2, 3, 255))])
    yield "strings", message("Test", [("", "CSTR", False, [b"\0", b"1234567\0", "é\0".encode()])])
    yield "own", message("Test", [("f", "abcd", True, [b"xyz", b"uvw"]), ("v", "abcd", False, [b"x", b"12345678"])])
    yield "ref", message("Test", [("r", "RREF", False, [struct.pack("<Iiq", NONE, 3, 77) + b"file\0"]),
                                  fixed("n", "NREF", "Iiq", (NONE, 3, 78))])
    yield "nested", message("Test", [("m", "MSGG", False, [message("Test", [count, path]), message("in  ", [])]),
                                     fixed("v", "BYTE", "b", 1)])
    yield "many", message("Test", [fixed(f"field {i}", "LONG", "i", i) for i in range(20)])


def text():
    out = "// Made by golden.py; do not edit.\n// clang-format off\n"
    for name, b in messages():
        out += f'{{"{name}", {{\n'
        for i in range(0, len(b), 16):
            out += "\t" + " ".join(f"0x{x:02x}," for x in b[i:i + 16]) + "\n"
        out += "}},\n"
    return out


if len(sys.argv) == 3 and sys.argv[1] == "--check":
    if open(sys.argv[2]).read() != text():
        sys.exit("FAIL golden.inc is not what golden.py writes")
    print("golden.inc is what golden.py writes")
elif len(sys.argv) == 3 and sys.argv[1] == "--seeds":  # one file each, behind the fuzzer's own byte
    os.makedirs(sys.argv[2], exist_ok=True)
    for name, b in messages():
        with open(os.path.join(sys.argv[2], name), "wb") as f:
            f.write(b"\1" + b)
else:
    sys.stdout.write(text())
