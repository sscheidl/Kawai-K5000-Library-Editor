#include "k5000/library/Exporter.h"

#include "k5000/ka1/Parser.h"
#include "k5000/ka1/Writer.h"

#include "FileWrite.h"

#include <array>
#include <cstdio>

namespace k5000::library {
namespace {

namespace fs = std::filesystem;
using namespace detail;

ExportResult result(ExportOutcome outcome, const fs::path& target, std::string message) {
    ExportResult r;
    r.outcome = outcome;
    r.target = target;
    r.message = std::move(message);
    return r;
}

} // namespace

std::string_view toString(ExportOutcome outcome) noexcept {
    switch (outcome) {
    case ExportOutcome::Written:
        return "Written";
    case ExportOutcome::TargetExists:
        return "File exists";
    case ExportOutcome::NotExportable:
        return "Not exportable";
    case ExportOutcome::DirectoryMissing:
        return "Directory missing";
    case ExportOutcome::WriteFailed:
        return "Write failed";
    case ExportOutcome::VerificationFailed:
        return "Verification failed";
    case ExportOutcome::InvalidName:
        return "Invalid name";
    }
    return "Write failed";
}

namespace {

/// Write `payload` to the new file `target` and verify it: read back byte for
/// byte, then parsed as a Valid-or-as-before patch with the expected name.
ExportResult writeVerified(const std::vector<std::uint8_t>& payload, const fs::path& target,
                           std::size_t expectedSize, ValidationState expectedState,
                           const ka1::RawName& expectedName) {
    std::error_code ec;
    const fs::path directory = target.has_parent_path() ? target.parent_path() : fs::path(".");
    if (!fs::is_directory(directory, ec) || ec) {
        return result(ExportOutcome::DirectoryMissing, target, "the destination directory does not exist");
    }
    // Early, friendly refusal. The authoritative check is the no-replace
    // rename at the end.
    if (fs::exists(fs::symlink_status(target, ec))) {
        return result(ExportOutcome::TargetExists, target,
                      "a file with this name already exists - it was not overwritten");
    }

    const fs::path temporary = temporaryName(target);
    if (!writeNewFile(temporary, payload)) {
        return result(ExportOutcome::WriteFailed, target,
                      "the output file could not be created or written (disk full or removed?)");
    }

    // The bytes on disk must be the bytes that were meant...
    std::vector<std::uint8_t> onDisk;
    if (!readBack(temporary, onDisk) || onDisk != payload) {
        removeQuietly(temporary);
        return result(ExportOutcome::VerificationFailed, target,
                      "the file read back from disk differs from the preset - nothing was kept");
    }
    // ...and must read as the intended patch (specification section 25).
    const ka1::ParseResult reparsed = ka1::parse(onDisk);
    if (!reparsed.structureKnown || reparsed.single.structuralSize != expectedSize ||
        reparsed.single.validationState != expectedState || reparsed.single.rawName != expectedName) {
        removeQuietly(temporary);
        return result(ExportOutcome::VerificationFailed, target,
                      "the written file does not parse as the intended preset - nothing was kept");
    }

    switch (renameNoReplace(temporary, target)) {
    case RenameStatus::Ok:
        return result(ExportOutcome::Written, target, std::to_string(payload.size()) + " bytes, verified");
    case RenameStatus::TargetExists:
        removeQuietly(temporary);
        return result(ExportOutcome::TargetExists, target,
                      "a file with this name already exists - it was not overwritten");
    case RenameStatus::Failed:
        break;
    }
    removeQuietly(temporary);
    return result(ExportOutcome::WriteFailed, target, "the output file could not be given its final name");
}

std::optional<ExportResult> refuseUnexportable(const Preset& preset, const fs::path& target) {
    if (preset.sourceState != SourceState::Present) {
        return result(ExportOutcome::NotExportable, target,
                      "the preset's source is missing or has changed since the project was saved - only its "
                      "reference is known");
    }
    if (!preset.usable()) {
        return result(
            ExportOutcome::NotExportable, target,
            "the preset's structure is unknown or damaged, so its exact bytes cannot be reproduced");
    }
    return std::nullopt;
}

} // namespace

ExportResult exportKa1(const Preset& preset, const fs::path& target) {
    if (auto refusal = refuseUnexportable(preset, target)) {
        return *refusal;
    }
    return writeVerified(preset.single.rawPayload, target, preset.single.structuralSize,
                         preset.single.validationState, preset.single.rawName);
}

ExportResult exportRenamedKa1(const Preset& preset, std::string_view newName, const fs::path& target) {
    if (auto refusal = refuseUnexportable(preset, target)) {
        return *refusal;
    }
    // The copy must be importable again, and the importer recognises a single
    // by its extension alone.
    std::string extension = target.extension().string();
    for (char& c : extension) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    if (extension != ".KA1") {
        return result(ExportOutcome::NotExportable, target, "a renamed copy must be saved as a .KA1 file");
    }
    std::string error;
    const auto raw = ka1::encodeName(newName, &error);
    if (!raw) {
        return result(ExportOutcome::InvalidName, target, error);
    }
    const ka1::RenameResult renamed = ka1::rename(preset.single.rawPayload, *raw);
    switch (renamed.outcome) {
    case ka1::RenameOutcome::Renamed:
        break;
    case ka1::RenameOutcome::InvalidName:
        return result(ExportOutcome::InvalidName, target, renamed.message);
    case ka1::RenameOutcome::NotRenamable:
        return result(ExportOutcome::NotExportable, target, renamed.message);
    case ka1::RenameOutcome::VerificationFailed:
        return result(ExportOutcome::VerificationFailed, target, renamed.message);
    }
    return writeVerified(renamed.payload, target, preset.single.structuralSize, ValidationState::Valid, *raw);
}

std::string sanitizeFileName(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    for (const char c : name) {
        const bool invalid = c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' ||
                             c == '|' || c == '?' || c == '*' || static_cast<unsigned char>(c) < 0x20 ||
                             static_cast<unsigned char>(c) >= 0x7F;
        out.push_back(invalid ? '_' : c);
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) {
        out.pop_back();
    }
    while (!out.empty() && out.front() == ' ') {
        out.erase(out.begin());
    }
    if (out.empty()) {
        return "unnamed";
    }

    // Windows reserves these names with or without an extension.
    std::string stem = out.substr(0, out.find('.'));
    for (char& c : stem) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    static constexpr std::array<std::string_view, 22> reserved{
        "CON",  "PRN",  "AUX",  "NUL",  "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7",
        "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};
    for (const std::string_view name_ : reserved) {
        if (stem == name_) {
            out.insert(out.begin(), '_');
            break;
        }
    }
    return out;
}

std::string suggestedFileName(const Preset& preset, std::optional<SlotRef> slot) {
    std::string name = sanitizeFileName(preset.single.trimmedName());
    if (slot) {
        name = slot->label() + "_" + name;
    }
    return name + ".KA1";
}

std::vector<ExportResult> exportBatch(const std::vector<ExportItem>& items, const fs::path& directory) {
    std::vector<ExportResult> results;
    results.reserve(items.size());
    for (const ExportItem& item : items) {
        const fs::path target = directory / fs::path(item.fileName);
        if (!item.preset) {
            results.push_back(result(ExportOutcome::NotExportable, target, "no preset"));
            continue;
        }
        results.push_back(exportKa1(*item.preset, target));
    }
    return results;
}

} // namespace k5000::library
