#!/usr/bin/env python3
"""Do Single bank dumps follow the documented layout?

Documented: header(8) + tone map(19) + one KA1 image per set bit + F7, with
nothing between the images. This probe walks each dump structurally. Where the
next patch does not start where the descriptors say, it looks for it after
1..6 more whole 806-byte blocks, accepting only a patch whose checksum holds.
Of all blocks of such a patch, the last A (its ADD source count) are counted as
live and the ones before them as surplus. The C++ decoder does not do this.

The corpus is opened READ-ONLY. Output uses anonymous fixture ids only.

Usage: python tools/research/syx_bank_probe.py <corpus-dir-or-zip> [...]
"""

from __future__ import annotations

import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).parent))

import k5000_probe_lib as k5  # noqa: E402

BLOCK_SINGLE = bytes((0x21, 0x00, 0x0A, 0x00))  # function, group, machine, kind
BANKS = (0x00, 0x02, 0x03, 0x04)  # A, D, E, F; bank B dumps carry no tone map
HEADER = 8
TONE_MAP = 19
MAX_SURPLUS = 6


def starts_patch(body: bytes, at: int) -> bool:
    if at == len(body):
        return True
    st = k5.analyse(body[at:])
    return st.ok and st.checksum_ok


def walk(body: bytes):
    """Return (patches, checksum failures, surplus, live, bytes left over).

    surplus and live hold one bool per block: does its own checksum hold?
    """
    at = TONE_MAP
    patches = bad = 0
    surplus: list[bool] = []
    live: list[bool] = []
    while at < len(body):
        st = k5.analyse(body[at:])
        if not st.ok:
            break
        patches += 1
        bad += not st.checksum_ok
        at += st.size
        for n in range(MAX_SURPLUS + 1):
            if starts_patch(body, at + n * k5.ADD_KIT_SIZE):
                if n:
                    first = at - st.add_sources * k5.ADD_KIT_SIZE
                    at += n * k5.ADD_KIT_SIZE
                    kits = [body[p:p + k5.ADD_KIT_SIZE] for p in range(first, at, k5.ADD_KIT_SIZE)]
                    good = [kit[0] == k5.add_kit_checksum(kit) for kit in kits]
                    surplus += good[:n]
                    live += good[n:]
                break
    return patches, bad, surplus, live, len(body) - at


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: python tools/research/syx_bank_probe.py <corpus-dir-or-zip> [...]")
        return 2
    skipped = dumps = regular = with_surplus = extra_patch = unexplained = announced = 0
    for item in k5.load(sys.argv[1:], suffixes=(".syx",)):
        d = item.data
        if len(d) < HEADER + TONE_MAP + 1 or d[:2] != b"\xF0\x40" or d[3:7] != BLOCK_SINGLE \
                or d[7] not in BANKS or d.find(0xF7) != len(d) - 1:
            skipped += 1  # not exactly one Single bank dump with a tone map
            continue
        dumps += 1
        body = d[HEADER:-1]
        tones = sum(bin(b).count("1") for b in body[:TONE_MAP])
        announced += tones
        patches, bad, surplus, live, left = walk(body)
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
              f"patch checksums failed {bad}, surplus blocks {len(surplus)} "
              f"(checksum ok {sum(surplus)}), live kits behind them {len(live)} "
              f"(checksum ok {sum(live)}), bytes left {left}")
    print(f"Files that are not one such dump         : {skipped}")
    print(f"Single bank dumps                        : {dumps}")
    print(f"  follow the documented layout           : {regular}")
    print(f"  surplus 806-byte blocks, else complete : {with_surplus}")
    print(f"  patch count differs from the tone map  : {extra_patch}")
    print(f"  not explained                          : {unexplained}")
    print(f"  patches announced by the tone maps     : {announced}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
