#pragma once

// Synthetic 1.44 MB FAT12 images, built in code from the layout constants so
// the public suite needs no reference images (docs/OPEN_QUESTIONS.md Q2).

#include "k5000/fat12/Image.h"

#include <cstdint>
#include <string>
#include <vector>

namespace k5000::test {

struct ImageFile {
    std::string name; ///< "NAME.EXT", upper case 8.3
    std::vector<std::uint8_t> data;
    /// Clusters to use, in chain order. Empty: the next free ones in order.
    /// Giving them out of order is how a fragmented file is made.
    std::vector<std::uint16_t> clusters;
};

struct BuiltImage {
    std::vector<std::uint8_t> bytes;
    /// Offset of each file's root directory entry, in the order given.
    std::vector<std::size_t> entryOffsets;
};

/// A valid, freshly formatted-looking image holding `files` in the root.
BuiltImage makeImage(const std::vector<ImageFile>& files, const std::string& volumeLabel = "K5000");

/// Write `value` into one FAT copy (0 or 1) or both (-1).
void setFat(std::vector<std::uint8_t>& image, std::uint16_t cluster, std::uint16_t value, int copy = -1);

/// 11-byte space-padded directory form of "NAME.EXT".
std::array<std::uint8_t, 11> rawName(const std::string& name);

std::vector<std::uint8_t> patternBytes(std::size_t size, std::uint8_t seed);

} // namespace k5000::test
