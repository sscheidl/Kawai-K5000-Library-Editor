#!/usr/bin/env python3
"""Do Single bank dumps follow the documented layout?

Documented: header(8) + tone map(19) + one KA1 image per set bit + F7, with
nothing between the images. This probe walks each dump structurally. Where the
next patch does not start where the descriptors say, it looks for it after
1..6 whole surplus 806-byte blocks, accepting only a patch whose checksum
holds, and reports what it had to skip. The C++ decoder does not do this; it
stops and reports the rest as unreadable.

The corpus is opened READ-ONLY. Output uses anonymous fixture ids only.

Usage: python tools/research/syx_bank_probe.py <corpus-dir-or-zip> [...]
"""

from __future__ import annotations

import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).parent))

import k5000_probe_lib as k5  # noqa: E402

BLOCK_SINGLE = bytes((0x21, 0x00, 0x0A, 0x00))  # function, group, machine, kind
HEADER = 8
TONE_MAP = 19
MAX_SURPLUS = 6


def starts_patch(body: bytes, at: int) -> bool:
    if at == len(body):
        return True
    st = k5.analyse(body[at:])
    return st.ok and st.checksum_ok


def walk(body: bytes):
    """Return (patches, checksum failures, surplus blocks, bytes left over)."""
    at = TONE_MAP
    patches = bad = 0
    surplus: list[bool] = []
    while at < len(body):
        st = k5.analyse(body[at:])
        if not st.ok:
            break
        patches += 1
        bad += not st.checksum_ok
        at += st.size
        for n in range(MAX_SURPLUS + 1):
            if starts_patch(body, at + n * k5.ADD_KIT_SIZE):
                for _ in range(n):
                    kit = body[at:at + k5.ADD_KIT_SIZE]
                    surplus.append(kit[0] == k5.add_kit_checksum(kit))
                    at += k5.ADD_KIT_SIZE
                break
    return patches, bad, surplus, len(body) - at


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: python tools/research/syx_bank_probe.py <corpus-dir-or-zip> [...]")
        return 2
    dumps = regular = with_surplus = extra_patch = unexplained = announced = 0
    for item in k5.load(sys.argv[1:], suffixes=(".syx",)):
        d = item.data
        if len(d) < HEADER + TONE_MAP + 1 or d[3:7] != BLOCK_SINGLE or d[-1] != 0xF7:
            continue
        dumps += 1
        body = d[HEADER:-1]
        tones = sum(bin(b).count("1") for b in body[:TONE_MAP])
        announced += tones
        patches, bad, surplus, left = walk(body)
        if left or bad:
            unexplained += 1
        elif patches != tones:
            extra_patch += 1
        elif surplus:
            with_surplus += 1
        else:
            regular += 1
            continue
        print(f"  fixture {item.fixture_id}: tone map {tones}, patches {patches}, "
              f"patch checksums failed {bad}, surplus kit blocks {len(surplus)} "
              f"(own checksum ok {sum(surplus)}), bytes left {left}")
    print(f"Single bank dumps                        : {dumps}")
    print(f"  follow the documented layout           : {regular}")
    print(f"  surplus 806-byte blocks, else complete : {with_surplus}")
    print(f"  patch count differs from the tone map  : {extra_patch}")
    print(f"  not explained                          : {unexplained}")
    print(f"  patches announced by the tone maps     : {announced}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
