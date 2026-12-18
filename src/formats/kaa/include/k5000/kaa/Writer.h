#pragma once

// KAA bank writer (stage E2c) - Experimental, off by default (decision Q4).
//
// Builds a new 134 660-byte KAA from whole, healthy patches. It never edits
// or repacks an existing bank in place: a source bank is only read.
//
// Layout rules and their evidence (docs/FORMAT_NOTES.md, "KAA writing"):
//   * pointers are big-endian absolute addresses; file offset =
//     0x0E04 + (pointer - base)                                [GoldenTested]
//   * the patches are packed back to back from the base, in slot order, with
//     no gaps - the order a Single bank SysEx dump uses       [Observed in
//     third-party captures; real KAA files are not always in slot order]
//   * ADD-kit pointer 1+i belongs to source i and is set only when source i is
//     additive, pointing at that source's kit                  [Observed, one
//     public bank, 38 of 38 slots]
//   * unused slots have all seven pointers zero; the end-of-data pointer is
//     base + bytes used; the rest of the data region is zero  [the zero fill
//     is this writer's choice; real banks hold leftover data there]
//   * at least one patch: an empty bank is reported to corrupt the
//     instrument's memory                                      [Groh, 1999]
//   * the base address is the caller's choice. Real banks use different bases
//     (0x00344E70, 0x00344E74, 0x0032407C), which suggests the instrument
//     relocates on load - unconfirmed.
//
// Every built bank is parsed again by the reader and each slot compared with
// what was put in before the bytes are returned.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace k5000::kaa {

/// A base address seen on real banks of the corpus.
inline constexpr std::uint32_t kDefaultBaseAddress = 0x00344E70;

struct BankEntry {
    int slot = 0; ///< zero-based, 0..127
    std::vector<std::uint8_t> patch;
};

struct BuildResult {
    bool ok = false;
    std::vector<std::uint8_t> bytes; ///< exactly kFileSize when ok
    std::size_t usedBytes = 0;
    std::string message;
};

[[nodiscard]] BuildResult buildBank(std::vector<BankEntry> entries,
                                    std::uint32_t baseAddress = kDefaultBaseAddress);

} // namespace k5000::kaa
