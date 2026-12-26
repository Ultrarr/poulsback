#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Write an unsigned security catalog for a driver package: the SHA-1 of each file, for PE files
the Authenticode one. A signing tool then signs it.

usage: mkcat.py out.cat file...
"""

import hashlib
import os
import struct
import sys
import time

CTL = "1.3.6.1.4.1.311.10.1"
SIGNED_DATA = "1.2.840.113549.1.7.2"
CATALOG_LIST = "1.3.6.1.4.1.311.12.1.1"
CATALOG_MEMBER = "1.3.6.1.4.1.311.12.1.2"
NAME_VALUE = "1.3.6.1.4.1.311.12.2.1"
MEMBER_INFO = "1.3.6.1.4.1.311.12.2.2"
INDIRECT_DATA = "1.3.6.1.4.1.311.2.1.4"
PE_IMAGE = "1.3.6.1.4.1.311.2.1.15"
LINK = "1.3.6.1.4.1.311.2.1.25"
SHA1 = "1.3.14.3.2.26"
PE_GUID = "{C689AAB8-8E78-11D0-8C47-00C04FC295EE}"
FLAT_GUID = "{DE351A42-8E59-11D0-8C47-00C04FC295EE}"


def der(tag, *parts):
    body = b"".join(parts)
    n = len(body)
    if n < 128:
        return bytes([tag, n]) + body
    size = n.to_bytes((n.bit_length() + 7) // 8, "big")
    return bytes([tag, 0x80 | len(size)]) + size + body


def seq(*parts):
    return der(0x30, *parts)


def set_of(*parts):
    return der(0x31, *sorted(parts))


def oid(text):
    first, second, *rest = map(int, text.split("."))
    out = bytes([first * 40 + second])
    for arc in rest:
        piece = [arc & 127]
        while arc := arc >> 7:
            piece.insert(0, arc & 127 | 128)
        out += bytes(piece)
    return der(6, out)


def integer(value):
    return der(2, value.to_bytes(value.bit_length() // 8 + 1, "big"))


def bmp(text):
    return der(0x1E, text.encode("utf-16-be"))


def wide(text):
    return der(4, (text + "\0").encode("utf-16-le"))


def name_value(name, value):
    return seq(bmp(name), integer(0x10010001), wide(value))


def pe_digest(data):
    """SHA-1 of a PE file without its checksum, certificate entry and certificates."""
    pe = struct.unpack_from("<I", data, 60)[0]
    magic = struct.unpack_from("<H", data, pe + 24)[0]
    checksum = pe + 24 + 64
    entry = pe + 24 + (96 if magic == 0x10B else 112) + 4 * 8
    if struct.unpack_from("<I", data, entry)[0]:
        sys.exit("a file is signed already")
    body = data[:checksum] + data[checksum + 4 : entry] + data[entry + 8 :]
    return hashlib.sha1(body + bytes(-len(data) % 8)).digest()


def member(path):
    data = open(path, "rb").read()
    empty = der(0x80)
    if data[:2] == b"MZ":
        digest, guid = pe_digest(data), PE_GUID
        kind = seq(oid(PE_IMAGE), seq(der(3, b"\x05\xa0"), der(0xA0, der(0xA2, empty))))
    else:
        digest, guid = hashlib.sha1(data).digest(), FLAT_GUID
        kind = seq(oid(LINK), der(0xA2, empty))
    hashed = seq(seq(oid(SHA1), der(5)), der(4, digest))
    return digest, seq(
        wide(digest.hex().upper()),
        set_of(
            seq(oid(NAME_VALUE), set_of(name_value("File", os.path.basename(path).lower()))),
            seq(oid(NAME_VALUE), set_of(name_value("OSAttr", "2:6.1"))),
            seq(oid(MEMBER_INFO), set_of(seq(bmp(guid), integer(0x200)))),
            seq(oid(INDIRECT_DATA), set_of(seq(kind, hashed))),
        ),
    )


def main():
    members = [entry for _, entry in sorted(map(member, sys.argv[2:]))]
    listing = seq(
        seq(oid(CATALOG_LIST)),
        der(4, hashlib.md5(b"".join(members)).digest()),
        der(0x17, time.strftime("%y%m%d%H%M%SZ", time.gmtime(time.time() - 172800)).encode()),
        seq(oid(CATALOG_MEMBER), der(5)),
        seq(*members),
        der(0xA0, seq(seq(oid(NAME_VALUE), der(4, name_value("OS", "7X86"))))),
    )
    signed = seq(integer(1), der(0x31), seq(oid(CTL), der(0xA0, listing)), der(0x31))
    with open(sys.argv[1], "wb") as out:
        out.write(seq(oid(SIGNED_DATA), der(0xA0, signed)))


main()
