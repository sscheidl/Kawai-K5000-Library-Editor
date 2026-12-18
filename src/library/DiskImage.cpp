#include "k5000/library/DiskImage.h"

#include "FileWrite.h"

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

std::string firstProblem(const fat12::FileEntry& file) {
    for (const Diagnostic& d : file.diagnostics) {
        if (d.severity != ValidationState::Valid) {
            return d.message();
        }
    }
    return "the file's cluster chain is not consistent";
}

} // namespace

OpenedImage openImage(const fs::path& path) {
    OpenedImage opened;
    opened.path = path;
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec) {
        opened.message = "the image file could not be opened";
        return opened;
    }
    if (size > 2 * fat12::kImageSize) {
        opened.message = "the file is " + std::to_string(size) +
                         " bytes, far larger than a 1.44 MB floppy image; it "
                         "was not read";
        return opened;
    }
    if (!readBack(path, opened.bytes) || opened.bytes.size() != size) {
        opened.message = "the image file could not be read completely";
        opened.bytes.clear();
        return opened;
    }
    try {
        fat12::ParseResult parsed = fat12::parse(opened.bytes);
        opened.image = std::move(parsed.image);
        opened.usable = parsed.usable;
    } catch (const std::exception&) {
        // The reader's work is bounded by the image size, so this should not
        // happen; if it does (out of memory), the image is refused, not the
        // application brought down.
        opened.image = {};
        opened.usable = false;
        opened.message = "the image could not be processed";
        return opened;
    }
    if (!opened.usable) {
        opened.message = opened.image.diagnostics.empty() ? std::string("not a readable 1.44 MB FAT12 image")
                                                          : opened.image.diagnostics.front().message();
    }
    return opened;
}

ExportResult writeNewFileExactly(const std::vector<std::uint8_t>& bytes, const fs::path& target) {
    std::error_code ec;
    const fs::path directory = target.has_parent_path() ? target.parent_path() : fs::path(".");
    if (!fs::is_directory(directory, ec) || ec) {
        return result(ExportOutcome::DirectoryMissing, target, "the destination directory does not exist");
    }
    if (fs::exists(fs::symlink_status(target, ec))) {
        return result(ExportOutcome::TargetExists, target,
                      "a file with this name already exists - it was not overwritten");
    }
    const fs::path temporary = temporaryName(target);
    if (!writeNewFile(temporary, bytes)) {
        return result(ExportOutcome::WriteFailed, target,
                      "the output file could not be created or written (disk full or removed?)");
    }
    std::vector<std::uint8_t> onDisk;
    if (!readBack(temporary, onDisk) || onDisk != bytes) {
        removeQuietly(temporary);
        return result(ExportOutcome::VerificationFailed, target,
                      "the file read back from disk differs from what was written - nothing was kept");
    }
    switch (renameNoReplace(temporary, target)) {
    case RenameStatus::Ok:
        return result(ExportOutcome::Written, target, std::to_string(bytes.size()) + " bytes, verified");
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

std::vector<ExportResult> extractImageFiles(const OpenedImage& opened,
                                            const std::vector<const fat12::FileEntry*>& files,
                                            const fs::path& directory, bool keepFolders) {
    std::vector<ExportResult> results;
    std::error_code dirError;
    const bool destinationExists = fs::is_directory(directory, dirError) && !dirError;
    for (const fat12::FileEntry* file : files) {
        if (file == nullptr || file->directory) {
            continue;
        }
        if (!destinationExists) {
            // The destination is the caller's choice; only the image's own
            // folders are created below it.
            results.push_back(result(ExportOutcome::DirectoryMissing,
                                     directory / sanitizeFileName(file->name),
                                     "the destination directory does not exist"));
            continue;
        }
        // Each path component is an 8.3 name made safe; none can climb out of
        // `directory` ("." and ".." entries are never listed as files).
        fs::path target = directory;
        if (keepFolders) {
            std::string path = file->path;
            std::size_t start = 0;
            for (std::size_t slash = path.find('/'); slash != std::string::npos;
                 slash = path.find('/', start)) {
                target /= sanitizeFileName(path.substr(start, slash - start));
                start = slash + 1;
            }
        }
        target /= sanitizeFileName(file->name);

        if (!opened.usable || !file->extractable()) {
            results.push_back(result(ExportOutcome::NotExportable, target, firstProblem(*file)));
            continue;
        }
        const auto data = fat12::readFile(opened.bytes, *file);
        if (!data) {
            results.push_back(result(ExportOutcome::NotExportable, target, firstProblem(*file)));
            continue;
        }
        // Create missing folders, and take back the ones created here if the
        // file is not written after all, so a refusal leaves nothing behind.
        std::vector<fs::path> created;
        std::error_code ec;
        for (fs::path folder = target.parent_path();
             !folder.empty() && folder != directory && !fs::exists(folder, ec);
             folder = folder.parent_path()) {
            created.push_back(folder);
        }
        fs::create_directories(target.parent_path(), ec);
        ExportResult written = writeNewFileExactly(*data, target);
        if (!written.ok()) {
            for (const fs::path& folder : created) { // deepest first
                fs::remove(folder, ec);              // only removes it if empty
            }
        }
        results.push_back(std::move(written));
    }
    return results;
}

std::vector<ExportResult> extractAllImageFiles(const OpenedImage& opened, const fs::path& directory) {
    std::vector<const fat12::FileEntry*> files;
    for (const fat12::FileEntry& file : opened.image.files) {
        if (!file.directory) {
            files.push_back(&file);
        }
    }
    return extractImageFiles(opened, files, directory, true);
}

} // namespace k5000::library
