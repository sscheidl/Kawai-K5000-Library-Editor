#include "k5000/library/DiskImage.h"

#include "FileWrite.h"

#include <algorithm>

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

fat12::ModelResult editableModel(const OpenedImage& opened) {
    if (!opened.usable) {
        fat12::ModelResult refused;
        refused.message =
            opened.message.empty() ? std::string("the image could not be read") : opened.message;
        return refused;
    }
    fat12::ParseResult parsed;
    parsed.image = opened.image;
    parsed.usable = opened.usable;
    return fat12::modelFromImage(opened.bytes, parsed);
}

EditStart startEditing(const OpenedImage& opened) {
    EditStart start;
    fat12::ModelResult model = editableModel(opened);
    if (!model.ok) {
        start.message = model.message;
        return start;
    }
    fat12::BuildResult built = fat12::build(model.model);
    if (!built.ok) {
        start.message = built.message;
        return start;
    }
    start.edit.model = std::move(model.model);
    start.edit.bytes = std::move(built.bytes);
    start.ok = true;
    if (model.deletedEntries != 0) {
        start.notice = "editing will not carry over the remains of " + std::to_string(model.deletedEntries) +
                       " deleted entr" + (model.deletedEntries == 1 ? "y" : "ies");
    }
    return start;
}

EditResult applyEdit(ImageEdit& edit, const std::function<std::string(fat12::ImageModel&)>& change) {
    EditResult outcome;
    fat12::ImageModel next = edit.model;
    outcome.message = change(next);
    if (!outcome.message.empty()) {
        return outcome;
    }
    fat12::BuildResult built = fat12::build(next);
    if (!built.ok) {
        outcome.message = built.message;
        return outcome;
    }
    edit.model = std::move(next);
    edit.bytes = std::move(built.bytes);
    outcome.ok = true;
    outcome.message = built.message;
    return outcome;
}

EditResult readFileForImage(const fs::path& path, std::vector<std::uint8_t>& data) {
    EditResult outcome;
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) {
        outcome.message = "not a readable file";
        return outcome;
    }
    const auto size = fs::file_size(path, ec);
    if (ec) {
        outcome.message = "the file could not be opened";
        return outcome;
    }
    if (size > kMaxImageFileSize) {
        outcome.message = "the file is " + std::to_string(size) + " bytes, more than a 1.44 MB disk holds";
        return outcome;
    }
    if (!readBack(path, data) || data.size() != size) {
        outcome.message = "the file could not be read completely";
        data.clear();
        return outcome;
    }
    outcome.ok = true;
    return outcome;
}

EditResult addFile(ImageEdit& edit, const fat12::ShortName& name, std::vector<std::uint8_t> data,
                   std::uint16_t dosTime, std::uint16_t dosDate) {
    return applyEdit(edit, [&](fat12::ImageModel& model) -> std::string {
        for (const fat12::ModelFile& existing : model.files) {
            if (existing.name == name) {
                return "the image already has a file named \"" + fat12::displayShortName(name) +
                       "\" - nothing was replaced; use Replace";
            }
        }
        fat12::ModelFile file;
        file.name = name;
        file.data = std::move(data);
        file.time = dosTime;
        file.date = dosDate;
        model.files.push_back(std::move(file));
        return fat12::checkModel(model);
    });
}

EditResult replaceFile(ImageEdit& edit, std::size_t index, std::vector<std::uint8_t> data,
                       std::uint16_t dosTime, std::uint16_t dosDate) {
    return applyEdit(edit, [&](fat12::ImageModel& model) -> std::string {
        if (index >= model.files.size()) {
            return "no such file";
        }
        model.files[index].data = std::move(data);
        model.files[index].time = dosTime;
        model.files[index].date = dosDate;
        return fat12::checkModel(model);
    });
}

EditResult renameFile(ImageEdit& edit, std::size_t index, const fat12::ShortName& name) {
    return applyEdit(edit, [&](fat12::ImageModel& model) -> std::string {
        if (index >= model.files.size()) {
            return "no such file";
        }
        for (std::size_t i = 0; i < model.files.size(); ++i) {
            if (i != index && model.files[i].name == name) {
                return "the image already has a file named \"" + fat12::displayShortName(name) + "\"";
            }
        }
        model.files[index].name = name;
        // The name-case flags described the old name; the new one is stored
        // exactly as given.
        model.files[index].extra[0] = 0;
        return fat12::checkModel(model);
    });
}

EditResult removeFiles(ImageEdit& edit, std::vector<std::size_t> indexes) {
    return applyEdit(edit, [&](fat12::ImageModel& model) -> std::string {
        std::sort(indexes.begin(), indexes.end());
        indexes.erase(std::unique(indexes.begin(), indexes.end()), indexes.end());
        if (indexes.empty() || indexes.back() >= model.files.size()) {
            return "no such file";
        }
        for (auto it = indexes.rbegin(); it != indexes.rend(); ++it) {
            model.files.erase(model.files.begin() + static_cast<std::ptrdiff_t>(*it));
            if (*it < model.labelPosition) {
                --model.labelPosition; // the label keeps its place among the remaining files
            }
        }
        return {};
    });
}

ExportResult saveImageAs(const ImageEdit& edit, const fs::path& target) {
    std::string ext = target.extension().string();
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    if (ext != ".img" && ext != ".ima") {
        return result(ExportOutcome::NotExportable, target, "a disk image must be saved as .img or .ima");
    }
    // Build once more from the model, independently of the cached bytes, and
    // insist they agree: the file written is exactly the state shown.
    const fat12::BuildResult built = fat12::build(edit.model);
    if (!built.ok || built.bytes != edit.bytes) {
        return result(ExportOutcome::VerificationFailed, target,
                      built.ok ? "the image on screen and the model disagree - nothing was saved"
                               : built.message);
    }
    return writeNewFileExactly(built.bytes, target);
}

std::pair<std::uint16_t, std::uint16_t> dosDateTime(int year, int month, int day, int hour, int minute,
                                                    int second) noexcept {
    if (year < 1980 || year > 2107) {
        return {0x0021, 0}; // 1980-01-01 00:00
    }
    const auto date = static_cast<std::uint16_t>(((year - 1980) << 9) | (month << 5) | day);
    const auto time = static_cast<std::uint16_t>((hour << 11) | (minute << 5) | (second / 2));
    return {date, time};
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
