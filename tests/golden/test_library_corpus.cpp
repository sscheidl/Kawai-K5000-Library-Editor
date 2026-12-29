// Golden tests of the offline library (stage E1/E2a) against the private
// reference corpus.
//
// test_corpus.cpp proves the parsers on real files. This file proves what the
// application builds on top of them: the importer, the Library, the byte-exact
// exporter and the project file. Until now every one of those had only met
// synthetic fixtures built from the same layout constants the parser uses
// (docs/STATUS_2026-12-17_E0.md, "Risks"), which cannot reveal a wrong constant
// or a plumbing error that only real data exercises.
//
// The corpus is opened READ-ONLY and never committed (docs/OPEN_QUESTIONS.md
// Q2). Everything this file writes goes to a TempDir. Without a configured
// corpus every test skips with an explanation.

#include "TempDir.h"
#include "k5000/core/CommandStack.h"
#include "k5000/core/Sha256.h"
#include "k5000/ka1/Parser.h"
#include "k5000/kaa/Bank.h"
#include "k5000/library/Exporter.h"
#include "k5000/library/Importer.h"
#include "k5000/library/Library.h"
#include "k5000/library/Project.h"
#include "k5000/library/Workspace.h"
#include "k5000/sysex/K5000.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

using namespace k5000;
using namespace k5000::library;
using k5000::test::readAll;
using k5000::test::TempDir;

namespace {

namespace fs = std::filesystem;

#ifndef K5000_REFERENCE_CORPUS_DIR
#define K5000_REFERENCE_CORPUS_DIR ""
#endif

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

/// The corpus as seen by a walk written here, not by the importer's own scan,
/// so that the importer's file discovery is checked rather than trusted.
struct Walk {
    fs::path root;
    bool configured = false;
    std::string reason;

    std::vector<fs::path> ka1;
    std::vector<fs::path> kaa;
    std::vector<fs::path> syx;         ///< read for Single dumps since stage E4
    std::vector<fs::path> unsupported; ///< K5000 types this version does not read
    std::size_t other = 0;             ///< everything else, which the importer ignores
};

const Walk& walk() {
    static const Walk loaded = [] {
        Walk result;
        result.root = K5000_REFERENCE_CORPUS_DIR;
        if (result.root.empty()) {
            result.reason = "K5000_REFERENCE_CORPUS is not set. Configure with "
                            "-DK5000_REFERENCE_CORPUS=<path to an extracted corpus directory> "
                            "to enable the golden tests.";
            return result;
        }
        std::error_code ec;
        if (!fs::is_directory(result.root, ec)) {
            result.reason = "K5000_REFERENCE_CORPUS does not point at a directory: " + result.root.string();
            return result;
        }

        static const std::set<std::string> unsupported{".kc1", ".kca", ".kra", ".kb1", ".img"};
        for (auto it = fs::recursive_directory_iterator(result.root,
                                                        fs::directory_options::skip_permission_denied, ec);
             it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec || !it->is_regular_file(ec)) {
                continue;
            }
            const std::string ext = lowerExtension(it->path());
            if (ext == ".ka1") {
                result.ka1.push_back(it->path());
            } else if (ext == ".kaa") {
                result.kaa.push_back(it->path());
            } else if (ext == ".syx") {
                result.syx.push_back(it->path());
            } else if (unsupported.count(ext) != 0) {
                result.unsupported.push_back(it->path());
            } else {
                ++result.other;
            }
        }

        if (result.ka1.empty() && result.kaa.empty()) {
            result.reason = "No .KA1 or .KAA files found under " + result.root.string() +
                            " (the corpus may still be inside an archive).";
            return result;
        }
        result.configured = true;
        return result;
    }();
    return loaded;
}

/// The 2026-08-23 corpus every figure in docs/FORMAT_NOTES.md and the audit
/// was measured on. Exact figures are pinned only when this is the corpus.
bool isSurveyedCorpus(const Walk& w) {
    return w.ka1.size() == 963 && w.kaa.size() == 76;
}

/// One import of the whole corpus, the way the application does it: the
/// directory is handed to importPaths and the presets go into a Library.
struct Imported {
    ImportResult result;
    Library library;
};

const Imported& imported() {
    static const Imported loaded = [] {
        Imported result;
        result.result = importPaths({walk().root});
        result.library.add(result.result.presets);
        return result;
    }();
    return loaded;
}

#define REQUIRE_CORPUS()                                                                                     \
    do {                                                                                                     \
        if (!walk().configured) {                                                                            \
            SKIP(walk().reason);                                                                             \
        }                                                                                                    \
    } while (false)

struct Snapshot {
    fs::path path;
    std::uintmax_t size;
    fs::file_time_type modified;
};

std::vector<Snapshot> snapshotSources(const Walk& w) {
    std::vector<Snapshot> result;
    for (const auto* list : {&w.ka1, &w.kaa, &w.syx, &w.unsupported}) {
        for (const fs::path& path : *list) {
            std::error_code ec;
            const auto size = fs::file_size(path, ec);
            const auto modified = fs::last_write_time(path, ec);
            if (!ec) {
                result.push_back({path, size, modified});
            }
        }
    }
    return result;
}

std::vector<std::tuple<std::string, ValidationState>> hashesAndStates(const std::vector<PresetPtr>& presets) {
    std::vector<std::tuple<std::string, ValidationState>> result;
    result.reserve(presets.size());
    for (const PresetPtr& preset : presets) {
        result.emplace_back(preset->payloadSha256, preset->single.validationState);
    }
    std::sort(result.begin(), result.end());
    return result;
}

std::vector<PresetPtr> usablePresets(const Library& library) {
    std::vector<PresetPtr> result;
    for (const PresetPtr& preset : library.presets()) {
        if (preset->usable()) {
            result.push_back(preset);
        }
    }
    return result;
}

std::string numbered(std::size_t index, const Preset& preset) {
    char prefix[16];
    std::snprintf(prefix, sizeof prefix, "%05zu_", index);
    return prefix + suggestedFileName(preset);
}

} // namespace

TEST_CASE("library corpus: every K5000 file gets exactly one report", "[golden][library][import]") {
    REQUIRE_CORPUS();
    const Walk& w = walk();
    const ImportResult& r = imported().result;

    CHECK_FALSE(r.cancelled);

    std::map<fs::path, int> reportsPerFile;
    std::map<FileOutcome, int> outcomes;
    for (const FileReport& report : r.files) {
        ++reportsPerFile[report.path];
        ++outcomes[report.outcome];
        if (report.outcome == FileOutcome::Unreadable || report.outcome == FileOutcome::AlreadyImported) {
            WARN(report.path.string() << ": " << toString(report.outcome) << " - " << report.message);
        }
    }

    INFO("KA1 " << w.ka1.size() << "  KAA " << w.kaa.size() << "  unsupported " << w.unsupported.size()
                << "  other " << w.other << "  |  reports " << r.files.size() << "  imported "
                << outcomes[FileOutcome::Imported] << "  with issues "
                << outcomes[FileOutcome::ImportedWithIssues] << "  rejected "
                << outcomes[FileOutcome::Rejected] << "  unsupported "
                << outcomes[FileOutcome::UnsupportedFormat] << "  ignored " << r.ignoredFiles);

    // Nothing the walk found is missing from the report, nothing is there twice,
    // and nothing appears that the walk did not find.
    std::size_t expectedReports = 0;
    for (const auto* list : {&w.ka1, &w.kaa, &w.syx, &w.unsupported}) {
        for (const fs::path& path : *list) {
            ++expectedReports;
            INFO(path.string());
            CHECK(reportsPerFile[path] == 1);
        }
    }
    CHECK(r.files.size() == expectedReports);

    // A first import of a directory never finds a file unreadable or already present.
    CHECK(outcomes[FileOutcome::Unreadable] == 0);
    CHECK(outcomes[FileOutcome::AlreadyImported] == 0);

    // Every other K5000 type is reported as not supported, and only those. A
    // .SYX file is read; one that holds only Multi dumps is reported as not
    // supported too, and is counted apart.
    int syxUnsupported = 0;
    for (const FileReport& report : r.files) {
        if (report.outcome == FileOutcome::UnsupportedFormat && lowerExtension(report.path) == ".syx") {
            ++syxUnsupported;
        }
    }
    WARN("SYX files: " << w.syx.size()
                       << ", of which only Multi dumps (not imported as Singles): " << syxUnsupported);
    CHECK(outcomes[FileOutcome::UnsupportedFormat] - syxUnsupported ==
          static_cast<int>(w.unsupported.size()));
    CHECK(r.ignoredFiles == w.other);
}

TEST_CASE("library corpus: every preset holds exactly the bytes of its source",
          "[golden][library][preservation]") {
    REQUIRE_CORPUS();
    const Walk& w = walk();
    const Imported& imp = imported();

    // Expected preset counts, from the parsers directly.
    std::size_t expectedKa1 = 0;
    for (const fs::path& path : w.ka1) {
        expectedKa1 += ka1::parse(readAll(path)).structureKnown ? 1 : 0;
    }
    std::size_t expectedKaa = 0;
    for (const fs::path& path : w.kaa) {
        const auto parsed = kaa::parseBank(readAll(path));
        if (parsed.usable) {
            expectedKaa += static_cast<std::size_t>(parsed.bank.occupiedSlotCount());
        }
    }

    std::size_t expectedSyx = 0;
    for (const fs::path& path : w.syx) {
        const auto bytes = readAll(path);
        for (const auto& frame : sysex::splitFrames(bytes, bytes.size() + 2).frames) {
            for (const auto& single : sysex::decodeSingles(frame).singles) {
                expectedSyx += single.structureKnown ? 1 : 0;
            }
        }
    }

    std::map<fs::path, std::vector<std::uint8_t>> files;
    const auto bytesOf = [&files](const fs::path& path) -> const std::vector<std::uint8_t>& {
        auto it = files.find(path);
        if (it == files.end()) {
            it = files.emplace(path, readAll(path)).first;
        }
        return it->second;
    };

    std::size_t fromKa1 = 0;
    std::size_t fromKaa = 0;
    std::size_t fromSyx = 0;
    std::size_t hashMismatch = 0;
    std::size_t notInSource = 0;
    std::size_t inTwoRuns = 0;
    std::set<std::pair<fs::path, int>> slotsSeen;
    std::set<std::uint64_t> ids;

    for (const PresetPtr& preset : imp.library.presets()) {
        const auto& payload = preset->single.rawPayload;
        const auto& source = bytesOf(preset->sourceFile);
        ids.insert(preset->id);

        CHECK(preset->sourceState == SourceState::Present);
        CHECK(preset->structureKnown);
        CHECK(payload.size() == preset->single.structuralSize);

        if (preset->payloadSha256 != toHex(sha256(payload))) {
            ++hashMismatch;
        }

        if (preset->container == ContainerKind::Ka1File) {
            ++fromKa1;
            CHECK_FALSE(preset->sourceSlot.has_value());
            // A loose single's payload is the start of its file, byte for byte.
            const bool prefix =
                payload.size() <= source.size() && std::equal(payload.begin(), payload.end(), source.begin());
            if (!prefix) {
                ++notInSource;
                WARN(preset->sourceFile.string() << ": payload is not the start of the file");
            }
        } else if (preset->container == ContainerKind::SyxDump) {
            ++fromSyx;
            REQUIRE(preset->sourceSlot.has_value());
            // A dump may hold the same slot more than once, so no uniqueness
            // check; the payload must occur in the file as one run.
            if (std::search(source.begin(), source.end(), payload.begin(), payload.end()) == source.end()) {
                ++notInSource;
                WARN(preset->sourceFile.string() << ": SysEx payload does not occur in the file");
            }
        } else {
            ++fromKaa;
            REQUIRE(preset->sourceSlot.has_value());
            CHECK(*preset->sourceSlot >= 0);
            CHECK(*preset->sourceSlot < kaa::kSlotCount);
            CHECK(slotsSeen.insert({preset->sourceFile, *preset->sourceSlot}).second);
            // Located without the extractor's offsets: the payload must occur in
            // the bank file as one contiguous run - or, in the few slots whose
            // wave kits lie away from their header, as header and kits apart.
            const auto occurs = [&source](auto from, auto to) {
                return std::search(source.begin(), source.end(), from, to) != source.end();
            };
            if (occurs(payload.begin(), payload.end())) {
                continue;
            }
            const auto kits =
                payload.begin() + static_cast<std::ptrdiff_t>(ka1::patchSize(preset->single.sourceCount, 0));
            if (preset->single.validationState == ValidationState::Valid && kits != payload.end() &&
                occurs(payload.begin(), kits) && occurs(kits, payload.end())) {
                ++inTwoRuns;
            } else {
                ++notInSource;
                WARN(preset->sourceFile.string()
                     << " slot " << *preset->sourceSlot + 1 << ": payload does not occur in the bank file");
            }
        }
    }

    INFO("presets from KA1 " << fromKa1 << " (expected " << expectedKa1 << ")  from KAA " << fromKaa
                             << " (expected " << expectedKaa << ")");
    CHECK(fromKa1 == expectedKa1);
    CHECK(fromKaa == expectedKaa);
    CHECK(fromSyx == expectedSyx);
    CHECK(imp.library.size() == imp.result.presets.size());
    CHECK(ids.size() == imp.library.size()); // every entry got its own id
    CHECK(ids.count(0) == 0);
    CHECK(hashMismatch == 0);
    CHECK(notInSource == 0);
    // Four slots are read that way; two of their presets also exist in one piece
    // elsewhere in the same bank file.
    if (isSurveyedCorpus(w)) {
        CHECK(inTwoRuns == 2);
    }
}

TEST_CASE("library corpus: payload hashes agree with the independently generated manifest",
          "[golden][library][manifest]") {
    REQUIRE_CORPUS();
    const Walk& w = walk();

    // testdata/REFERENCE_MANIFEST.csv was hashed by Python's hashlib
    // (tools/research/make_manifest.py). For a loose single whose payload is
    // the whole file, the library's SHA-256 must be one of those hashes - an
    // independent check of k5000::sha256 and of the bytes it was given.
    const fs::path manifestPath = fs::path(K5000_FIXTURE_DIR) / ".." / "REFERENCE_MANIFEST.csv";
    std::ifstream manifest(manifestPath);
    if (!manifest) {
        SKIP("No manifest at " + manifestPath.string());
    }
    std::set<std::string> ka1Hashes;
    std::size_t rows = 0;
    std::string line;
    std::getline(manifest, line); // header
    while (std::getline(manifest, line)) {
        std::vector<std::string> fields(1);
        for (char ch : line) {
            if (ch == ',') {
                fields.emplace_back();
            } else if (ch != '\r') {
                fields.back().push_back(ch);
            }
        }
        if (fields.size() < 4) {
            continue;
        }
        ++rows;
        if (fields[1] == "KA1") {
            ka1Hashes.insert(fields[3]);
        }
    }
    if (rows != w.ka1.size() + w.kaa.size()) {
        SKIP("The manifest describes " + std::to_string(rows) + " files but the configured corpus has " +
             std::to_string(w.ka1.size() + w.kaa.size()) + ".");
    }

    std::size_t wholeFile = 0;
    std::size_t matched = 0;
    for (const PresetPtr& preset : imported().library.presets()) {
        if (preset->container != ContainerKind::Ka1File) {
            continue;
        }
        std::error_code ec;
        if (fs::file_size(preset->sourceFile, ec) != preset->single.rawPayload.size() || ec) {
            continue;
        }
        ++wholeFile;
        if (ka1Hashes.count(preset->payloadSha256) != 0) {
            ++matched;
        } else {
            WARN(preset->sourceFile.string()
                 << ": SHA-256 " << preset->payloadSha256 << " not in the manifest");
        }
    }

    INFO("loose singles whose payload is the whole file: " << wholeFile
                                                           << "  hash found in manifest: " << matched);
    CHECK(wholeFile > 0);
    CHECK(matched == wholeFile);
}

TEST_CASE("library corpus: which presets may be placed or exported", "[golden][library][usable]") {
    REQUIRE_CORPUS();
    const Walk& w = walk();
    const Imported& imp = imported();

    // The pinned figures below were measured on KA1 and KAA files; presets read
    // from .SYX files (stage E4) are counted apart.
    std::size_t usable = 0;
    std::size_t suspect = 0;
    std::size_t nativePresets = 0;
    std::size_t nativeUsable = 0;
    std::map<ValidationState, std::size_t> states;
    std::map<ValidationState, std::size_t> usableStates;
    for (const PresetPtr& preset : imp.library.presets()) {
        if (preset->container != ContainerKind::SyxDump) {
            ++nativePresets;
            nativeUsable += preset->usable() ? 1 : 0;
            ++states[preset->single.validationState];
        }
        suspect += preset->containerSuspect ? 1 : 0;
        if (preset->usable()) {
            ++usable;
            ++usableStates[preset->single.validationState];
        }
    }
    std::size_t listedByReports = 0;
    std::size_t usableByReports = 0;
    std::size_t failedSlots = 0;
    for (const FileReport& report : imp.result.files) {
        listedByReports += static_cast<std::size_t>(report.presetsListed);
        usableByReports += static_cast<std::size_t>(report.presetsUsable);
        if (lowerExtension(report.path) != ".syx") {
            failedSlots += static_cast<std::size_t>(report.occupiedSlotsFailed);
        }
    }

    std::string stateText;
    for (const auto& [state, count] : states) {
        const auto it = usableStates.find(state);
        stateText += std::string(toString(state)) + "=" + std::to_string(count) + " (usable " +
                     std::to_string(it == usableStates.end() ? 0 : it->second) + ")  ";
    }
    INFO("presets " << imp.library.size() << "  usable " << usable << "  container suspect " << suspect
                    << "  failed slots " << failedSlots << "  |  " << stateText);

    // The per-file report the user reads adds up to what the Library holds.
    CHECK(listedByReports == imp.library.size());
    CHECK(usableByReports == usable);

    // The audit derived the base address correctly for all 76 banks and every
    // occupied slot checksums, so no real bank may be flagged as shifted.
    CHECK(suspect == 0);
    CHECK(failedSlots == 0);

    // Usable means Valid or ChecksumMismatch with a known extent, nothing else.
    for (const auto& [state, count] : usableStates) {
        CHECK((state == ValidationState::Valid || state == ValidationState::ChecksumMismatch));
    }

    // Measured 2026-12-17 on the surveyed corpus: 958 loose singles (963 files,
    // 5 not traversable) plus 4072 bank slots. Of those, 4975 Valid and 32
    // ChecksumMismatch are usable (4971 and 36 until the reader found the kits of
    // four bank slots, 2026-12-29); 2 UnsupportedVariant, 1 StructurallyAmbiguous
    // and 20 Malformed are listed for inspection only.
    if (isSurveyedCorpus(w)) {
        CHECK(nativePresets == 5030);
        CHECK(nativeUsable == 5007);
        CHECK(states[ValidationState::Valid] == 4975);
        CHECK(states[ValidationState::ChecksumMismatch] == 32);
    }
}

TEST_CASE("library corpus: a second import of the same corpus adds nothing", "[golden][library][import]") {
    REQUIRE_CORPUS();
    const Imported& imp = imported();

    ImportOptions options;
    options.knownSources = imp.library.knownSources();
    const ImportResult again = importPaths({walk().root}, options);

    // Only files that put a preset into the Library are known to it. A file
    // that was rejected left nothing behind, so it is read - and rejected -
    // again, which is what the user should see.
    std::set<fs::path> contributed;
    for (const PresetPtr& preset : imp.library.presets()) {
        contributed.insert(preset->sourceFile);
    }
    std::size_t already = 0;
    std::size_t rejectedAgain = 0;
    std::size_t other = 0;
    std::size_t syxUnsupported = 0;
    for (const FileReport& report : again.files) {
        if (report.outcome == FileOutcome::UnsupportedFormat && lowerExtension(report.path) == ".syx") {
            ++syxUnsupported; // only Multi dumps: never known to the Library
        }
        if (report.outcome == FileOutcome::AlreadyImported) {
            ++already;
        } else if (report.outcome == FileOutcome::Rejected) {
            ++rejectedAgain;
        } else if (report.outcome != FileOutcome::UnsupportedFormat) {
            ++other;
            WARN(report.path.string() << ": " << toString(report.outcome));
        }
    }
    INFO("already in library " << already << "  rejected again " << rejectedAgain);
    CHECK(again.presets.empty());
    CHECK(already == contributed.size());
    CHECK(already + rejectedAgain ==
          walk().ka1.size() + walk().kaa.size() + walk().syx.size() - syxUnsupported);
    CHECK(other == 0);
}

TEST_CASE("library corpus: every usable preset exports byte-identical and re-imports unchanged",
          "[golden][library][export]") {
    REQUIRE_CORPUS();
    const Imported& imp = imported();
    const std::vector<PresetPtr> usable = usablePresets(imp.library);
    REQUIRE_FALSE(usable.empty());

    TempDir dir;
    std::vector<ExportItem> items;
    items.reserve(usable.size());
    for (std::size_t i = 0; i < usable.size(); ++i) {
        items.push_back({usable[i], numbered(i, *usable[i])});
    }
    const std::vector<ExportResult> results = exportBatch(items, dir.path());
    REQUIRE(results.size() == items.size());

    std::size_t written = 0;
    std::size_t identical = 0;
    for (std::size_t i = 0; i < results.size(); ++i) {
        if (!results[i].ok()) {
            WARN(items[i].fileName << ": " << toString(results[i].outcome) << " - " << results[i].message);
            continue;
        }
        ++written;
        if (readAll(results[i].target) == usable[i]->single.rawPayload) {
            ++identical;
        }
    }
    INFO("usable " << usable.size() << "  written " << written << "  byte-identical " << identical);
    CHECK(written == usable.size());
    CHECK(identical == written);

    // Read back through the importer: the same presets, the same hashes, and
    // the same validation states - a checksum mismatch stays a mismatch.
    const ImportResult back = importPaths({dir.path()});
    Library reimported;
    reimported.add(back.presets);
    CHECK(back.problemCount() ==
          static_cast<std::size_t>(std::count_if(usable.begin(), usable.end(), [](const PresetPtr& p) {
              return p->single.validationState != ValidationState::Valid;
          })));
    CHECK(hashesAndStates(reimported.presets()) == hashesAndStates(usable));

    // And nothing is overwritten when the same batch runs again.
    const std::vector<ExportResult> second = exportBatch(items, dir.path());
    CHECK(std::all_of(second.begin(), second.end(),
                      [](const ExportResult& r) { return r.outcome == ExportOutcome::TargetExists; }));
}

TEST_CASE("library corpus: a project over the whole corpus reopens with every preset present",
          "[golden][library][project]") {
    REQUIRE_CORPUS();
    const Imported& imp = imported();
    const std::vector<PresetPtr> usable = usablePresets(imp.library);
    REQUIRE(usable.size() >= 2 * static_cast<std::size_t>(kSlotsPerBank));

    Workspace workspace;
    CommandStack stack;
    const std::vector<PresetPtr> forA(usable.begin(), usable.begin() + kSlotsPerBank);
    const std::vector<PresetPtr> forD(usable.end() - kSlotsPerBank, usable.end());
    REQUIRE(workspace.apply(workspace.planFill(forA, {BankId::A, 0}), stack));
    REQUIRE(workspace.apply(workspace.planFill(forD, {BankId::D, 0}), stack));

    TempDir dir;
    const fs::path file = dir.path() / "corpus.k5kproj";
    const SaveResult saved = saveProject(file, imp.library, workspace, {{"density", "compact"}});
    INFO(saved.message);
    REQUIRE(saved.ok);

    const LoadedProject loaded = loadProject(file);
    INFO(loaded.message);
    REQUIRE(loaded.ok);
    for (const std::string& problem : loaded.problems) {
        WARN(problem);
    }
    INFO("entries " << loaded.presets.size() << "  present " << loaded.present << "  missing "
                    << loaded.missing << "  changed " << loaded.changed);
    CHECK(loaded.presets.size() == imp.library.size());
    CHECK(loaded.present == static_cast<int>(imp.library.size()));
    CHECK(loaded.missing == 0);
    CHECK(loaded.changed == 0);

    const std::size_t n = std::min(loaded.presets.size(), imp.library.size());
    std::size_t sameEntry = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const Preset& original = *imp.library.presets()[i];
        const Preset& reopened = loaded.presets[i];
        if (reopened.payloadSha256 == original.payloadSha256 && reopened.sourceSlot == original.sourceSlot &&
            reopened.single.rawPayload == original.single.rawPayload &&
            reopened.usable() == original.usable()) {
            ++sameEntry;
        }
    }
    CHECK(sameEntry == imp.library.size());

    CHECK(loaded.slots.size() == 2 * static_cast<std::size_t>(kSlotsPerBank));
    for (const auto& [ref, index] : loaded.slots) {
        REQUIRE(index < loaded.presets.size());
        const PresetPtr& placed = workspace.at(ref);
        REQUIRE(placed != nullptr);
        CHECK(loaded.presets[index].payloadSha256 == placed->payloadSha256);
    }
    CHECK(loaded.view.at("density") == "compact");
}

TEST_CASE("library corpus: import, export and project save never modify a source file",
          "[golden][library][safety]") {
    REQUIRE_CORPUS();
    const Walk& w = walk();

    // Specification section 24, demonstrated end to end on real files: the
    // whole application path runs between the two snapshots.
    const std::vector<Snapshot> before = snapshotSources(w);
    REQUIRE_FALSE(before.empty());

    {
        Library library;
        library.add(importPaths({w.root}).presets);
        const std::vector<PresetPtr> usable = usablePresets(library);

        TempDir dir;
        std::vector<ExportItem> items;
        for (std::size_t i = 0; i < usable.size(); ++i) {
            items.push_back({usable[i], numbered(i, *usable[i])});
        }
        (void)exportBatch(items, dir.path());

        Workspace workspace;
        const fs::path project = dir.path() / "corpus.k5kproj";
        REQUIRE(saveProject(project, library, workspace, {}).ok);
        REQUIRE(loadProject(project).ok);
    }

    std::size_t changed = 0;
    for (const Snapshot& entry : before) {
        std::error_code ec;
        const auto size = fs::file_size(entry.path, ec);
        const auto modified = fs::last_write_time(entry.path, ec);
        if (ec || size != entry.size || modified != entry.modified) {
            ++changed;
            WARN("source file changed: " << entry.path.string());
        }
    }
    INFO("source files checked: " << before.size());
    CHECK(changed == 0);
}
