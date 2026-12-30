// SysEx import into the Library and writing workspace banks and presets in
// instrument formats (stages E2c, E4).

#include "Fixtures.h"
#include "TempDir.h"

#include "k5000/core/CommandStack.h"
#include "k5000/kaa/Bank.h"
#include "k5000/library/BankExport.h"
#include "k5000/library/Importer.h"
#include "k5000/library/Library.h"
#include "k5000/library/Project.h"

#include <catch2/catch_test_macros.hpp>

#include <vector>

using namespace k5000;
using namespace k5000::library;
using test::makeSingle;
using test::readAll;
using test::TempDir;

namespace {

const test::SourceSpec add{true, 0};
const test::SourceSpec pcm{false, 400};

std::vector<std::uint8_t> concat(std::initializer_list<std::vector<std::uint8_t>> parts) {
    std::vector<std::uint8_t> out;
    for (const auto& p : parts) {
        out.insert(out.end(), p.begin(), p.end());
    }
    return out;
}

struct Session {
    TempDir dir;
    Library library;
    Workspace workspace;
    CommandStack stack;

    PresetPtr add(const std::string& name, const std::vector<std::uint8_t>& payload) {
        dir.write("in/" + name + ".KA1", payload);
        auto presets = importPaths({dir.path() / "in" / (name + ".KA1")}).presets;
        REQUIRE(presets.size() == 1);
        return library.add(std::move(presets)).front();
    }
    void place(const PresetPtr& preset, BankId bank, int slot) {
        REQUIRE(workspace.apply(workspace.planPlace({preset}, {bank, slot}), stack));
    }
};

} // namespace

TEST_CASE("a .SYX file's Single dumps are imported with bank and slot", "[syx][import]") {
    TempDir dir;
    const auto one = makeSingle("Solo", {pcm});
    const auto b0 = makeSingle("Bank0", {add});
    const auto b9 = makeSingle("Bank9", {pcm, pcm});
    const auto file = dir.write(
        "DUMPS.SYX", concat({sysex::encodeOneSingle(0, sysex::SingleBank::D, 41, one).frame,
                             sysex::encodeSingleBlock(0, sysex::SingleBank::E, {{0, b0}, {9, b9}}).frame,
                             std::vector<std::uint8_t>{0xF0, 0x7E, 0x00, 0x06, 0x01, 0xF7}}));
    const ImportResult r = importPaths({file});
    REQUIRE(r.files.size() == 1);
    CHECK(r.files[0].outcome == FileOutcome::Imported);
    CHECK(r.files[0].message.find("1 other message") != std::string::npos);
    REQUIRE(r.presets.size() == 3);
    CHECK(r.presets[0].container == ContainerKind::SyxDump);
    CHECK(r.presets[0].sourceSlotLabel() == "D042");
    CHECK(r.presets[0].single.rawPayload == one);
    CHECK(r.presets[1].sourceSlotLabel() == "E001");
    CHECK(r.presets[2].sourceSlotLabel() == "E010");
    CHECK(r.presets[2].single.rawPayload == b9);
    CHECK(r.presets[2].usable());
}

TEST_CASE("a dump with one patch more than it announces is imported without that patch", "[syx][import]") {
    TempDir dir;
    const auto first = makeSingle("First", {{false, 400}});
    auto dump = sysex::encodeSingleBlock(0, sysex::SingleBank::A,
                                         {{0, first}, {127, makeSingle("Last", {{false, 401}})}})
                    .frame;
    dump[8 + 18] = 0; // the tone-map byte of slots 127 and 128
    const ImportResult result = importPaths({dir.write("EXTRA.SYX", dump)});
    REQUIRE(result.presets.size() == 1);
    CHECK(result.presets[0].sourceSlot == 0);
    CHECK(result.presets[0].single.rawPayload == first);
    REQUIRE(result.files.size() == 1);
    CHECK(result.files[0].outcome == FileOutcome::ImportedWithIssues);
    CHECK(result.files[0].occupiedSlotsFailed == 0);
    CHECK(result.files[0].message.find("Single dump 1 (bank A) holds one patch more than it announces: the "
                                       "last one (\"Last\") was left out") != std::string::npos);
}

TEST_CASE("the import message says which dump holds more than it announces", "[syx][import]") {
    TempDir dir;
    const auto one = makeSingle("One", {{false, 400}});
    const auto two = makeSingle("Two", {{false, 401}});
    const auto three = makeSingle("Three", {{false, 402}});
    const auto clean = sysex::encodeSingleBlock(0, sysex::SingleBank::A, {{0, one}}).frame;
    // Bank D marks slots 1 and 2 of three. Bank E marks slots 1 and 128 and holds
    // one patch more: with a last slot marked, the missing one may lie in between.
    auto last = sysex::encodeSingleBlock(0, sysex::SingleBank::D, {{0, one}, {1, two}, {2, three}}).frame;
    last[8] = 0x03;
    auto gap = sysex::encodeSingleBlock(0, sysex::SingleBank::E, {{0, one}, {1, two}, {127, three}}).frame;
    gap[8] = 0x01;
    auto stray = sysex::encodeSingleBlock(0, sysex::SingleBank::F, {{0, one}}).frame;
    stray.insert(stray.end() - 1, 0x00);

    const ImportResult result = importPaths({dir.write("FOUR.SYX", concat({clean, last, gap, stray}))});

    REQUIRE(result.files.size() == 1);
    CHECK(result.files[0].outcome == FileOutcome::ImportedWithIssues);
    CHECK(
        result.files[0].message ==
        "6 presets from 4 Single dump(s)"
        "; Single dump 2 (bank D) holds one patch more than it announces: the last one (\"Three\") was left "
        "out, and slots may be one off. A K5000 does not mark slots 127 and 128 in its dumps: if the "
        "patch is one of them, receive that slot on its own"
        "; Single dump 3 (bank E) holds more than it announces (an intact patch, \"Three\"): that was left "
        "out, and slots may be wrong"
        "; Single dump 4 (bank F) holds more than it announces: that was left out, and slots may be wrong");
}

TEST_CASE("a damaged or foreign .SYX file is reported", "[syx][import]") {
    TempDir dir;
    auto bad = sysex::encodeOneSingle(0, sysex::SingleBank::A, 0, makeSingle("X", {add})).frame;
    bad[9 + ka1::addWaveKitOffset(1, 0)] ^= 1; // a kit checksum: listed with issues
    const ImportResult damaged = importPaths({dir.write("BAD.SYX", bad)});
    CHECK(damaged.files[0].outcome == FileOutcome::ImportedWithIssues);
    CHECK(damaged.presets.size() == 1);

    const ImportResult foreign =
        importPaths({dir.write("ROLAND.SYX", std::vector<std::uint8_t>{0xF0, 0x41, 0x10, 0x42, 0x12, 0xF7})});
    CHECK(foreign.files[0].outcome == FileOutcome::Rejected);
    CHECK(foreign.presets.empty());

    std::vector<std::uint8_t> multi(103, 0x10);
    multi[0] = kc1::computeChecksum(multi).value();
    const ImportResult multis =
        importPaths({dir.write("MULTI.SYX", sysex::encodeOneMulti(0, 0, multi).frame)});
    CHECK(multis.files[0].outcome == FileOutcome::UnsupportedFormat);
    CHECK(multis.files[0].message.find("Multi") != std::string::npos);

    auto cut = sysex::encodeOneSingle(0, sysex::SingleBank::A, 0, makeSingle("Y", {pcm})).frame;
    cut.resize(cut.size() - 20);
    CHECK(importPaths({dir.write("CUT.SYX", cut)}).presets.empty());
}

TEST_CASE("a project refers to SysEx presets by file, slot and digest", "[syx][project]") {
    TempDir dir;
    const auto a = makeSingle("Same", {pcm});
    const auto b = makeSingle("Other", {add});
    // The same slot twice in one file: both must be found again.
    dir.write("TWICE.SYX", concat({sysex::encodeOneSingle(0, sysex::SingleBank::A, 5, a).frame,
                                   sysex::encodeOneSingle(0, sysex::SingleBank::A, 5, b).frame}));
    Library library;
    library.add(importPaths({dir.path() / "TWICE.SYX"}).presets);
    REQUIRE(library.size() == 2);
    Workspace workspace;
    const auto file = dir.path() / "syx.k5kproj";
    REQUIRE(saveProject(file, library, workspace, {}).ok);
    const LoadedProject loaded = loadProject(file);
    REQUIRE(loaded.ok);
    CHECK(loaded.present == 2);
    CHECK(loaded.presets[1].single.rawPayload == b);
}

TEST_CASE("a workspace bank is written as a KAA that reads back slot for slot", "[bankexport][kaa]") {
    Session s;
    const auto p1 = makeSingle("One", {add, pcm});
    const auto p2 = makeSingle("Two", {pcm});
    s.place(s.add("One", p1), BankId::D, 5);
    s.place(s.add("Two", p2), BankId::D, 0);
    const auto target = s.dir.path() / "BANKD.KAA";
    const ExportResult r = saveBankAsKaa(s.workspace, BankId::D, target);
    REQUIRE(r.ok());
    const auto bytes = readAll(target);
    const kaa::BankResult parsed = kaa::parseBank(bytes);
    const kaa::ExtractionResult x = kaa::extractAll(parsed.bank, bytes);
    REQUIRE(x.patches.size() == 2);
    CHECK(x.patches[0].slot == 0);
    CHECK(x.patches[0].payload() == p2);
    CHECK(x.patches[1].slot == 5);
    CHECK(x.patches[1].payload() == p1);

    // Never over an existing file.
    CHECK(saveBankAsKaa(s.workspace, BankId::D, target).outcome == ExportOutcome::TargetExists);
    CHECK(readAll(target) == bytes);
}

TEST_CASE("a workspace bank is written as a SysEx bank dump for its own bank letter", "[bankexport][syx]") {
    Session s;
    const auto p = makeSingle("Ef", {pcm});
    s.place(s.add("Ef", p), BankId::F, 127);
    const auto target = s.dir.path() / "BANKF.SYX";
    REQUIRE(saveBankAsSyx(s.workspace, BankId::F, 4, target).ok());
    const auto frame = readAll(target);
    CHECK(frame[2] == 4);
    CHECK(frame[7] == 0x04); // bank F
    const sysex::DecodedSingles d = sysex::decodeSingles(frame);
    REQUIRE(d.singles.size() == 1);
    CHECK(d.singles[0].slot == 127);
    CHECK(d.singles[0].single.rawPayload == p);

    const auto single = s.dir.path() / "ONE.syx";
    REQUIRE(exportSyxSingle(*s.workspace.at({BankId::F, 127}), BankId::A, 0, 0, single).ok());
    CHECK(sysex::decodeSingles(readAll(single)).singles[0].single.rawPayload == p);
}

TEST_CASE("bank writing refuses empty banks, damaged presets and wrong extensions", "[bankexport]") {
    Session s;
    CHECK(saveBankAsKaa(s.workspace, BankId::A, s.dir.path() / "EMPTY.KAA").outcome ==
          ExportOutcome::NotExportable);
    CHECK(saveBankAsSyx(s.workspace, BankId::A, 0, s.dir.path() / "EMPTY.SYX").outcome ==
          ExportOutcome::NotExportable);

    auto bad = makeSingle("Bad", {pcm});
    bad[0] ^= 1;
    const PresetPtr damaged = s.add("Bad", bad);
    REQUIRE(damaged->usable()); // a byte-exact export would copy it...
    s.place(damaged, BankId::A, 3);
    const ExportResult refused = saveBankAsKaa(s.workspace, BankId::A, s.dir.path() / "BAD.KAA");
    CHECK(refused.outcome == ExportOutcome::NotExportable); // ...a bank never takes it
    CHECK(refused.message.find("A004") != std::string::npos);
    CHECK_FALSE(exportSyxSingle(*damaged, BankId::A, 0, 0, s.dir.path() / "BAD.SYX").ok());

    // More than a bank holds is refused for both formats.
    const PresetPtr big = s.add("Big", makeSingle("Big", {add, add, add, add, add, add}));
    for (int slot = 0; slot < 25; ++slot) {
        s.place(big, BankId::E, slot);
    }
    CHECK(saveBankAsKaa(s.workspace, BankId::E, s.dir.path() / "BIG.KAA").message.find("131072") !=
          std::string::npos);
    CHECK(saveBankAsSyx(s.workspace, BankId::E, 0, s.dir.path() / "BIG.SYX").message.find("131072") !=
          std::string::npos);

    const PresetPtr good = s.add("Good", makeSingle("Good", {pcm}));
    s.place(good, BankId::D, 0);
    CHECK(saveBankAsKaa(s.workspace, BankId::D, s.dir.path() / "D.bin").outcome ==
          ExportOutcome::NotExportable);
    CHECK(saveBankAsSyx(s.workspace, BankId::D, 0, s.dir.path() / "D.KAA").outcome ==
          ExportOutcome::NotExportable);
    CHECK(saveBankAsSyx(s.workspace, BankId::D, 16, s.dir.path() / "D.SYX").outcome ==
          ExportOutcome::NotExportable);
    CHECK_FALSE(std::filesystem::exists(s.dir.path() / "BAD.KAA"));
}
