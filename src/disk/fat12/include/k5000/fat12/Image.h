#pragma once

// Read-only reader for 1.44 MB IBM-PC FAT12 floppy images (specification
// sections 16, 18, 31), as used by FlashFloppy/Gotek with the Kawai K5000.
//
// Only the standard layout is accepted: 512-byte sectors, 1 sector per cluster,
// 1 reserved sector, 2 FATs of 9 sectors, 224 root entries, 2880 sectors,
// 18 sectors per track, 2 heads. An image whose boot sector says otherwise is
// reported and not traversed - its layout is not guessed.
//
// Nothing here writes. Every inconsistency - FAT copies that differ, chains
// that loop, cross-link, run into free or bad clusters, or do not match the
// file size - is reported per file, and such a file is not offered for
// extraction. Reading a file returns exactly the bytes its chain holds, cut to
// its size; nothing is repaired.

#include "k5000/core/Diagnostics.h"
#include "k5000/core/VerificationLevel.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace k5000::fat12 {

inline constexpr std::size_t kSectorSize = 512;
inline constexpr std::size_t kTotalSectors = 2880;
inline constexpr std::size_t kImageSize = kSectorSize * kTotalSectors; // 1474560
inline constexpr std::size_t kReservedSectors = 1;
inline constexpr std::size_t kFatCount = 2;
inline constexpr std::size_t kSectorsPerFat = 9;
inline constexpr std::size_t kRootEntries = 224;
inline constexpr std::size_t kDirEntrySize = 32;
inline constexpr std::size_t kRootSectors = kRootEntries * kDirEntrySize / kSectorSize; // 14
inline constexpr std::size_t kRootOffset =
    (kReservedSectors + kFatCount * kSectorsPerFat) * kSectorSize;                   // 0x2600
inline constexpr std::size_t kDataOffset = kRootOffset + kRootSectors * kSectorSize; // 0x4200
inline constexpr std::size_t kClusterSize = kSectorSize;
inline constexpr std::uint16_t kFirstCluster = 2;
/// 2880 sectors - 33 system sectors = 2847 data clusters, numbered 2..2848.
inline constexpr std::uint16_t kLastCluster =
    static_cast<std::uint16_t>(kFirstCluster + (kTotalSectors - 33) - 1);
inline constexpr std::uint8_t kMediaDescriptor = 0xF0;

inline constexpr std::size_t kNoParent = static_cast<std::size_t>(-1);

/// Maximum depth of subdirectories that is followed.
inline constexpr int kMaxDirectoryDepth = 8;

/// Byte offset of a data cluster in the image.
constexpr std::size_t clusterOffset(std::uint16_t cluster) noexcept {
    return kDataOffset + static_cast<std::size_t>(cluster - kFirstCluster) * kClusterSize;
}

/// One 12-bit FAT entry of `fat` (a whole FAT copy).
[[nodiscard]] std::uint16_t fatEntry(std::span<const std::uint8_t> fat, std::uint16_t cluster) noexcept;

struct FileEntry {
    std::string name; ///< display form, "NAME.EXT"; bytes outside 0x20..0x7E shown as '?'
    std::string path; ///< with parent directories, "DIR/NAME.EXT"
    std::array<std::uint8_t, 11> rawName{};
    std::uint8_t attributes = 0;
    bool directory = false;
    std::uint16_t startCluster = 0;
    std::uint32_t size = 0;
    std::uint16_t rawTime = 0;
    std::uint16_t rawDate = 0;
    std::size_t entryOffset = 0; ///< where the 32-byte directory entry sits in the image
    /// Index in Image::files of the directory this entry was read from;
    /// kNoParent for the root directory.
    std::size_t parent = static_cast<std::size_t>(-1);

    std::vector<std::uint16_t> clusters; ///< the chain, as far as it could be followed
    bool fragmented = false;             ///< the chain is not one contiguous run

    ValidationState state = ValidationState::Valid;
    std::vector<Diagnostic> diagnostics;

    /// Its bytes can be read exactly: a regular file whose chain is consistent
    /// in both FAT copies and owned by this file alone.
    [[nodiscard]] bool extractable() const noexcept { return !directory && state == ValidationState::Valid; }
};

struct Image {
    std::string volumeLabel;
    std::vector<FileEntry> files; ///< every file and directory, depth first, in directory order
    std::size_t freeClusters = 0;
    std::size_t badClusters = 0;
    std::size_t lostClusters = 0;
    bool fatCopiesMatch = true;

    ValidationState validationState = ValidationState::Malformed;
    std::vector<Diagnostic> diagnostics;

    [[nodiscard]] std::size_t freeBytes() const noexcept { return freeClusters * kClusterSize; }
    [[nodiscard]] std::size_t totalDataBytes() const noexcept {
        return static_cast<std::size_t>(kLastCluster - kFirstCluster + 1) * kClusterSize;
    }
};

struct ParseResult {
    Image image;
    /// The layout was recognised and the directories were read. False means
    /// nothing in `image.files` can be trusted.
    bool usable = false;
};

/// Parse a whole image. Never reads outside `bytes`.
[[nodiscard]] ParseResult parse(std::span<const std::uint8_t> bytes);

/// Exactly the bytes of `file`, or nothing when it is not extractable.
[[nodiscard]] std::optional<std::vector<std::uint8_t>> readFile(std::span<const std::uint8_t> bytes,
                                                                const FileEntry& file);

[[nodiscard]] const FormatSupport& support() noexcept;

} // namespace k5000::fat12
