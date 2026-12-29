#pragma once

// KAA single-bank reader and byte-exact extraction.
//
// Container layout, verified against 76 of 76 reference banks:
//
//   0x0000  pointer table, 128 slots x 7 big-endian dwords   3584 bytes
//   0x0E00  end-of-used-data pointer                            4 bytes
//   0x0E04  patch data region                              131072 bytes
//   ------                                                 -------------
//                                                          134660 bytes
//
//   base        = smallest non-zero pointer in the table
//   file_offset = 0x0E04 + (pointer - base)
//
// Validated by parsing the patch at every computed offset and checking its
// Kawai checksum: 4072 of 4072 pass. A wrong base would destroy every one.
//
// The base is taken over the whole table, ADD-kit pointers included. The audit
// of 2026-09-12 measured what that buys: on all 76 corpus banks the result is
// identical to the minimum over patch pointers alone. It cannot be otherwise
// for a live slot, whose kit pointers address bytes inside its own patch and so
// always exceed its patch pointer. Only a stale kit pointer from a freed lower
// region could move the base at all, and it would move it the wrong way. The
// scan is kept as written because narrowing it is equally unproven - but a
// wrong base is no longer silent: see BankBaseAddressSuspect.
//
// The base is a heuristic, not a constant read from the file. It assumes the
// lowest address still referenced is where the data region begins. Deleting the
// first-allocated patch would break that assumption. No corpus bank does.
//
// INVARIANT A. Pointers locate patch STARTS. They must never determine patch
// LENGTH, in either of these two forms:
//
//     size = next_pointer - pointer            // forbidden: banks are fragmented
//     size = f(count of ADD-kit pointers)      // forbidden: entries go stale
//
// 8 of the corpus banks are fragmented, and 28 slots carry an ADD-kit pointer
// beyond their own source count - left behind by a larger patch that used to
// occupy the slot. Length comes from the patch structure, nowhere else.
//
// KITS AWAY FROM THEIR HEADER. In 4 corpus slots, all in one bank, the ADD wave
// kits do not follow the patch header. Only where the normal reading fails a kit
// checksum and the kit pointers lead to a complete, intact set that belongs to
// no other patch are the kits taken from there; it is reported (BankKitsDisplaced). The pointers then say
// where the kits are, still not how many.
//
// Reproduce with: python tools/research/kaa_pointer_probe.py <corpus>

#include "k5000/core/Diagnostics.h"
#include "k5000/core/VerificationLevel.h"
#include "k5000/ka1/Single.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace k5000::kaa {

inline constexpr int kSlotCount = 128;
inline constexpr int kPointersPerSlot = 7;
inline constexpr std::size_t kHeaderSize = kSlotCount * kPointersPerSlot * 4 + 4; // 0x0E04
inline constexpr std::size_t kDataRegionSize = 0x20000;                           // 131072
inline constexpr std::size_t kFileSize = kHeaderSize + kDataRegionSize;           // 134660
inline constexpr std::size_t kEndOfDataPointerOffset = kSlotCount * kPointersPerSlot * 4;

/// Bank capacity is bounded twice: by slots and by the byte budget. The byte
/// budget binds first in practice. Per decision Q3 this produces a warning, not
/// a hard export gate, until the model is GoldenTested.
inline constexpr int kMaxPatches = kSlotCount;
inline constexpr std::size_t kPatchDataBudget = kDataRegionSize;

struct Slot {
    int index = 0;
    std::uint32_t patchPointer = 0;
    std::array<std::uint32_t, 6> addWaveKitPointers{};

    [[nodiscard]] bool occupied() const noexcept { return patchPointer != 0; }

    /// How many ADD-kit pointers are set. Diagnostic only - never used for
    /// sizing. See Invariant A above.
    [[nodiscard]] int addWaveKitPointerCount() const noexcept;
};

struct Bank {
    std::array<Slot, kSlotCount> slots{};
    std::uint32_t endOfDataPointer = 0;
    std::uint32_t baseAddress = 0;

    ValidationState validationState = ValidationState::Malformed;
    std::vector<Diagnostic> diagnostics;

    [[nodiscard]] int occupiedSlotCount() const noexcept;

    /// Bytes of the data region reported as used by the bank itself.
    [[nodiscard]] std::size_t usedBytes() const noexcept;
    [[nodiscard]] std::size_t freeBytes() const noexcept;

    /// File offset of a pointer, or nullopt when it falls outside the data
    /// region.
    [[nodiscard]] std::optional<std::size_t> fileOffset(std::uint32_t pointer) const noexcept;
};

struct BankResult {
    Bank bank;
    bool usable = false; ///< the pointer table could be read and a base derived
};

[[nodiscard]] BankResult parseBank(std::span<const std::uint8_t> bytes);

/// One patch lifted out of a bank.
struct ExtractedPatch {
    int slot = 0;
    std::size_t fileOffset = 0;
    ka1::Single single;

    /// Set when the ADD wave kits do not follow the header: where they start.
    /// The payload is then the header and the kits, joined.
    std::optional<std::size_t> displacedKitsOffset;

    /// Exactly `single.structuralSize` bytes, copied verbatim from the bank.
    /// Extraction is byte preservation: nothing is normalized, recomputed or
    /// reordered (specification section 5).
    [[nodiscard]] const std::vector<std::uint8_t>& payload() const noexcept { return single.rawPayload; }
};

struct ExtractionResult {
    std::vector<ExtractedPatch> patches;
    std::vector<Diagnostic> diagnostics;
    ValidationState validationState = ValidationState::Valid;

    /// Slots that are occupied but could not be read. Never silently dropped.
    std::vector<int> failedSlots;

    /// Set when every occupied slot failed its patch checksum. Individually
    /// those look like 128 damaged patches; together they are one damaged
    /// assumption - almost certainly the derived base address. Reported at bank
    /// level so the real cause is not buried under per-slot noise.
    bool baseAddressSuspect = false;
};

/// Extract one occupied slot.
[[nodiscard]] std::optional<ExtractedPatch> extractSlot(const Bank& bank, std::span<const std::uint8_t> bytes,
                                                        int slotIndex, DiagnosticSink& sink);

/// Extract every occupied slot. Failures are reported, never discarded.
[[nodiscard]] ExtractionResult extractAll(const Bank& bank, std::span<const std::uint8_t> bytes);

[[nodiscard]] const FormatSupport& support() noexcept;

} // namespace k5000::kaa
