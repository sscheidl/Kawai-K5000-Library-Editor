#!/usr/bin/env python3
"""Do Single bank dumps follow the documented layout?

Documented: header(8) + tone map(19) + one KA1 image per set bit + F7, with
nothing between the images. Some dumps hold leftover 806-byte blocks after a
patch. This probe lists every way to split such a dump into the announced number
of patches with valid checksums and 0..6 leftover blocks after each. A slot
counts as read if all splits agree on its patch, or agree on its header and
exactly one reading has intact wave kits. Given the KA1/KAA files too, it counts
how many of those patches exist there byte for byte - evidence that does not
depend on the split. "copies" says whether, in some split, a leftover repeats the
bytes behind it exactly.
Written apart from the C++ decoder, so that one can check the other.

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
MAX_PATCH = k5.COMMON_SIZE + (k5.SOURCE_SIZE + k5.ADD_KIT_SIZE) * k5.MAX_SOURCES


def patch_at(body: bytes, at: int):
    st = k5.analyse(body[at:at + MAX_PATCH])
    if not st.checksum_ok:
        return None
    first = at + st.size - st.add_sources * k5.ADD_KIT_SIZE
    kits = [body[p:p + k5.ADD_KIT_SIZE] for p in range(first, at + st.size, k5.ADD_KIT_SIZE)]
    return st.size, sum(kit[0] != k5.add_kit_checksum(kit) for kit in kits)


def regular(body: bytes, tones: int) -> bool:
    at = TONE_MAP
    for _ in range(tones):
        st = k5.analyse(body[at:at + MAX_PATCH])
        if not st.ok:
            return False
        at += st.size
    return at == len(body)


def splits(body: bytes, tones: int):
    """Every split as (failing kits, ((offset, size, leftover blocks), ...))."""
    memo = {}

    def go(at: int, left: int):
        if left == 0:
            return [(0, ())] if at == len(body) else []
        if (at, left) not in memo:
            found = []
            patch = patch_at(body, at) if at < len(body) else None
            if patch:
                size, bad = patch
                for n in range(MAX_SURPLUS + 1):
                    after = at + size + n * k5.ADD_KIT_SIZE
                    if after > len(body):
                        break
                    found += [(bad + b, ((at, size, n),) + rest) for b, rest in go(after, left - 1)]
            memo[at, left] = found
        return memo[at, left]

    return go(TONE_MAP, tones)


def choose(readings: set[bytes]):
    """The one patch these readings of a slot stand for, or None."""
    if len(readings) == 1:
        return next(iter(readings))
    if len({r[:k5.COMMON_SIZE + k5.SOURCE_SIZE * r[k5.SOURCE_COUNT_OFF]] for r in readings}) != 1:
        return None
    intact = [r for r in readings if patch_at(r, 0)[1] == 0]
    return intact[0] if len(intact) == 1 else None


def known_patches(paths):
    """Every KA1 payload and every bank slot, cut structurally; and the banks as
    {slot: patch}, with None for an occupied slot that cannot be read."""
    known = set()
    banks = []
    for item in k5.load(paths, suffixes=(".ka1", ".kaa")):
        starts = {0: 0}
        if item.name.lower().endswith(".kaa"):
            if len(item.data) != k5.KAA_FILE_SIZE:
                continue
            rows = k5.kaa_pointer_table(item.data)
            base = k5.kaa_base(rows)
            starts = {slot: k5.kaa_offset(row[0], base) for slot, row in enumerate(rows, 1) if row[0]}
            banks.append({})
        for slot, at in starts.items():
            st = k5.analyse(item.data[at:at + MAX_PATCH])
            patch = item.data[at:at + st.size] if st.ok else None
            if patch:
                known.add(patch)
            if slot:
                banks[-1][slot] = patch
    return known, banks


def same_slots(body: bytes, starts, banks) -> bool:
    """Is there a KAA bank with the same patch headers in exactly the marked
    slots? Headers only: a damaged kit says nothing about the slot."""
    def head(patch: bytes) -> bytes:
        return patch[:k5.COMMON_SIZE + k5.SOURCE_SIZE * patch[k5.SOURCE_COUNT_OFF]]
    marked = [7 * i + bit + 1 for i in range(TONE_MAP) for bit in range(7) if body[i] >> bit & 1]
    dump = {slot: head(body[at:at + MAX_PATCH]) for slot, at in zip(marked, starts)}
    return any(dump.keys() == bank.keys() and all(bank[s] and head(bank[s]) == dump[s] for s in dump)
               for bank in banks)


def missing_slots(body: bytes, banks) -> str:
    """The dump holds one patch more than its tone map marks. Which slot is it,
    according to the KAA banks that give this very dump but for the tone map?
    More than one slot means that they contradict each other."""
    marked = {7 * i + bit + 1 for i in range(TONE_MAP) for bit in range(7) if body[i] >> bit & 1}
    found = set()
    for bank in banks:
        extra = set(bank) - marked
        if len(extra) == 1 and marked < set(bank) and None not in bank.values() \
                and b"".join(bank[slot] for slot in sorted(bank)) == body[TONE_MAP:]:
            found |= extra
    return ", ".join(map(str, sorted(found))) or "none found"


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: python tools/research/syx_bank_probe.py <corpus-dir-or-zip> [...]")
        return 2
    known, banks = known_patches(sys.argv[1:])
    skipped = dumps = follow = solved = extra_patch = confirmed = unexplained = announced = blocks = 0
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
        if regular(body, tones):
            follow += 1
            starts = [TONE_MAP]
            for _ in range(tones - 1):
                starts.append(starts[-1] + k5.analyse(body[starts[-1]:starts[-1] + MAX_PATCH]).size)
            confirmed += same_slots(body, starts, banks)
            continue
        found = splits(body, tones)
        if not found:
            extra = regular(body, tones + 1)
            extra_patch += extra
            unexplained += not extra
            print(f"  fixture {item.fixture_id}: tone map {tones}, no split"
                  + (f", but one patch more fits exactly; slot according to matching KAA banks: "
                     f"{missing_slots(body, banks)}" if extra else ""))
            continue
        patches = [choose({body[at:at + size] for at, size, _ in slot})
                   for slot in zip(*(split for _, split in found))]
        clear = None not in patches
        confirmed += same_slots(body, [at for at, _, _ in found[0][1]], banks)
        solved += clear
        unexplained += not clear
        copies = any(n and body[at + size:at + size + n * k5.ADD_KIT_SIZE]
                     == body[at + size + n * k5.ADD_KIT_SIZE:at + size + 2 * n * k5.ADD_KIT_SIZE]
                     for _, split in found for at, size, n in split)
        left = len(body) - TONE_MAP - sum(len(p) for p in patches if p)
        blocks += left // k5.ADD_KIT_SIZE if clear else 0
        print(f"  fixture {item.fixture_id}: tone map {tones}, splits {len(found)}, "
              f"slots with no clear patch {patches.count(None)}, "
              f"leftover blocks {left // k5.ADD_KIT_SIZE if clear else '?'}, copies {copies}, "
              f"patches also in a KA1/KAA {sum(p in known for p in patches)}")
    print(f"Files that are not one such dump         : {skipped}")
    print(f"Single bank dumps                        : {dumps}")
    print(f"  follow the documented layout           : {follow}")
    print(f"  leftover blocks, every patch clear     : {solved} ({blocks} blocks)")
    print(f"  one patch more than the tone map says  : {extra_patch}")
    print(f"  tone map equals the slots of a KAA bank: {confirmed}")
    print(f"  not explained                          : {unexplained}")
    print(f"  patches announced by the tone maps     : {announced}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
