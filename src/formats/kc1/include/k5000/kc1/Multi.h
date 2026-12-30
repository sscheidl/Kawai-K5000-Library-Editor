#pragma once

// KC1 (one Multi, also called Combi) and KCA (a bank of 64 Multis): reader.
//
// Evidence (docs/FORMAT_NOTES.md, "KC1 / KCA"): three third-party
// implementations agree on the layout - Edisyn, and k5ktools / KSynthLib, which
// share an author - and no public KC1 or KCA exists. The corpus run of
// 2026-12-18 confirmed the record size and the checksum on 13 KCA files, so
// parsing is GoldenTested; field meanings beyond the instrument number stay a
// Hypothesis. Nothing here writes; a KC1 taken out of a KCA is a byte-exact
// slice of it.
//
//   KC1 = 103 bytes:
//     0        checksum = (sum(bytes 1..102) + 0xA5) & 0x7F
//     1..38    effects (preserved, not interpreted)
//     39..46   name, ASCII, 8 bytes
//     47       volume
//     48       section mute bits, bit n = section n+1, 1 = active
//     49..54   effect controls (preserved)
//     55..102  4 sections x 12 bytes:
//                +0 instrument MSB, +1 instrument LSB, +2 volume, +3 pan,
//                +4 effect path, +5 transpose, +6 tune, +7 zone low,
//                +8 zone high, +9 velocity switch type, +10 velocity switch
//                value, +11 receive channel
//   KCA = 64 x 103 = 6592 bytes, no header, no pointer table, no bank checksum.
//
// A section refers to a Single by a global instrument number
// (MSB << 7) | LSB: 0-127 GM (K5000W), 128-255 B, 256-383 A, 384-511 D,
// 512-639 E, 640-767 F.

#include "k5000/core/Diagnostics.h"
#include "k5000/core/VerificationLevel.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace k5000::kc1 {

inline constexpr std::size_t kMultiSize = 103;
inline constexpr std::size_t kChecksumOffset = 0;
inline constexpr std::size_t kNameOffset = 39;
inline constexpr std::size_t kNameLength = 8;
inline constexpr std::size_t kVolumeOffset = 47;
inline constexpr std::size_t kMuteOffset = 48;
inline constexpr std::size_t kSectionsOffset = 55;
inline constexpr std::size_t kSectionSize = 12;
inline constexpr int kSectionCount = 4;
inline constexpr int kMultisPerBank = 64;
inline constexpr std::size_t kBankSize = kMultiSize * kMultisPerBank; // 6592
inline constexpr std::uint8_t kChecksumSeed = 0xA5;

/// Where a section's instrument lives, decoded from its global number.
enum class InstrumentBank { GM, B, A, D, E, F, OutOfRange };

std::string_view toString(InstrumentBank bank) noexcept;

struct InstrumentRef {
    int number = 0; ///< the global instrument number as stored
    InstrumentBank bank = InstrumentBank::OutOfRange;
    int slot = 0; ///< zero-based within the bank; meaningless for OutOfRange

    /// "A001", "GM 5", or "#900" for a number outside every bank.
    [[nodiscard]] std::string label() const;
};

[[nodiscard]] InstrumentRef decodeInstrument(int number) noexcept;
/// The global number for a bank/slot; nullopt for OutOfRange or a bad slot.
[[nodiscard]] std::optional<int> encodeInstrument(InstrumentBank bank, int slot) noexcept;

struct Section {
    int index = 0; ///< 0..3
    bool active = false;
    InstrumentRef instrument;
};

struct Multi {
    std::array<std::uint8_t, kNameLength> rawName{};
    std::string name; ///< display form; bytes outside 0x20..0x7E shown as '?'
    std::array<Section, kSectionCount> sections{};
    std::uint8_t checksumStored = 0;
    std::uint8_t checksumCalculated = 0;
    std::vector<std::uint8_t> rawPayload; ///< exactly 103 bytes when readable
    ValidationState validationState = ValidationState::Malformed;
    std::vector<Diagnostic> diagnostics;

    [[nodiscard]] std::string trimmedName() const;
};

/// (sum(bytes 1..102) + 0xA5) & 0x7F; nullopt unless exactly 103 bytes.
[[nodiscard]] std::optional<std::uint8_t> computeChecksum(std::span<const std::uint8_t> multi);

/// Parse one KC1 (exactly 103 bytes).
[[nodiscard]] Multi parseMulti(std::span<const std::uint8_t> bytes);

struct MultiBank {
    std::vector<Multi> multis; ///< 64 when the size is right, empty otherwise
    ValidationState validationState = ValidationState::Malformed;
    std::vector<Diagnostic> diagnostics;
};

/// Parse a KCA (exactly 6592 bytes).
[[nodiscard]] MultiBank parseMultiBank(std::span<const std::uint8_t> bytes);

[[nodiscard]] const FormatSupport& support() noexcept;

} // namespace k5000::kc1
