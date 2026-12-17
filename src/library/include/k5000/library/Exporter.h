#pragma once

// Byte-exact KA1 export to NEW files.
//
// This is byte preservation, not serialization: the payload that was imported
// is written out unchanged. There is no KA1 serializer, so `ka1::support()`
// keeps writing at Unsupported and nothing here can rename, repair or
// re-checksum a patch.
//
// Safety contract (specification sections 24 and 25):
//   * an existing file is never overwritten or replaced - not even when another
//     process creates it between the check and the final step. The temporary
//     file is created exclusively and promoted with a no-replace rename, which
//     closes the TOCTOU gap recorded as finding F6 in docs/AUDIT_2026-09-12.md;
//   * the file is flushed, closed, read back and compared with the payload,
//     then parsed again, before it is given its final name;
//   * a failed export leaves nothing behind.

#include "k5000/library/Preset.h"
#include "k5000/library/Workspace.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace k5000::library {

enum class ExportOutcome {
    Written,
    TargetExists,      ///< refused: the destination already exists
    NotExportable,     ///< the preset's extent is not known well enough to reproduce
    DirectoryMissing,  ///< the destination directory does not exist
    WriteFailed,       ///< creating, writing, closing or renaming failed
    VerificationFailed ///< what was read back is not what was meant to be written
};

std::string_view toString(ExportOutcome outcome) noexcept;

struct ExportResult {
    ExportOutcome outcome = ExportOutcome::WriteFailed;
    std::filesystem::path target;
    std::string message;

    [[nodiscard]] bool ok() const noexcept { return outcome == ExportOutcome::Written; }
};

/// Write `preset`'s payload to `target`, which must not exist.
[[nodiscard]] ExportResult exportKa1(const Preset& preset, const std::filesystem::path& target);

/// Replace characters that are invalid in Windows file names, strip trailing
/// dots and spaces, and defuse reserved device names (CON, NUL, COM1, ...).
/// Never returns an empty string.
[[nodiscard]] std::string sanitizeFileName(std::string_view name);

/// "A001_Preset Name.KA1" for a preset exported from a bank slot (specification
/// section 10), "Preset Name.KA1" otherwise.
[[nodiscard]] std::string suggestedFileName(const Preset& preset, std::optional<SlotRef> slot = std::nullopt);

struct ExportItem {
    PresetPtr preset;
    std::string fileName;
};

/// Export several presets into `directory`. Items are independent: a refusal
/// for one does not stop the others, and each gets its own result. Two items
/// that map to the same file name do not overwrite each other - the second is
/// refused like any other existing target.
[[nodiscard]] std::vector<ExportResult> exportBatch(const std::vector<ExportItem>& items,
                                                    const std::filesystem::path& directory);

} // namespace k5000::library
