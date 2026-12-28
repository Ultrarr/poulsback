# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Summarize linked pixel shaders logged by POULSBACK_TRACE on SGX535.

Decodes the subset needed by the fill benchmark from src/compiler/use_encode.c.
One word pair per encoded instruction, not a measure of issue cycles.
"""

import argparse
import collections
import json
import re


def op(lo, hi):
    major = hi >> 27
    if major == 0:
        return "FFRC" if hi >> 9 & 3 == 3 else "FMAD"
    if major == 5:
        return "MOVC" if hi & 1024 else "MOV"
    if major == 8:
        pair = (hi >> 9 & 7, hi >> 6 & 7)
        return {
            (6, 0): "PCK8F32",
            (5, 0): "PCK8F16",
            (0, 6): "UNPCKF328",
            (0, 5): "UNPCKF168",
        }.get(pair, "PCK%d_%d" % pair)
    if major == 31 and lo == 0 and (hi & 0xFEFFFFFC) == 0xF8200000:
        return "WDF" if hi >> 24 & 1 else "IDF"
    return {
        1: "FSCALAR",
        2: "FDP",
        3: "FMINMAX",
        4: "FGRAD",
        6: "FMAD16",
        9: "TEST",
        10: "ANDOR",
        11: "XOR",
        16: "SOP2",
        18: "SOPWM",
        28: "SMP",
        31: "SPECIAL",
    }.get(major, "op%d" % major)


def fields(lo, hi):
    major = hi >> 27
    if major not in (0, 1, 2, 3, 4, 5, 6, 8, 16, 18):
        return ""

    def source(n, ext, b):
        if not ext:
            return ["r", "o", "pa", "sa"][b] + str(n)
        return ["?", "c" if n < 64 else "g", "#", "i"][b] + str(n & 63 if b == 1 else n)

    dst = ["r", "o", "pa", "?", "sa", "?", "?", "i"][
        (hi & 3) + ((hi >> 19 & 1) << 2)
    ] + str(lo >> 21 & 127)
    args = [
        source(lo >> 7 & 127, hi >> 17 & 1, lo >> 30 & 3),
        source(lo & 127, hi >> 16 & 1, lo >> 28 & 3),
    ]
    if op(lo, hi) in ("MOV", "FSCALAR"):
        args.pop()
    if op(lo, hi) in ("FMAD", "FMAD16", "MOVC"):
        args.insert(0, ("pa" if hi & 4 else "r") + str(lo >> 14 & 127))
    if major == 8:
        dst += "." + "".join(v for i, v in enumerate("BGRA") if hi >> (2 + i) & 1)
    ret = dst + " <- " + ", ".join(args)
    if major in (0, 1, 2, 3, 4, 5, 6, 8) and hi >> 21 & 1 and hi >> 12 & 15:
        ret += " repeat %d" % (1 + (hi >> 12 & 15))
    if hi >> 18 & 1:
        ret += " end"
    return ret


def decode(text):
    pairs = [
        (int(a, 16), int(b, 16))
        for a, b in re.findall(r"\b([0-9a-f]{8}):([0-9a-f]{8})\b", text)
    ]
    assert len(pairs) == int(re.search(r"(\d+) instructions:", text).group(1))
    return pairs


def report(data, details):
    for r in data:
        if r["event"] != "result":
            continue
        case = r["case"]
        lines = r.get("fragments", [])
        if not lines:
            print(case[3], "no linked fragment recorded")
        for line in lines:
            words = decode(line)
            count = collections.Counter(op(lo, hi) for lo, hi in words)
            print(
                case[3],
                case[0],
                len(words),
                " ".join(f"{k}:{v}" for k, v in count.items()),
            )
            if details:
                for lo, hi in words:
                    print("  %08x:%08x %-12s %s" % (lo, hi, op(lo, hi), fields(lo, hi)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=argparse.FileType())
    parser.add_argument("--details", action="store_true")
    args = parser.parse_args()
    report(map(json.loads, args.log), args.details)
