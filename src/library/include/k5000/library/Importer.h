#pragma once

// Read-only import of KA1 files, KAA banks and directories of them.
//
// Built on the existing ka1::parse and kaa::extractAll - no second parser.
// Source files are opened for reading only and are never modified, moved or
// deleted (specification section 24). One bad file never aborts a batch: every
// input gets its own FileReport (specification section 35).
//
// The importer is a pure function of its inputs and touches no shared state, so
// it can run off the GUI thread; the caller adds the returned presets to the
// Library afterwards.

#include "k5000/core/Diagnostics.h"
#include "k5000/library/Preset.h"

#include <filesystem>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace k5000::library {

enum class FileOutcome {
    Imported,           ///< everything in the file was read and is Valid
    ImportedWithIssues, ///< at least one preset was listed, but something was reported
    Rejected,           ///< recognised by extension, could not be read as that format
    Unreadable,         ///< the file or directory could not be opened or read
    UnsupportedFormat,  ///< a file type this version does not read
    AlreadyImported     ///< the same source file is already in the library
};

std::string_view toString(FileOutcome outcome) noexcept;

struct FileReport {
    std::filesystem::path path;
    std::string detectedFormat; ///< "KA1", "KAA", or the extension for anything else
    FileOutcome outcome = FileOutcome::Rejected;
    int presetsListed = 0;       ///< presets added to the result
    int presetsUsable = 0;       ///< of those, how many may be placed or exported
    int occupiedSlotsFailed = 0; ///< KAA only: occupied slots that could not be read
    std::vector<Diagnostic> diagnostics;
    std::string message; ///< one human-readable line; never raw exception text

    [[nodiscard]] bool hasProblem() const noexcept {
        return outcome != FileOutcome::Imported && outcome != FileOutcome::AlreadyImported;
    }
};

struct ImportOptions {
    bool recursive = true;
    /// Normalized source paths already in the library (Library::knownSources).
    std::set<std::filesystem::path> knownSources;
};

struct ImportProgress {
    std::size_t done = 0;
    std::size_t total = 0; ///< 0 while directories are still being scanned
    std::filesystem::path current;
};

/// Return false to cancel. Called from the importing thread: repeatedly while
/// directories are being scanned (with `total == 0`, the count not being known
/// yet), then before each file.
using ProgressCallback = std::function<bool(const ImportProgress&)>;

struct ImportResult {
    std::vector<Preset> presets; ///< ids not yet assigned
    std::vector<FileReport> files;
    bool cancelled = false;
    /// Files met in a directory scan whose type is unrelated to the K5000
    /// (not listed individually; a folder of thousands of them is just noise).
    std::size_t ignoredFiles = 0;

    [[nodiscard]] std::size_t problemCount() const noexcept;
};

/// Upper bound on what is read into memory for one file. A KA1 is at most
/// 5434 bytes and a KAA exactly 134660; anything far beyond that is not one of
/// them, and is rejected by size without being read.
inline constexpr std::uintmax_t kMaxImportFileSize = 1024 * 1024;

/// Parse one file. `presets` receives what could be listed.
[[nodiscard]] FileReport importFile(const std::filesystem::path& path, std::vector<Preset>& presets);

/// Import files and directories. Explicitly named files of an unsupported type
/// are reported; inside directories only K5000 file types are reported and
/// everything else is counted in `ignoredFiles`.
[[nodiscard]] ImportResult importPaths(const std::vector<std::filesystem::path>& inputs,
                                       const ImportOptions& options = {},
                                       const ProgressCallback& progress = {});

} // namespace k5000::library
