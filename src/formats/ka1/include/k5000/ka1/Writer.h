#pragma once

// KA1 name-only writer (stage E2b).
//
// The one mutation this module performs: replace the 8-byte name at common
// offset 0x28 and store the recomputed patch checksum at offset 0x00. Every
// other byte - including everything the field table marks as unidentified -
// is copied unchanged, and the result is checked against that rule before it
// is returned.
//
// Only a patch that parses as Valid on its own (a complete standalone KA1,
// checksums correct, no trailing bytes) is renamed. A damaged patch is
// reported, never repaired (specification section 5): re-checksumming it would
// make a corrupt patch look healthy.
//
// Writing is GoldenTested since the corpus run of 2026-12-18 and not
// hardware-tested: callers still keep it off unless the user enables it.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "k5000/ka1/Layout.h"

namespace k5000::ka1 {

using RawName = std::array<std::uint8_t, kNameLength>;

/// A name the writer accepts: 1 to 8 characters from printable ASCII
/// (0x20..0x7E), not only spaces, padded on the right with spaces.
///
/// Trailing spaces in `name` are padding and do not count towards the
/// length, so "PAD     " and "PAD" encode the same. Leading and inner spaces
/// are kept. Returns nullopt and sets `error` (when given) otherwise.
[[nodiscard]] std::optional<RawName> encodeName(std::string_view name, std::string* error = nullptr);

enum class RenameOutcome {
    Renamed,           ///< `payload` holds the renamed patch
    InvalidName,       ///< the requested name cannot be encoded
    NotRenamable,      ///< the input is not a Valid standalone patch
    VerificationFailed ///< the result did not pass the post-write check (a bug)
};

std::string_view toString(RenameOutcome outcome) noexcept;

struct RenameResult {
    RenameOutcome outcome = RenameOutcome::NotRenamable;
    std::vector<std::uint8_t> payload; ///< empty unless Renamed
    std::string message;

    [[nodiscard]] bool ok() const noexcept { return outcome == RenameOutcome::Renamed; }
};

/// Rename a standalone KA1 patch. The input is never modified.
///
/// Renaming a patch to the name it already has returns its bytes unchanged.
[[nodiscard]] RenameResult rename(std::span<const std::uint8_t> patch, std::string_view newName);

/// Same, with the stored name given byte for byte - for callers that already
/// hold an encoded name, and for tests.
[[nodiscard]] RenameResult rename(std::span<const std::uint8_t> patch, const RawName& newName);

} // namespace k5000::ka1
