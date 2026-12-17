#include "k5000/library/Exporter.h"

#include "k5000/ka1/Parser.h"

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <fstream>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace k5000::library {
namespace {

namespace fs = std::filesystem;

/// Create `path` for binary writing, failing if anything already has that name.
std::FILE* createExclusive(const fs::path& path) {
#if defined(_WIN32)
    std::FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"wbx") != 0) {
        return nullptr;
    }
    return file;
#else
    return std::fopen(path.c_str(), "wbx");
#endif
}

enum class RenameStatus { Ok, TargetExists, Failed };

/// Give `from` the name `to` only if nothing is called `to`. The check and the
/// rename are one operation in the file system, so no other process can slip a
/// file in between.
RenameStatus renameNoReplace(const fs::path& from, const fs::path& to) {
#if defined(_WIN32)
    // Without MOVEFILE_REPLACE_EXISTING, MoveFileEx fails if the target exists.
    if (MoveFileExW(from.c_str(), to.c_str(), 0) != 0) {
        return RenameStatus::Ok;
    }
    const DWORD error = GetLastError();
    return (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS) ? RenameStatus::TargetExists
                                                                         : RenameStatus::Failed;
#else
#if defined(__linux__) && defined(RENAME_NOREPLACE)
    if (::renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0) {
        return RenameStatus::Ok;
    }
    if (errno == EEXIST) {
        return RenameStatus::TargetExists;
    }
    // Not every file system implements renameat2; fall through to link().
#endif
    // link() refuses an existing target atomically. The temporary name is
    // removed afterwards; if that fails the export still succeeded.
    if (::link(from.c_str(), to.c_str()) == 0) {
        ::unlink(from.c_str());
        return RenameStatus::Ok;
    }
    return errno == EEXIST ? RenameStatus::TargetExists : RenameStatus::Failed;
#endif
}

fs::path temporaryName(const fs::path& target) {
    static std::atomic<unsigned> counter{0};
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path name = target;
    name += ".partial-" + std::to_string(static_cast<unsigned long long>(ticks) % 1000000007ULL) + "-" +
            std::to_string(counter.fetch_add(1));
    return name;
}

bool readBack(const fs::path& path, std::vector<std::uint8_t>& bytes) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return false;
    }
    bytes.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    return !stream.bad();
}

void removeQuietly(const fs::path& path) {
    std::error_code ec;
    fs::remove(path, ec);
}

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
    }
    return "Write failed";
}

ExportResult exportKa1(const Preset& preset, const fs::path& target) {
    if (!preset.usable()) {
        return result(
            ExportOutcome::NotExportable, target,
            "the preset's structure is unknown or damaged, so its exact bytes cannot be reproduced");
    }
    const std::vector<std::uint8_t>& payload = preset.single.rawPayload;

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
    std::FILE* file = createExclusive(temporary);
    if (file == nullptr) {
        return result(ExportOutcome::WriteFailed, target, "the output file could not be created");
    }
    const std::size_t written = std::fwrite(payload.data(), 1, payload.size(), file);
    const bool flushed = std::fflush(file) == 0;
    // fclose is checked too: buffered data can still fail on close.
    const bool closed = std::fclose(file) == 0;
    if (written != payload.size() || !flushed || !closed) {
        removeQuietly(temporary);
        return result(ExportOutcome::WriteFailed, target,
                      "writing the output file failed (disk full or removed?)");
    }

    // The bytes on disk must be the bytes that were imported...
    std::vector<std::uint8_t> onDisk;
    if (!readBack(temporary, onDisk) || onDisk != payload) {
        removeQuietly(temporary);
        return result(ExportOutcome::VerificationFailed, target,
                      "the file read back from disk differs from the preset - nothing was kept");
    }
    // ...and must read as the same patch (specification section 25).
    const ka1::ParseResult reparsed = ka1::parse(onDisk);
    if (!reparsed.structureKnown || reparsed.single.structuralSize != preset.single.structuralSize ||
        reparsed.single.validationState != preset.single.validationState ||
        reparsed.single.rawName != preset.single.rawName) {
        removeQuietly(temporary);
        return result(ExportOutcome::VerificationFailed, target,
                      "the written file does not parse as the same preset - nothing was kept");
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
