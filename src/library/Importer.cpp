#include "k5000/library/Importer.h"

#include "k5000/sysex/K5000.h"

#include "k5000/core/Sha256.h"
#include "k5000/ka1/Parser.h"
#include "k5000/kaa/Bank.h"
#include "k5000/library/Library.h"

#include <algorithm>
#include <array>
#include <fstream>

namespace k5000::library {
namespace {

namespace fs = std::filesystem;

std::string lowerExtension(const fs::path& path) {
    const auto utf8 = path.extension().u8string();
    std::string ext(utf8.begin(), utf8.end());
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return ext;
}

/// K5000 file types this version recognises but does not read.
std::string_view unsupportedKind(std::string_view ext) noexcept {
    struct Entry {
        std::string_view ext;
        std::string_view what;
    };
    static constexpr std::array<Entry, 6> known{{{".kc1", "Multi (KC1)"},
                                                 {".kca", "Multi bank (KCA)"},
                                                 {".kra", "Arpeggio data (KRA)"},
                                                 {".kb1", "K5000 file (KB1)"},
                                                 {".syx", "SysEx (SYX)"},
                                                 {".img", "Disk image (IMG)"}}};
    for (const Entry& entry : known) {
        if (entry.ext == ext) {
            return entry.what;
        }
    }
    return {};
}

bool isImportable(std::string_view ext) noexcept {
    return ext == ".ka1" || ext == ".kaa" || ext == ".syx";
}

std::string upperFormat(std::string ext) {
    if (!ext.empty() && ext.front() == '.') {
        ext.erase(ext.begin());
    }
    for (char& c : ext) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    return ext.empty() ? std::string("unknown") : ext;
}

enum class ReadStatus { Ok, CannotOpen, TooLarge, ReadError };

ReadStatus readWholeFile(const fs::path& path, std::vector<std::uint8_t>& bytes, std::uintmax_t& size) {
    std::error_code ec;
    size = fs::file_size(path, ec);
    if (ec) {
        return ReadStatus::CannotOpen;
    }
    if (size > kMaxImportFileSize) {
        return ReadStatus::TooLarge;
    }
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return ReadStatus::CannotOpen;
    }
    bytes.resize(static_cast<std::size_t>(size));
    if (size != 0) {
        stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
        if (static_cast<std::uintmax_t>(stream.gcount()) != size) {
            return ReadStatus::ReadError;
        }
    }
    // The file must not have grown while it was being read: one more byte
    // available means what was read is not the whole file.
    if (stream.peek() != std::ifstream::traits_type::eof()) {
        return ReadStatus::ReadError;
    }
    return ReadStatus::Ok;
}

std::string firstDiagnosticMessage(const std::vector<Diagnostic>& diagnostics, std::string fallback) {
    // The most severe diagnostic is the one worth a headline.
    const Diagnostic* worstEntry = nullptr;
    for (const Diagnostic& d : diagnostics) {
        if (worstEntry == nullptr || d.severity > worstEntry->severity) {
            worstEntry = &d;
        }
    }
    return worstEntry != nullptr ? worstEntry->message() : fallback;
}

void importKa1(const fs::path& path, const std::vector<std::uint8_t>& bytes, FileReport& report,
               std::vector<Preset>& presets) {
    ka1::ParseResult parsed = ka1::parse(bytes);
    report.diagnostics = parsed.single.diagnostics;

    if (!parsed.structureKnown) {
        report.outcome = FileOutcome::Rejected;
        report.message = firstDiagnosticMessage(report.diagnostics, "not a readable KA1 single");
        return;
    }

    Preset preset;
    preset.single = std::move(parsed.single);
    preset.sourceFile = path;
    preset.container = ContainerKind::Ka1File;
    preset.structureKnown = true;
    preset.payloadSha256 = toHex(sha256(preset.single.rawPayload));

    report.presetsListed = 1;
    report.presetsUsable = preset.usable() ? 1 : 0;
    if (preset.single.validationState == ValidationState::Valid) {
        report.outcome = FileOutcome::Imported;
        report.message = "1 preset";
    } else {
        report.outcome = FileOutcome::ImportedWithIssues;
        report.message = firstDiagnosticMessage(report.diagnostics, "listed with issues");
        if (!preset.usable()) {
            report.message += " - listed for inspection only";
        }
    }
    presets.push_back(std::move(preset));
}

void importKaa(const fs::path& path, const std::vector<std::uint8_t>& bytes, FileReport& report,
               std::vector<Preset>& presets) {
    const kaa::BankResult parsed = kaa::parseBank(bytes);
    report.diagnostics = parsed.bank.diagnostics;

    if (!parsed.usable) {
        report.outcome = FileOutcome::Rejected;
        report.message = firstDiagnosticMessage(report.diagnostics, "not a readable KAA bank");
        return;
    }

    kaa::ExtractionResult extraction = kaa::extractAll(parsed.bank, bytes);
    report.diagnostics.insert(report.diagnostics.end(), extraction.diagnostics.begin(),
                              extraction.diagnostics.end());
    report.occupiedSlotsFailed = static_cast<int>(extraction.failedSlots.size());

    bool allValid = true;
    int displacedKits = 0;
    for (kaa::ExtractedPatch& patch : extraction.patches) {
        Preset preset;
        preset.single = std::move(patch.single);
        preset.sourceFile = path;
        preset.container = ContainerKind::KaaBank;
        preset.sourceSlot = patch.slot;
        preset.structureKnown = true;
        preset.containerSuspect = extraction.baseAddressSuspect;
        preset.payloadSha256 = toHex(sha256(preset.single.rawPayload));
        allValid = allValid && preset.single.validationState == ValidationState::Valid;
        displacedKits += patch.displacedKitsOffset ? 1 : 0;
        ++report.presetsListed;
        if (preset.usable()) {
            ++report.presetsUsable;
        }
        presets.push_back(std::move(preset));
    }

    const bool clean =
        allValid && displacedKits == 0 && extraction.failedSlots.empty() && !extraction.baseAddressSuspect;
    report.message = std::to_string(report.presetsListed) + " presets";
    if (clean) {
        report.outcome = FileOutcome::Imported;
        return;
    }

    report.outcome = report.presetsListed > 0 ? FileOutcome::ImportedWithIssues : FileOutcome::Rejected;
    if (extraction.baseAddressSuspect) {
        report.message += "; every slot failed its checksum - the bank's base address is suspect, so the "
                          "presets are listed for inspection only";
    } else {
        if (!extraction.failedSlots.empty()) {
            report.message +=
                "; " + std::to_string(extraction.failedSlots.size()) + " occupied slot(s) could not be read";
        }
        if (!allValid) {
            report.message += "; some presets have validation issues";
        }
        if (displacedKits != 0) {
            report.message += "; " + std::to_string(displacedKits) +
                              " preset(s) with wave kits stored away from their header";
        }
    }
}

void importSyx(const fs::path& path, const std::vector<std::uint8_t>& bytes, FileReport& report,
               std::vector<Preset>& presets) {
    // Singles only; Multi dumps are counted and left to the Multi reader.
    const sysex::SplitResult split = sysex::splitFrames(bytes, bytes.size() + 2);
    std::size_t singleDumps = 0;
    std::size_t multiDumps = 0;
    std::size_t other = 0;
    std::string leftovers;
    bool allValid = split.reports.empty() && !split.endsInsideFrame;
    for (const sysex::Frame& frame : split.frames) {
        const sysex::MessageType type = sysex::classify(frame).type;
        if (type == sysex::MessageType::OneMultiDump || type == sysex::MessageType::MultiBlockDump) {
            ++multiDumps;
            continue;
        }
        if (type != sysex::MessageType::OneSingleDump && type != sysex::MessageType::SingleBlockDump) {
            ++other;
            continue;
        }
        ++singleDumps;
        sysex::DecodedSingles decoded = sysex::decodeSingles(frame);
        report.diagnostics.insert(report.diagnostics.end(), decoded.diagnostics.begin(),
                                  decoded.diagnostics.end());
        report.occupiedSlotsFailed += static_cast<int>(decoded.unreadableSlots.size());
        for (const Diagnostic& d : decoded.diagnostics) {
            // Named by its number among the Single dumps: a file may hold several.
            const std::string dump = "; Single dump " + std::to_string(singleDumps) + " (bank " +
                                     sysex::bankLetter(decoded.bank) + ")";
            if (d.code == DiagnosticCode::SysexUnannouncedPatch) {
                leftovers +=
                    dump + " holds one patch more than it announces: the last one (" + d.detail +
                    ") was left out, and slots may be one off. A K5000 does not mark slots 127 and 128 in "
                    "its dumps: if the patch is one of them, receive that slot on its own";
            } else if (d.code == DiagnosticCode::SysexTrailingBytes) {
                leftovers += dump + " holds more than it announces" +
                             (d.detail.empty() ? std::string() : " (" + d.detail + ")") +
                             ": that was left out, and slots may be wrong";
            }
        }
        allValid = allValid && decoded.validationState == ValidationState::Valid;
        for (sysex::DumpSingle& dumped : decoded.singles) {
            if (!dumped.structureKnown) {
                continue;
            }
            Preset preset;
            preset.single = std::move(dumped.single);
            preset.sourceFile = path;
            preset.container = ContainerKind::SyxDump;
            preset.sourceSlot = dumped.slot;
            preset.sourceBank = sysex::bankLetter(decoded.bank);
            preset.structureKnown = true;
            preset.payloadSha256 = toHex(sha256(preset.single.rawPayload));
            ++report.presetsListed;
            if (preset.usable()) {
                ++report.presetsUsable;
            }
            presets.push_back(std::move(preset));
        }
    }
    report.message = std::to_string(report.presetsListed) + " presets from " + std::to_string(singleDumps) +
                     " Single dump(s)";
    if (multiDumps != 0) {
        report.message += "; " + std::to_string(multiDumps) + " Multi dump(s) not listed here";
    }
    if (other != 0) {
        report.message += "; " + std::to_string(other) + " other message(s) ignored";
    }
    if (!split.reports.empty() || split.endsInsideFrame) {
        report.message += "; the file holds incomplete or interrupted messages";
    }
    report.message += leftovers;
    if (singleDumps == 0) {
        report.outcome = multiDumps != 0 ? FileOutcome::UnsupportedFormat : FileOutcome::Rejected;
        if (multiDumps == 0) {
            report.message = "no K5000 Single dump in this file";
        }
        return;
    }
    if (report.occupiedSlotsFailed != 0) {
        report.message += "; " + std::to_string(report.occupiedSlotsFailed) + " slot(s) could not be read";
    }
    report.outcome = allValid && report.occupiedSlotsFailed == 0 ? FileOutcome::Imported
                     : report.presetsListed > 0                  ? FileOutcome::ImportedWithIssues
                                                                 : FileOutcome::Rejected;
}

struct Candidate {
    fs::path path;
    bool fromDirectory = false;
};

/// Returns false when the scan was cancelled. Nothing found in a cancelled
/// scan is imported.
bool collectDirectory(const fs::path& directory, bool recursive, std::vector<Candidate>& candidates,
                      ImportResult& result, const ProgressCallback& progress) {
    std::vector<fs::path> found;
    std::error_code ec;
    std::size_t visited = 0;
    bool cancelled = false;

    // A large or slow tree can take longer to walk than to parse, so the scan
    // itself asks whether to go on. `total` is 0 here: it is not known yet.
    const auto keepGoing = [&](const fs::path& current) {
        if (progress && (visited++ % 32) == 0 && !progress(ImportProgress{0, 0, current})) {
            cancelled = true;
        }
        return !cancelled;
    };

    const auto consider = [&](const fs::directory_entry& entry) {
        std::error_code entryEc;
        if (!entry.is_regular_file(entryEc) || entryEc) {
            return;
        }
        const std::string ext = lowerExtension(entry.path());
        if (isImportable(ext) || !unsupportedKind(ext).empty()) {
            found.push_back(entry.path());
        } else {
            ++result.ignoredFiles;
        }
    };

    if (recursive) {
        fs::recursive_directory_iterator it(directory, fs::directory_options::skip_permission_denied, ec);
        const fs::recursive_directory_iterator end;
        while (!ec && it != end && keepGoing(it->path())) {
            consider(*it);
            it.increment(ec);
        }
    } else {
        fs::directory_iterator it(directory, fs::directory_options::skip_permission_denied, ec);
        const fs::directory_iterator end;
        while (!ec && it != end && keepGoing(it->path())) {
            consider(*it);
            it.increment(ec);
        }
    }

    if (cancelled) {
        return false;
    }

    if (ec) {
        FileReport report;
        report.path = directory;
        report.detectedFormat = "directory";
        report.outcome = FileOutcome::Unreadable;
        report.message = "the directory could not be read completely: " + ec.message();
        result.files.push_back(std::move(report));
    }

    // Directory iteration order is unspecified. Sort so that an import is
    // reproducible and presets arrive in file-name order.
    std::sort(found.begin(), found.end());
    for (fs::path& path : found) {
        candidates.push_back(Candidate{std::move(path), true});
    }
    return true;
}

} // namespace

std::string_view toString(FileOutcome outcome) noexcept {
    switch (outcome) {
    case FileOutcome::Imported:
        return "Imported";
    case FileOutcome::ImportedWithIssues:
        return "Imported with issues";
    case FileOutcome::Rejected:
        return "Rejected";
    case FileOutcome::Unreadable:
        return "Unreadable";
    case FileOutcome::UnsupportedFormat:
        return "Not supported";
    case FileOutcome::AlreadyImported:
        return "Already in library";
    }
    return "Rejected";
}

std::size_t ImportResult::problemCount() const noexcept {
    return static_cast<std::size_t>(
        std::count_if(files.begin(), files.end(), [](const FileReport& f) { return f.hasProblem(); }));
}

FileReport importFile(const fs::path& path, std::vector<Preset>& presets) {
    FileReport report;
    report.path = path;

    const std::string ext = lowerExtension(path);
    report.detectedFormat = upperFormat(ext);

    if (!isImportable(ext)) {
        report.outcome = FileOutcome::UnsupportedFormat;
        const std::string_view kind = unsupportedKind(ext);
        report.message = kind.empty()
                             ? std::string("not a K5000 single (KA1), single bank (KAA) or SysEx (SYX) file")
                             : std::string(kind) + " is not read by this version";
        return report;
    }

    std::vector<std::uint8_t> bytes;
    std::uintmax_t size = 0;
    switch (readWholeFile(path, bytes, size)) {
    case ReadStatus::Ok:
        break;
    case ReadStatus::CannotOpen:
        report.outcome = FileOutcome::Unreadable;
        report.message = "the file could not be opened for reading";
        return report;
    case ReadStatus::ReadError:
        report.outcome = FileOutcome::Unreadable;
        report.message = "the file could not be read completely";
        return report;
    case ReadStatus::TooLarge:
        report.outcome = FileOutcome::Rejected;
        report.message = "the file is " + std::to_string(size) + " bytes, far larger than any " +
                         report.detectedFormat + " file; it was not read";
        return report;
    }

    if (ext == ".kaa") {
        importKaa(path, bytes, report, presets);
    } else if (ext == ".syx") {
        importSyx(path, bytes, report, presets);
    } else {
        importKa1(path, bytes, report, presets);
    }
    return report;
}

ImportResult importPaths(const std::vector<fs::path>& inputs, const ImportOptions& options,
                         const ProgressCallback& progress) {
    ImportResult result;
    std::vector<Candidate> candidates;

    for (const fs::path& input : inputs) {
        std::error_code ec;
        const fs::file_status status = fs::status(input, ec);
        if (ec || !fs::exists(status)) {
            FileReport report;
            report.path = input;
            report.detectedFormat = upperFormat(lowerExtension(input));
            report.outcome = FileOutcome::Unreadable;
            report.message = "the path does not exist or cannot be accessed";
            result.files.push_back(std::move(report));
        } else if (fs::is_directory(status)) {
            if (!collectDirectory(input, options.recursive, candidates, result, progress)) {
                // Cancelled while still looking for files: import none of them.
                result.cancelled = true;
                return result;
            }
        } else {
            candidates.push_back(Candidate{input, false});
        }
    }

    // The same file may be named twice, or be reachable through two inputs.
    std::set<fs::path> seen = options.knownSources;

    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const Candidate& candidate = candidates[i];
        if (progress && !progress(ImportProgress{i, candidates.size(), candidate.path})) {
            result.cancelled = true;
            break;
        }

        const fs::path normalized = normalizedSource(candidate.path);
        if (isImportable(lowerExtension(candidate.path)) && !seen.insert(normalized).second) {
            FileReport report;
            report.path = candidate.path;
            report.detectedFormat = upperFormat(lowerExtension(candidate.path));
            report.outcome = FileOutcome::AlreadyImported;
            report.message = "already in the library - not added again";
            result.files.push_back(std::move(report));
            continue;
        }

        result.files.push_back(importFile(candidate.path, result.presets));
    }

    if (progress && !result.cancelled) {
        progress(ImportProgress{candidates.size(), candidates.size(), {}});
    }
    return result;
}

} // namespace k5000::library
