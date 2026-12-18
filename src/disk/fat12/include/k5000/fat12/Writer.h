#pragma once

// Building 1.44 MB FAT12 images (specification sections 16, 17, 19).
//
// An image is never patched in place. It is described as a model - boot
// sector, volume label, and the files of the root directory with their bytes
// - and built from scratch: files laid out contiguously from cluster 2 in
// model order, both FAT copies identical, the directory written in the same
// order. Building is deterministic: the same model gives the same bytes.
//
// An existing image becomes a model only when every entry in it can be read
// exactly. Its boot sector, volume label, file order, attributes and
// timestamps are kept, so an edited image differs from the original only
// where the edit requires it and where clusters were packed together.
//
// Version 1 writes the root directory only. An image with subdirectories can
// be read and extracted, not edited.
//
// A K5000 payload is never altered by being put into an image: its bytes are
// copied in and verified on the way back out (section 16).

#include "k5000/fat12/Image.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace k5000::fat12 {

using ShortName = std::array<std::uint8_t, 11>;

/// Turn "Bank_A.kaa" into the 11-byte directory form "BANK_A  KAA". Letters
/// are upper-cased; anything else that DOS does not accept in an 8.3 name is
/// refused with a reason in `why`, never replaced: the caller decides on
/// another name. Reserved device names (CON, NUL, COM1, ...) are refused.
[[nodiscard]] std::optional<ShortName> makeShortName(std::string_view name, std::string& why);

/// "BANK_A.KAA" from the 11-byte form.
[[nodiscard]] std::string displayShortName(const ShortName& name);

struct ModelFile {
    ShortName name{};
    std::vector<std::uint8_t> data;
    std::uint8_t attributes = 0x20; ///< archive; kept whole except the directory and volume bits
    std::uint16_t time = 0;         ///< DOS time
    std::uint16_t date = 0x0021;    ///< DOS date; 1980-01-01 when unknown
    /// Directory entry bytes 12..19, kept verbatim from an existing image:
    /// name-case flags (12), creation time in 10 ms (13), creation time (14-15),
    /// creation date (16-17), last access date (18-19). Zero for new files.
    std::array<std::uint8_t, 8> extra{};
};

struct ImageModel {
    /// The first sector to keep, BPB included. Must describe the standard
    /// layout. Empty: a fresh boot sector is written.
    std::optional<std::array<std::uint8_t, kSectorSize>> bootSector;
    /// Raw 11-byte volume label, or empty for none.
    std::optional<ShortName> volumeLabel;
    /// The label's whole 32-byte entry as found in an existing image
    /// (attributes, timestamps), written back verbatim. Empty: synthesized.
    std::optional<std::array<std::uint8_t, kDirEntrySize>> labelEntry;
    /// How many files precede the label in the root directory.
    std::size_t labelPosition = 0;
    std::vector<ModelFile> files;

    [[nodiscard]] std::size_t clustersNeeded() const noexcept;
    [[nodiscard]] std::size_t entriesNeeded() const noexcept;
};

/// Maximum number of files in the root directory, given the label.
[[nodiscard]] std::size_t rootCapacity(const ImageModel& model) noexcept;
inline constexpr std::size_t kDataClusters = kLastCluster - kFirstCluster + 1; // 2847

/// Why a model cannot be built, or empty when it can: duplicate names, too
/// many files for the root directory, more data than the disk holds, an
/// invalid name, a boot sector that does not describe the standard layout.
[[nodiscard]] std::string checkModel(const ImageModel& model);

struct BuildResult {
    bool ok = false;
    std::string message;
    std::vector<std::uint8_t> bytes;
};

/// Build the image, then read it back with the reader and compare every file
/// with the model, byte for byte. `ok` only when that comparison passes.
[[nodiscard]] BuildResult build(const ImageModel& model);

struct ModelResult {
    bool ok = false;
    std::string message; ///< why the image cannot be edited
    ImageModel model;
    /// Deleted entries in the root whose remains a rebuild does not carry
    /// over. Not an error - their clusters are free - but worth telling.
    std::size_t deletedEntries = 0;
};

/// Make an editable model of a parsed image. Refused when the image is not
/// entirely Valid, has subdirectories, or is otherwise not something this
/// version can rebuild without losing information.
[[nodiscard]] ModelResult modelFromImage(std::span<const std::uint8_t> bytes, const ParseResult& parsed);

} // namespace k5000::fat12
