#pragma once

// SHA-256 (FIPS 180-4). Used to recognise whether a preset referenced by a
// saved project is still the same bytes. Not used for any security purpose.

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace k5000 {

using Sha256Digest = std::array<std::uint8_t, 32>;

[[nodiscard]] Sha256Digest sha256(std::span<const std::uint8_t> bytes) noexcept;

/// 64 lowercase hexadecimal characters.
[[nodiscard]] std::string toHex(const Sha256Digest& digest);

/// True when `text` is exactly 64 hexadecimal characters.
[[nodiscard]] bool isSha256Hex(std::string_view text) noexcept;

} // namespace k5000
