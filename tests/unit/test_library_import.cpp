// Import of KA1 files, KAA banks and directories, and the Library view rules.
// Everything runs on synthetic fixtures written to a scratch directory.

#include "Fixtures.h"
#include "TempDir.h"
#include "k5000/library/Importer.h"
#include "k5000/library/Library.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

using namespace k5000;
using namespace k5000::library;
using k5000::test::makeBank;
using k5000::test::makeSingle;
using k5000::test::TempDir;

namespace {

const FileReport& reportFor(const ImportResult& result, const std::filesystem::path& path) {
    const auto it = std::find_if(result.files.begin(), result.files.end(),
                                 [&](const FileReport& f) { return f.path == path; });
    REQUIRE(it != result.files.end());
    return *it;
}

std::vector<std::string> names(const std::vector<Preset>& presets) {
    std::vector<std::string> out;
    for (const Preset& p : presets) {
        out.push_back(p.single.trimmedName());
    }
    return out;
}

} // namespace

TEST_CASE("a valid KA1 file imports as one preset without a slot", "[import]") {
    TempDir dir;
    const auto payload = makeSingle("Strings", {{true}, {false}});
    const auto file = dir.write("Strings.KA1", payload);

    const ImportResult result = importPaths({file});

    REQUIRE(result.presets.size() == 1);
    const Preset& preset = result.presets.front();
    CHECK(preset.single.trimmedName() == "Strings");
    CHECK(preset.container == ContainerKind::Ka1File);
    CHECK_FALSE(preset.sourceSlot.has_value()); // a loose file has no slot; none is invented
    CHECK(preset.sourceSlotLabel().empty());
    CHECK(preset.composition() == "1 ADD + 1 PCM");
    CHECK(preset.size() == payload.size());
    CHECK(preset.usable());
    CHECK(preset.single.rawPayload == payload);
    CHECK(preset.sourceFile == file);

    CHECK(reportFor(result, file).outcome == FileOutcome::Imported);
    CHECK(result.problemCount() == 0);
}

TEST_CASE("a bank with wave kits away from their header is imported and says so", "[import]") {
    TempDir dir;
    const auto patch = makeSingle("Moved", {{true}});
    const std::size_t header = ka1::addWaveKitOffset(1, 0);
    std::vector<std::uint8_t> stored = patch;
    stored.insert(stored.begin() + static_cast<std::ptrdiff_t>(header), header, 0x55);
    auto bank = makeBank({{0, stored, 0, {}}});
    const std::uint32_t kit = bank.baseAddress + static_cast<std::uint32_t>(2 * header);
    for (std::size_t i = 0; i < 4; ++i) {
        bank.bytes[4 + i] = static_cast<std::uint8_t>(kit >> (24 - 8 * i));
    }
    const auto file = dir.write("MOVED.KAA", bank.bytes);

    const ImportResult result = importPaths({file});

    REQUIRE(result.presets.size() == 1);
    CHECK(result.presets[0].single.rawPayload == patch);
    CHECK(result.presets[0].single.validationState == ValidationState::Valid);
    CHECK(result.presets[0].usable());
    CHECK(reportFor(result, file).outcome == FileOutcome::ImportedWithIssues);
    CHECK(reportFor(result, file).message.find("away from their header") != std::string::npos);
}

TEST_CASE("a KAA bank imports every occupied slot with its slot number", "[import]") {
    TempDir dir;
    const auto first = makeSingle("First", {{false}});
    const auto second = makeSingle("Second", {{true}, {true}});
    const auto bank = makeBank({{0, first, 0, {}}, {41, second, 0, {}}});
    const auto file = dir.write("BANK.KAA", bank.bytes);

    const ImportResult result = importPaths({file});

    REQUIRE(result.presets.size() == 2);
    CHECK(result.presets[0].container == ContainerKind::KaaBank);
    CHECK(result.presets[0].sourceSlot == 0);
    CHECK(result.presets[0].sourceSlotLabel() == "001");
    CHECK(result.presets[0].single.rawPayload == first);
    CHECK(result.presets[1].sourceSlot == 41);
    CHECK(result.presets[1].sourceSlotLabel() == "042");
    CHECK(result.presets[1].single.rawPayload == second);
    CHECK(result.presets[1].composition() == "2 ADD");

    const FileReport& report = reportFor(result, file);
    CHECK(report.outcome == FileOutcome::Imported);
    CHECK(report.presetsListed == 2);
    CHECK(report.presetsUsable == 2);
}

TEST_CASE("the extension decides the format regardless of case", "[import]") {
    TempDir dir;
    const auto file = dir.write("lower.ka1", makeSingle("Lower", {{false}}));
    const ImportResult result = importPaths({file});
    CHECK(result.presets.size() == 1);
    CHECK(reportFor(result, file).detectedFormat == "KA1");
}

TEST_CASE("importing never modifies the source file", "[import][safety]") {
    TempDir dir;
    const auto payload = makeSingle("Keep", {{true}});
    const auto file = dir.write("Keep.KA1", payload);
    const auto timeBefore = std::filesystem::last_write_time(file);

    const ImportResult result = importPaths({file});
    REQUIRE(result.presets.size() == 1);

    CHECK(test::readAll(file) == payload);
    CHECK(std::filesystem::last_write_time(file) == timeBefore);
    CHECK(std::distance(std::filesystem::directory_iterator(dir.path()), {}) == 1);
}

TEST_CASE("a directory is imported recursively in a reproducible order", "[import]") {
    TempDir dir;
    dir.write("b/Zeta.KA1", makeSingle("Zeta", {{false}}));
    dir.write("a/Alpha.KA1", makeSingle("Alpha", {{false}}));
    dir.write("a/deep/Mid.KA1", makeSingle("Mid", {{false}}));
    dir.write("readme.txt", {'h', 'i'});

    const ImportResult recursive = importPaths({dir.path()});
    CHECK(names(recursive.presets) == std::vector<std::string>{"Alpha", "Mid", "Zeta"});
    CHECK(recursive.ignoredFiles == 1);
    CHECK(recursive.problemCount() == 0);

    ImportOptions flat;
    flat.recursive = false;
    CHECK(importPaths({dir.path() / "a"}, flat).presets.size() == 1);
}

TEST_CASE("one bad file does not stop a directory import, and each is reported", "[import][errors]") {
    TempDir dir;
    auto truncated = makeSingle("Short", {{true}});
    truncated.resize(100);
    auto trailing = makeSingle("Extra", {{false}});
    trailing.push_back(0x00);
    trailing.push_back(0x00);
    auto badChecksum = makeSingle("BadSum", {{false}});
    badChecksum[0] ^= 0x01;
    std::vector<std::uint8_t> wrongSizeBank(1000, 0x00);

    const auto good = dir.write("1_good.KA1", makeSingle("Good", {{false}}));
    const auto shortFile = dir.write("2_short.KA1", truncated);
    const auto extraFile = dir.write("3_extra.KA1", trailing);
    const auto sumFile = dir.write("4_sum.KA1", badChecksum);
    const auto bankFile = dir.write("5_bank.KAA", wrongSizeBank);
    const auto emptyFile = dir.write("6_empty.KA1", {});
    const auto multiFile = dir.write("7_multi.KCA", {1, 2, 3});

    const ImportResult result = importPaths({dir.path()});

    // Good, trailing-bytes and bad-checksum files are listed; the rest are not.
    CHECK(names(result.presets) == std::vector<std::string>{"Good", "Extra", "BadSum"});

    CHECK(reportFor(result, good).outcome == FileOutcome::Imported);

    const FileReport& shortReport = reportFor(result, shortFile);
    CHECK(shortReport.outcome == FileOutcome::Rejected);
    CHECK(shortReport.presetsListed == 0);
    CHECK_FALSE(shortReport.diagnostics.empty());
    CHECK_FALSE(shortReport.message.empty());

    // Trailing bytes: listed so it can be inspected, but not usable - the
    // extra bytes are neither adopted nor silently dropped on export.
    const FileReport& extraReport = reportFor(result, extraFile);
    CHECK(extraReport.outcome == FileOutcome::ImportedWithIssues);
    CHECK(extraReport.presetsUsable == 0);
    CHECK_FALSE(result.presets[1].usable());
    CHECK(result.presets[1].single.validationState == ValidationState::Malformed);

    // A wrong stored checksum is preserved verbatim and stays usable.
    const FileReport& sumReport = reportFor(result, sumFile);
    CHECK(sumReport.outcome == FileOutcome::ImportedWithIssues);
    CHECK(sumReport.presetsUsable == 1);
    CHECK(result.presets[2].usable());
    CHECK(result.presets[2].single.rawPayload == badChecksum);

    CHECK(reportFor(result, bankFile).outcome == FileOutcome::Rejected);
    CHECK(reportFor(result, emptyFile).outcome == FileOutcome::Rejected);

    const FileReport& multiReport = reportFor(result, multiFile);
    CHECK(multiReport.outcome == FileOutcome::UnsupportedFormat);
    CHECK(multiReport.message.find("KCA") != std::string::npos);

    CHECK(result.problemCount() == 6);
}

TEST_CASE("missing paths and unrelated files are reported, not thrown", "[import][errors]") {
    TempDir dir;
    const auto text = dir.write("notes.txt", {'x'});
    const auto missing = dir.path() / "nowhere.KA1";

    const ImportResult result = importPaths({missing, text});
    CHECK(result.presets.empty());
    CHECK(reportFor(result, missing).outcome == FileOutcome::Unreadable);
    CHECK(reportFor(result, text).outcome == FileOutcome::UnsupportedFormat);
}

TEST_CASE("an oversized file is rejected by size without being read", "[import][errors]") {
    TempDir dir;
    const auto file = dir.write("huge.KA1", std::vector<std::uint8_t>(kMaxImportFileSize + 1, 0x00));
    const ImportResult result = importPaths({file});
    CHECK(result.presets.empty());
    const FileReport& report = reportFor(result, file);
    CHECK(report.outcome == FileOutcome::Rejected);
    CHECK(report.message.find("not read") != std::string::npos);
}

TEST_CASE("a bank with a damaged slot keeps its readable slots and reports the other", "[import][errors]") {
    TempDir dir;
    const auto good = makeSingle("Good", {{false}});
    auto bad = makeSingle("Bad", {{false}});
    bad[ka1::kSourceCountOffset] = 0; // structure cannot be traversed
    const auto bank = makeBank({{0, good, 0, {}}, {1, bad, 0, {}}, {2, good, 0, {}}});
    const auto file = dir.write("MIXED.KAA", bank.bytes);

    const ImportResult result = importPaths({file});
    CHECK(result.presets.size() == 2);
    const FileReport& report = reportFor(result, file);
    CHECK(report.outcome == FileOutcome::ImportedWithIssues);
    CHECK(report.occupiedSlotsFailed == 1);
    CHECK(report.message.find("could not be read") != std::string::npos);
}

TEST_CASE("presets of a bank with a suspect base address are listed but not usable", "[import][safety]") {
    // Known limitation of the KAA reader (docs/AUDIT_2026-09-12.md, F5): the
    // base address is derived from the lowest pointer still in the table. With
    // the first-allocated patches deleted, every slot reads bytes that belong
    // to something else. Each slot alone looks like "wrong checksum, otherwise
    // fine" - which would be usable. Together they are a shifted bank, and
    // nothing read from it may be placed or exported as if it were the preset.
    const k5000::test::SourceSpec pcm{};
    auto ghost = makeSingle("Deleted ", {pcm, pcm});
    ghost[ka1::kChecksumOffset] = static_cast<std::uint8_t>((ghost[ka1::kChecksumOffset] + 5) & 0x7F);
    std::vector<std::uint8_t> dead;
    dead.insert(dead.end(), ghost.begin(), ghost.end());
    dead.insert(dead.end(), ghost.begin(), ghost.end());
    const auto bank = makeBank({{0, makeSingle("Live A  ", {pcm, pcm}), dead.size(), dead},
                                {1, makeSingle("Live B  ", {pcm, pcm}), 0, {}}});

    TempDir dir;
    const auto file = dir.write("SHIFTED.KAA", bank.bytes);
    const ImportResult result = importPaths({file});

    REQUIRE(result.presets.size() == 2);
    for (const Preset& preset : result.presets) {
        // The reader returned the deleted patch, not the live one.
        CHECK(preset.single.trimmedName() == "Deleted");
        CHECK(preset.containerSuspect);
        CHECK_FALSE(preset.usable());
    }
    const FileReport& report = reportFor(result, file);
    CHECK(report.outcome == FileOutcome::ImportedWithIssues);
    CHECK(report.presetsUsable == 0);
    CHECK(report.message.find("base address is suspect") != std::string::npos);
}

TEST_CASE("a file is not imported twice", "[import]") {
    TempDir dir;
    const auto file = dir.write("Once.KA1", makeSingle("Once", {{false}}));

    // Named twice in one call.
    const ImportResult twice = importPaths({file, file});
    CHECK(twice.presets.size() == 1);
    CHECK(twice.files.size() == 2);
    CHECK(twice.files[1].outcome == FileOutcome::AlreadyImported);

    // Already in the library from an earlier import.
    Library library;
    library.add(importPaths({file}).presets);
    ImportOptions options;
    options.knownSources = library.knownSources();
    const ImportResult again = importPaths({dir.path()}, options);
    CHECK(again.presets.empty());
    CHECK(again.files.front().outcome == FileOutcome::AlreadyImported);
    CHECK(again.problemCount() == 0);
}

TEST_CASE("an import can be cancelled between files", "[import]") {
    TempDir dir;
    for (int i = 0; i < 5; ++i) {
        dir.write("P" + std::to_string(i) + ".KA1", makeSingle("P" + std::to_string(i), {{false}}));
    }
    std::size_t lastTotal = 0;
    const ImportResult result = importPaths({dir.path()}, {}, [&](const ImportProgress& progress) {
        lastTotal = progress.total;
        return progress.done < 2;
    });
    CHECK(result.cancelled);
    CHECK(result.presets.size() == 2);
    CHECK(lastTotal == 5);
}

TEST_CASE("an import can be cancelled while directories are still being scanned", "[import]") {
    // Regression (review of PR 4): the scan took no cancel signal, so a large
    // tree had to be walked to the end, and a folder with no K5000 file in it
    // reported cancelled == false whatever the callback said.
    TempDir dir;
    for (int i = 0; i < 100; ++i) {
        dir.write("notes" + std::to_string(i) + ".txt", {'x'});
    }
    dir.write("Real.KA1", makeSingle("Real", {{false}}));

    int calls = 0;
    const ImportResult result = importPaths({dir.path()}, {}, [&](const ImportProgress& progress) {
        ++calls;
        CHECK(progress.total == 0); // only ever asked during the scan
        return false;
    });

    CHECK(result.cancelled);
    CHECK(result.presets.empty());
    CHECK(result.files.empty());
    CHECK(calls == 1); // cancelled at the first question, before walking on
    CHECK(result.ignoredFiles < 100);
}

TEST_CASE("the library assigns stable ids and finds presets by id", "[library]") {
    TempDir dir;
    dir.write("A.KA1", makeSingle("A", {{false}}));
    dir.write("B.KA1", makeSingle("B", {{false}}));
    Library library;
    const auto added = library.add(importPaths({dir.path()}).presets);

    REQUIRE(added.size() == 2);
    CHECK(added[0]->id == 1);
    CHECK(added[1]->id == 2);
    CHECK(library.find(2) == added[1]);
    CHECK(library.find(99) == nullptr);
    CHECK(library.knownSources().size() == 2);
}

TEST_CASE("view sorting orders by name and by source slot without changing anything", "[library][sort]") {
    TempDir dir;
    const auto bank = makeBank({{5, makeSingle("delta", {{false}}), 0, {}},
                                {2, makeSingle("Bravo", {{false}}), 0, {}},
                                {9, makeSingle("alpha", {{false}}), 0, {}}});
    dir.write("BANK.KAA", bank.bytes);
    dir.write("Charlie.KA1", makeSingle("Charlie", {{true}}));

    Library library;
    library.add(importPaths({dir.path()}).presets);
    std::vector<PresetPtr> view = library.presets();

    const auto sortBy = [&view](SortKey key) {
        std::sort(view.begin(), view.end(),
                  [key](const PresetPtr& a, const PresetPtr& b) { return lessThan(*a, *b, key); });
        std::vector<std::string> out;
        for (const PresetPtr& p : view) {
            out.push_back(p->single.trimmedName());
        }
        return out;
    };

    // Case-insensitive by name.
    CHECK(sortBy(SortKey::Name) == std::vector<std::string>{"alpha", "Bravo", "Charlie", "delta"});
    // By slot: slotted presets in slot order, the loose KA1 last - not "slot 0".
    CHECK(sortBy(SortKey::SourceSlot) == std::vector<std::string>{"Bravo", "delta", "alpha", "Charlie"});
    // By size: the ADD preset is the largest.
    CHECK(sortBy(SortKey::Size).back() == "Charlie");

    // Sorting a view changed no preset: the slots are what was imported.
    CHECK(library.presets()[0]->sourceSlot == 2);
    CHECK(library.presets()[1]->sourceSlot == 5);
    CHECK(library.presets()[2]->sourceSlot == 9);
    CHECK_FALSE(library.presets()[3]->sourceSlot.has_value());
}

TEST_CASE("the sort order is a strict weak ordering even for identical names", "[library][sort]") {
    TempDir dir;
    dir.write("one/Same.KA1", makeSingle("Same", {{false}}));
    dir.write("two/Same.KA1", makeSingle("Same", {{false}}));
    Library library;
    library.add(importPaths({dir.path()}).presets);
    const Preset& a = *library.presets()[0];
    const Preset& b = *library.presets()[1];
    for (const SortKey key : {SortKey::Name, SortKey::SourceSlot, SortKey::Source, SortKey::Composition,
                              SortKey::Size, SortKey::Status}) {
        CHECK(lessThan(a, b, key) != lessThan(b, a, key));
        CHECK_FALSE(lessThan(a, a, key));
    }
}

TEST_CASE("search matches the preset name and the source file name, ignoring case", "[library][search]") {
    TempDir dir;
    dir.write("FactoryPads.KA1", makeSingle("WarmPad", {{false}}));
    Library library;
    library.add(importPaths({dir.path()}).presets);
    const Preset& preset = *library.presets().front();

    CHECK(matchesQuery(preset, ""));
    CHECK(matchesQuery(preset, "   "));
    CHECK(matchesQuery(preset, "warm"));
    CHECK(matchesQuery(preset, "PAD"));
    CHECK(matchesQuery(preset, " factory "));
    CHECK(matchesQuery(preset, ".ka1"));
    CHECK_FALSE(matchesQuery(preset, "bass"));
}
