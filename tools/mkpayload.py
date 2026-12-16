#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""
Generate the test payload used to measure how large a boot object iBoot
will load (CRAB_TEST_PAYLOAD_MB in CMakeLists.txt).

The payload is a sequence of little-endian u32 words, word i being
(i * 0x9E3779B1 + 0x5A5A5A5A) mod 2^32. crab-boot recomputes the same
sequence at boot, so a truncated, shifted or partially loaded image is
detected and the first bad offset is reported.

Usage: mkpayload.py --mb 40 out.bin
"""

import argparse
import array
import sys

MUL = 0x9E3779B1
ADD = 0x5A5A5A5A


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mb", type=int, required=True)
    ap.add_argument("output")
    args = ap.parse_args()

    words = args.mb * (1 << 20) // 4
    data = array.array("I", ((i * MUL + ADD) & 0xFFFFFFFF for i in range(words)))
    if sys.byteorder != "little":
        data.byteswap()
    with open(args.output, "wb") as f:
        data.tofile(f)


if __name__ == "__main__":
    main()
