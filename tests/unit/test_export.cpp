// Byte-exact KA1 export to new files, and its refusal paths.

#include "Fixtures.h"
#include "TempDir.h"
#include "k5000/ka1/Parser.h"
#include "k5000/library/Exporter.h"
#include "k5000/library/Importer.h"
#include "k5000/library/Library.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

using namespace k5000;
using namespace k5000::library;
using k5000::test::makeBank;
using k5000::test::makeSingle;
using k5000::test::readAll;
using k5000::test::TempDir;

namespace {

Preset presetFrom(const std::vector<std::uint8_t>& payload) {
    Preset preset;
    auto parsed = ka1::parse(payload);
    preset.single = std::move(parsed.single);
    preset.structureKnown = parsed.structureKnown;
    return preset;
}

std::size_t entryCount(const std::filesystem::path& directory) {
    return static_cast<std::size_t>(std::distance(std::filesystem::directory_iterator(directory), {}));
}

} // namespace

TEST_CASE("export writes exactly the imported bytes", "[export][preservation]") {
    TempDir dir;
    const auto payload = makeSingle("Exact", {{true}, {false}, {true}});
    const Preset preset = presetFrom(payload);
    const auto target = dir.path() / "Exact.KA1";

    const ExportResult result = exportKa1(preset, target);
    REQUIRE(result.ok());
    CHECK(result.target == target);
    CHECK(readAll(target) == payload);
    CHECK(entryCount(dir.path()) == 1); // no temporary left behind
}

TEST_CASE("a bank slot exported to KA1 re-imports as the same preset", "[export][preservation]") {
    TempDir dir;
    const auto original = makeSingle("Slot", {{true}, {true}});
    const auto bank = makeBank({{0, makeSingle("Other", {{false}}), 0, {}}, {17, original, 96, {}}});
    const auto bankFile = dir.write("in/BANK.KAA", bank.bytes);
    std::filesystem::create_directory(dir.path() / "out");

    ImportResult imported = importPaths({bankFile});
    REQUIRE(imported.presets.size() == 2);
    const Preset& slot = imported.presets[1];
    REQUIRE(slot.sourceSlot == 17);

    const auto target = dir.path() / "out" / suggestedFileName(slot, SlotRef{BankId::A, 17});
    CHECK(target.filename() == "A018_Slot.KA1");
    REQUIRE(exportKa1(slot, target).ok());
    CHECK(readAll(target) == original);

    const ImportResult again = importPaths({target});
    REQUIRE(again.presets.size() == 1);
    CHECK(again.presets.front().single.rawPayload == original);
    CHECK(again.presets.front().single.validationState == ValidationState::Valid);
    CHECK(readAll(bankFile) == bank.bytes); // the source bank is untouched
}

TEST_CASE("an existing file is never overwritten", "[export][safety]") {
    TempDir dir;
    const std::vector<std::uint8_t> precious{'k', 'e', 'e', 'p'};
    const auto target = dir.write("Taken.KA1", precious);

    const ExportResult result = exportKa1(presetFrom(makeSingle("Taken", {{false}})), target);
    CHECK(result.outcome == ExportOutcome::TargetExists);
    CHECK_FALSE(result.message.empty());
    CHECK(readAll(target) == precious);
    CHECK(entryCount(dir.path()) == 1);
}

TEST_CASE("a wrong stored checksum is exported verbatim, not repaired", "[export][preservation]") {
    TempDir dir;
    auto payload = makeSingle("BadSum", {{false}});
    payload[0] ^= 0x01;
    const Preset preset = presetFrom(payload);
    REQUIRE(preset.single.validationState == ValidationState::ChecksumMismatch);

    const auto target = dir.path() / "BadSum.KA1";
    REQUIRE(exportKa1(preset, target).ok());
    CHECK(readAll(target) == payload);
}

TEST_CASE("a preset whose extent is not known is not exportable", "[export][safety]") {
    TempDir dir;
    auto trailing = makeSingle("Extra", {{false}});
    trailing.push_back(0x00);
    const Preset preset = presetFrom(trailing);
    REQUIRE_FALSE(preset.usable());

    const auto target = dir.path() / "Extra.KA1";
    const ExportResult result = exportKa1(preset, target);
    CHECK(result.outcome == ExportOutcome::NotExportable);
    CHECK_FALSE(std::filesystem::exists(target));
    CHECK(entryCount(dir.path()) == 0);

    CHECK(exportKa1(Preset{}, target).outcome == ExportOutcome::NotExportable);
}

TEST_CASE("a payload that does not parse as the preset is not promoted", "[export][safety]") {
    TempDir dir;
    // A preset whose metadata and payload have drifted apart must be caught by
    // the reparse rather than written out as if it were fine.
    Preset preset = presetFrom(makeSingle("Drift", {{false}}));
    preset.single.rawPayload[ka1::kNameOffset] = 'X'; // payload no longer matches rawName

    const auto target = dir.path() / "Drift.KA1";
    const ExportResult result = exportKa1(preset, target);
    CHECK(result.outcome == ExportOutcome::VerificationFailed);
    CHECK_FALSE(std::filesystem::exists(target));
    CHECK(entryCount(dir.path()) == 0);
}

TEST_CASE("a missing destination directory is reported and not created", "[export][errors]") {
    TempDir dir;
    const auto target = dir.path() / "nope" / "File.KA1";
    const ExportResult result = exportKa1(presetFrom(makeSingle("File", {{false}})), target);
    CHECK(result.outcome == ExportOutcome::DirectoryMissing);
    CHECK_FALSE(std::filesystem::exists(dir.path() / "nope"));
}

TEST_CASE("file names are sanitized for Windows", "[export]") {
    CHECK(sanitizeFileName("Pad/Lead") == "Pad_Lead");
    CHECK(sanitizeFileName("a<b>c:d\"e\\f|g?h*i") == "a_b_c_d_e_f_g_h_i");
    CHECK(sanitizeFileName("Trail. . ") == "Trail");
    CHECK(sanitizeFileName("  Lead") == "Lead");
    CHECK(sanitizeFileName("") == "unnamed");
    CHECK(sanitizeFileName("...") == "unnamed");
    CHECK(sanitizeFileName("CON") == "_CON");
    CHECK(sanitizeFileName("com1") == "_com1");
    CHECK(sanitizeFileName("nul.x") == "_nul.x");
    CHECK(sanitizeFileName("CONCERT") == "CONCERT");
    CHECK(sanitizeFileName(std::string("A\x7F"
                                       "B\x01")) == "A_B_");

    Preset preset = presetFrom(makeSingle("My/Pad", {{false}}));
    CHECK(suggestedFileName(preset) == "My_Pad.KA1");
    CHECK(suggestedFileName(preset, SlotRef{BankId::D, 0}) == "D001_My_Pad.KA1");
}

TEST_CASE("a batch reports each item and never lets two items overwrite each other", "[export][safety]") {
    TempDir dir;
    Library library;
    auto broken = presetFrom(makeSingle("Broken", {{false}}));
    broken.single.validationState = ValidationState::Malformed;
    const auto presets = library.add(
        {presetFrom(makeSingle("Same", {{false}})), presetFrom(makeSingle("Same", {{true}})), broken});

    const std::vector<ExportItem> items{{presets[0], suggestedFileName(*presets[0])},
                                        {presets[1], suggestedFileName(*presets[1])},
                                        {presets[2], suggestedFileName(*presets[2])}};
    const auto results = exportBatch(items, dir.path());

    REQUIRE(results.size() == 3);
    CHECK(results[0].ok());
    CHECK(results[1].outcome == ExportOutcome::TargetExists); // same name: refused, first one kept
    CHECK(results[2].outcome == ExportOutcome::NotExportable);
    CHECK(readAll(dir.path() / "Same.KA1") == presets[0]->single.rawPayload);
    CHECK(entryCount(dir.path()) == 1);
}

// --- renamed copies (stage E2b, Experimental) ---------------------------------

TEST_CASE("a renamed copy differs from the source only in name and checksum", "[export][rename]") {
    TempDir dir;
    const auto original = makeSingle("Before", {{true}, {false}});
    const auto source = dir.write("in/Before.KA1", original);
    std::filesystem::create_directory(dir.path() / "out");

    ImportResult imported = importPaths({source});
    REQUIRE(imported.presets.size() == 1);
    const Preset& preset = imported.presets.front();

    const auto target = dir.path() / "out" / "After.KA1";
    const ExportResult result = exportRenamedKa1(preset, "After", target);
    REQUIRE(result.ok());
    CHECK(readAll(target) == makeSingle("After", {{true}, {false}}));
    CHECK(readAll(source) == original); // the source is never touched
    CHECK(preset.single.rawPayload == original);
    CHECK(entryCount(dir.path() / "out") == 1);

    // The copy imports as a healthy preset with the new name.
    ImportResult again = importPaths({target});
    REQUIRE(again.presets.size() == 1);
    CHECK(again.presets.front().single.validationState == ValidationState::Valid);
    CHECK(again.presets.front().single.trimmedName() == "After");
}

TEST_CASE("a bank slot can be exported as a renamed KA1", "[export][rename]") {
    TempDir dir;
    const auto slotPatch = makeSingle("InBank", {{true}, {true}});
    const auto bank = makeBank({{3, slotPatch, 0, {}}});
    const auto bankFile = dir.write("in/BANK.KAA", bank.bytes);

    ImportResult imported = importPaths({bankFile});
    REQUIRE(imported.presets.size() == 1);
    const auto target = dir.path() / "Loose.KA1";
    REQUIRE(exportRenamedKa1(imported.presets.front(), "Loose", target).ok());
    CHECK(readAll(target) == makeSingle("Loose", {{true}, {true}}));
}

TEST_CASE("a renamed copy is refused for a damaged preset, a bad name or an existing file",
          "[export][rename]") {
    TempDir dir;
    const auto target = dir.path() / "Out.KA1";

    SECTION("checksum mismatch is not repaired by renaming") {
        auto payload = makeSingle("BadSum", {{false}});
        payload[0] ^= 0x01;
        const Preset preset = presetFrom(payload);
        REQUIRE(preset.usable()); // a plain export would copy it verbatim
        const ExportResult result = exportRenamedKa1(preset, "Fixed", target);
        CHECK(result.outcome == ExportOutcome::NotExportable);
        CHECK(result.message.find("ChecksumMismatch") != std::string::npos);
    }
    SECTION("unknown extent") {
        auto payload = makeSingle("Extra", {{false}});
        payload.push_back(0x00);
        CHECK(exportRenamedKa1(presetFrom(payload), "Fixed", target).outcome == ExportOutcome::NotExportable);
    }
    SECTION("a missing source") {
        Preset preset = presetFrom(makeSingle("Gone", {{false}}));
        preset.sourceState = SourceState::Missing;
        CHECK(exportRenamedKa1(preset, "Fixed", target).outcome == ExportOutcome::NotExportable);
    }
    SECTION("names that cannot be stored") {
        const Preset preset = presetFrom(makeSingle("Fine", {{false}}));
        for (const std::string_view name : {"", "    ", "NineChars", "Tab\t"}) {
            const ExportResult result = exportRenamedKa1(preset, name, target);
            CHECK(result.outcome == ExportOutcome::InvalidName);
            CHECK_FALSE(result.message.empty());
        }
    }
    SECTION("an existing file") {
        const std::vector<std::uint8_t> precious{'k', 'e', 'e', 'p'};
        dir.write("Out.KA1", precious);
        CHECK(exportRenamedKa1(presetFrom(makeSingle("Fine", {{false}})), "New", target).outcome ==
              ExportOutcome::TargetExists);
        CHECK(readAll(target) == precious);
        CHECK(entryCount(dir.path()) == 1);
        return;
    }
    CHECK_FALSE(std::filesystem::exists(target));
    CHECK(entryCount(dir.path()) == 0);
}

TEST_CASE("a renamed copy must be saved as .KA1, so it can be imported again", "[export][rename]") {
    TempDir dir;
    const Preset preset = presetFrom(makeSingle("Ext", {{false}}));
    for (const char* name : {"NoExtension", "Copy.txt", "Copy.KAA", "Copy.KA1.bak"}) {
        const ExportResult result = exportRenamedKa1(preset, "New", dir.path() / name);
        CHECK(result.outcome == ExportOutcome::NotExportable);
        CHECK(result.message.find(".KA1") != std::string::npos);
    }
    CHECK(entryCount(dir.path()) == 0);
    CHECK(exportRenamedKa1(preset, "New", dir.path() / "lower.ka1").ok());
    CHECK(exportRenamedKa1(preset, "New", dir.path() / "Mixed.Ka1").ok());
}
