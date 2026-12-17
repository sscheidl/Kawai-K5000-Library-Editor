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
#include "k5000/library/Exporter.h"

#include <filesystem>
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

} // namespace k5000::library
