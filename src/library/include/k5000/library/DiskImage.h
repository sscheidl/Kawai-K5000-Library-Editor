#pragma once

// Opening a 1.44 MB FAT12 disk image read-only and copying files out of it
// (specification sections 16 and 18, "Extract All Files").
//
// The image file is read once into memory and never written. Extraction is a
// byte-exact copy of what the file's cluster chain holds, to NEW files: an
// existing file is never replaced, every file is read back before it gets its
// name, and a failure leaves nothing behind. Only files whose chain is
// consistent (fat12::FileEntry::extractable) are copied; the others are
// reported with the reason.

#include "k5000/fat12/Image.h"
#include "k5000/fat12/Writer.h"
#include "k5000/library/Exporter.h"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace k5000::library {

struct OpenedImage {
    std::filesystem::path path;
    std::vector<std::uint8_t> bytes;
    fat12::Image image;
    bool usable = false; ///< the layout was recognised and the directories read
    std::string message; ///< why it could not be opened or read; empty otherwise
};

/// Read `path` and parse it. Files that are far from 1.44 MB are not read.
[[nodiscard]] OpenedImage openImage(const std::filesystem::path& path);

/// Write `bytes` to `target`, which must not exist: exclusive temporary file,
/// read back and compared, then a rename that refuses an existing target.
[[nodiscard]] ExportResult writeNewFileExactly(const std::vector<std::uint8_t>& bytes,
                                               const std::filesystem::path& target);

/// Copy files out of the image into `directory`, which must exist. With `keepFolders`, files in
/// subdirectories of the image land in matching subfolders; otherwise all go
/// into `directory`. Names are the 8.3 names, made safe for Windows. Each file
/// gets its own result; directories in `files` are skipped.
[[nodiscard]] std::vector<ExportResult> extractImageFiles(const OpenedImage& opened,
                                                          const std::vector<const fat12::FileEntry*>& files,
                                                          const std::filesystem::path& directory,
                                                          bool keepFolders);

/// Every regular file of the image ("Extract All Files").
[[nodiscard]] std::vector<ExportResult> extractAllImageFiles(const OpenedImage& opened,
                                                             const std::filesystem::path& directory);

// --- editing (stage E3b) ------------------------------------------------------
//
// Edits change a model in memory, never a file. The image on screen is always
// the one the model builds, so what is shown is what will be saved. Saving
// writes a NEW file only: neither the image that was opened nor any other
// existing file is ever replaced.

struct ImageEdit {
    fat12::ImageModel model;
    std::vector<std::uint8_t> bytes; ///< build(model), already read back and verified
};

struct EditResult {
    bool ok = false;
    std::string message;
};

/// An editable model of `opened`, or why it cannot be edited.
[[nodiscard]] fat12::ModelResult editableModel(const OpenedImage& opened);

struct EditStart {
    bool ok = false;
    std::string message; ///< why the image cannot be edited
    std::string notice;  ///< what a rebuild leaves behind, if anything
    ImageEdit edit;
};

/// Begin editing `opened`. The edit's bytes are what the model BUILDS, not the
/// bytes that were read: a rebuilt image packs its files together, so even an
/// unedited Save As writes the rebuilt, verified form - and saveImageAs can
/// keep insisting that what it writes equals the edit's bytes.
[[nodiscard]] EditStart startEditing(const OpenedImage& opened);

/// Apply `change` to a copy of `edit.model`, build it, and only if that
/// succeeds make it the new state. On failure `edit` is unchanged.
EditResult applyEdit(ImageEdit& edit, const std::function<std::string(fat12::ImageModel&)>& change);

/// Largest file that can be added at all.
inline constexpr std::uintmax_t kMaxImageFileSize = fat12::kDataClusters * fat12::kClusterSize;

/// Read a file from disk for adding to or replacing in an image. Refused when
/// it is unreadable or larger than the disk.
EditResult readFileForImage(const std::filesystem::path& path, std::vector<std::uint8_t>& data);

EditResult addFile(ImageEdit& edit, const fat12::ShortName& name, std::vector<std::uint8_t> data,
                   std::uint16_t dosTime, std::uint16_t dosDate);
EditResult replaceFile(ImageEdit& edit, std::size_t index, std::vector<std::uint8_t> data,
                       std::uint16_t dosTime, std::uint16_t dosDate);
EditResult renameFile(ImageEdit& edit, std::size_t index, const fat12::ShortName& name);
EditResult removeFiles(ImageEdit& edit, std::vector<std::size_t> indexes);

/// Save as a new image file. Refused for an existing target, and for a name
/// that is not an image (.img or .ima). The written file is read back and
/// compared before it gets its name.
[[nodiscard]] ExportResult saveImageAs(const ImageEdit& edit, const std::filesystem::path& target);

/// DOS date and time words for a moment given as local calendar fields.
[[nodiscard]] std::pair<std::uint16_t, std::uint16_t> dosDateTime(int year, int month, int day, int hour,
                                                                  int minute, int second) noexcept;

} // namespace k5000::library
