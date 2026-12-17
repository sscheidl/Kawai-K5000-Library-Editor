// Saving and reopening a project, removing presets from the Library, and the
// handling of sources that are missing or have changed since the save.

#include "Fixtures.h"
#include "TempDir.h"
#include "k5000/core/Sha256.h"
#include "k5000/library/Importer.h"
#include "k5000/library/Library.h"
#include "k5000/library/LibraryCommands.h"
#include "k5000/library/Project.h"
#include "k5000/library/Workspace.h"

#include <catch2/catch_test_macros.hpp>

#include <fstream>

using namespace k5000;
using namespace k5000::library;
using k5000::test::makeBank;
using k5000::test::makeSingle;
using k5000::test::readAll;
using k5000::test::TempDir;

namespace {

std::string readText(const std::filesystem::path& path) {
    const auto bytes = readAll(path);
    return std::string(bytes.begin(), bytes.end());
}

void writeText(const std::filesystem::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

/// A session: a bank file and two loose singles imported, some of them
/// arranged in the workspace.
struct Session {
    TempDir dir;
    Library library;
    Workspace workspace;
    CommandStack stack;
    std::vector<std::uint8_t> bassPayload;

    Session() {
        bassPayload = makeSingle("Bass", {{true}, {false}});
        dir.write("presets/BANK.KAA",
                  makeBank({{0, makeSingle("Organ", {{false}}), 0, {}}, {41, bassPayload, 0, {}}}).bytes);
        dir.write("presets/Lead.KA1", makeSingle("Lead", {{false}}));
        dir.write("presets/Pad.KA1", makeSingle("Pad", {{true}}));
        library.add(importPaths({dir.path() / "presets"}).presets);
        REQUIRE(library.size() == 4); // BANK.KAA: Organ, Bass; Lead; Pad
    }

    PresetPtr named(const std::string& name) const {
        for (const PresetPtr& preset : library.presets()) {
            if (preset->single.trimmedName() == name) {
                return preset;
            }
        }
        FAIL("no preset named " << name);
        return nullptr;
    }

    void place(const std::string& name, BankId bank, int slot) {
        REQUIRE(workspace.apply(workspace.planPlace({named(name)}, {bank, slot}), stack));
    }
};

std::string nameAt(const LoadedProject& loaded, BankId bank, int slot) {
    for (const auto& [ref, index] : loaded.slots) {
        if (ref.bank == bank && ref.slot == slot) {
            return loaded.presets[index].single.trimmedName();
        }
    }
    return {};
}

} // namespace

TEST_CASE("every imported preset carries the SHA-256 of its bytes", "[project]") {
    Session s;
    CHECK(s.named("Bass")->payloadSha256 == toHex(sha256(s.bassPayload)));
    for (const PresetPtr& preset : s.library.presets()) {
        CHECK(isSha256Hex(preset->payloadSha256));
        CHECK(preset->sourceState == SourceState::Present);
    }
}

TEST_CASE("a saved project reopens with the same library and the same slots", "[project]") {
    Session s;
    s.place("Bass", BankId::A, 0);
    s.place("Lead", BankId::A, 17);
    s.place("Bass", BankId::D, 127); // the same preset twice is allowed
    const auto file = s.dir.path() / "session.k5kproj";

    const SaveResult saved = saveProject(file, s.library, s.workspace, {{"density", "compact"}});
    REQUIRE(saved.ok);
    CHECK(std::distance(std::filesystem::directory_iterator(s.dir.path()), {}) == 2); // presets/ + project

    const LoadedProject loaded = loadProject(file);
    REQUIRE(loaded.ok);
    CHECK(loaded.present == 4);
    CHECK(loaded.missing == 0);
    CHECK(loaded.changed == 0);
    CHECK(loaded.problems.empty());
    REQUIRE(loaded.presets.size() == 4);
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK(loaded.presets[i].single.trimmedName() == s.library.presets()[i]->single.trimmedName());
        CHECK(loaded.presets[i].single.rawPayload == s.library.presets()[i]->single.rawPayload);
        CHECK(loaded.presets[i].sourceSlot == s.library.presets()[i]->sourceSlot);
        CHECK(loaded.presets[i].usable());
    }
    CHECK(loaded.slots.size() == 3);
    CHECK(nameAt(loaded, BankId::A, 0) == "Bass");
    CHECK(nameAt(loaded, BankId::A, 17) == "Lead");
    CHECK(nameAt(loaded, BankId::D, 127) == "Bass");
    CHECK(loaded.view.at("density") == "compact");
}

TEST_CASE("a project holds references, not preset bytes", "[project]") {
    Session s;
    s.place("Bass", BankId::A, 0);
    const auto file = s.dir.path() / "refs.k5kproj";
    REQUIRE(saveProject(file, s.library, s.workspace, {}).ok);

    const std::string text = readText(file);
    CHECK(text.find("\"sha256\"") != std::string::npos);
    CHECK(text.find("BANK.KAA") != std::string::npos);
    // Far smaller than the presets it describes, and no payload field.
    CHECK(text.find("payload") == std::string::npos);
    CHECK(text.size() < 4000);
}

TEST_CASE("saving never touches a source file", "[project][safety]") {
    Session s;
    s.place("Pad", BankId::D, 3);
    const auto bankBefore = readAll(s.dir.path() / "presets/BANK.KAA");
    const auto padBefore = readAll(s.dir.path() / "presets/Pad.KA1");

    REQUIRE(saveProject(s.dir.path() / "p.k5kproj", s.library, s.workspace, {}).ok);
    REQUIRE(loadProject(s.dir.path() / "p.k5kproj").ok);

    CHECK(readAll(s.dir.path() / "presets/BANK.KAA") == bankBefore);
    CHECK(readAll(s.dir.path() / "presets/Pad.KA1") == padBefore);
}

TEST_CASE("a project is never saved over a preset file", "[project][safety]") {
    Session s;
    const auto pad = s.dir.path() / "presets/Pad.KA1";
    const auto padBefore = readAll(pad);

    const SaveResult overSource = saveProject(pad, s.library, s.workspace, {});
    CHECK_FALSE(overSource.ok);
    CHECK(readAll(pad) == padBefore);

    // Any K5000 extension is refused, even for a file that does not exist yet.
    for (const char* name : {"new.KA1", "new.kaa", "x.SYX", "disk.img", "multi.KCA"}) {
        const SaveResult result = saveProject(s.dir.path() / name, s.library, s.workspace, {});
        CHECK_FALSE(result.ok);
        CHECK_FALSE(std::filesystem::exists(s.dir.path() / name));
    }
    CHECK_FALSE(saveProject(s.dir.path() / "no/such/folder/p.k5kproj", s.library, s.workspace, {}).ok);
}

TEST_CASE("saving again replaces the project and leaves no temporary file", "[project]") {
    Session s;
    const auto file = s.dir.path() / "again.k5kproj";
    REQUIRE(saveProject(file, s.library, s.workspace, {}).ok);
    s.place("Lead", BankId::A, 5);
    REQUIRE(saveProject(file, s.library, s.workspace, {}).ok);

    const LoadedProject loaded = loadProject(file);
    REQUIRE(loaded.ok);
    CHECK(nameAt(loaded, BankId::A, 5) == "Lead");
    for (const auto& entry : std::filesystem::directory_iterator(s.dir.path())) {
        CHECK(entry.path().filename().string().find(".partial") == std::string::npos);
    }
}

TEST_CASE("a missing source becomes a placeholder that keeps its slot", "[project]") {
    Session s;
    s.place("Lead", BankId::A, 2);
    s.place("Bass", BankId::A, 3);
    const auto file = s.dir.path() / "missing.k5kproj";
    REQUIRE(saveProject(file, s.library, s.workspace, {}).ok);

    std::filesystem::remove(s.dir.path() / "presets/Lead.KA1");
    const LoadedProject loaded = loadProject(file);
    REQUIRE(loaded.ok); // the project still opens
    CHECK(loaded.present == 3);
    CHECK(loaded.missing == 1);
    REQUIRE(loaded.problems.size() == 1);
    CHECK(loaded.problems.front().find("missing: Lead.KA1") != std::string::npos);

    CHECK(nameAt(loaded, BankId::A, 2) == "Lead"); // still in its slot, by name
    const Preset* lead = nullptr;
    for (const Preset& preset : loaded.presets) {
        if (preset.single.trimmedName() == "Lead") {
            lead = &preset;
        }
    }
    REQUIRE(lead != nullptr);
    CHECK(lead->sourceState == SourceState::Missing);
    CHECK_FALSE(lead->usable());
    CHECK(lead->single.rawPayload.empty());
    CHECK(nameAt(loaded, BankId::A, 3) == "Bass");
}

TEST_CASE("a changed source is reported, not silently swapped in", "[project][safety]") {
    Session s;
    s.place("Bass", BankId::D, 0);
    const auto file = s.dir.path() / "changed.k5kproj";
    REQUIRE(saveProject(file, s.library, s.workspace, {}).ok);

    // Same file, same slot, different preset in it now.
    s.dir.write("presets/BANK.KAA", makeBank({{0, makeSingle("Organ", {{false}}), 0, {}},
                                              {41, makeSingle("NewBass", {{false}}), 0, {}}})
                                        .bytes);

    const LoadedProject loaded = loadProject(file);
    REQUIRE(loaded.ok);
    CHECK(loaded.changed == 1);
    CHECK(loaded.present == 3);                    // Organ still matches its recorded bytes
    CHECK(nameAt(loaded, BankId::D, 0) == "Bass"); // the recorded name, not "NewBass"
    for (const Preset& preset : loaded.presets) {
        if (preset.sourceSlot == 41) {
            CHECK(preset.sourceState == SourceState::Changed);
            CHECK_FALSE(preset.usable());
            CHECK(preset.single.rawPayload.empty());
        }
    }
}

TEST_CASE("a project moved together with its presets finds them by relative path", "[project]") {
    Session s;
    s.place("Pad", BankId::A, 0);
    REQUIRE(saveProject(s.dir.path() / "moved.k5kproj", s.library, s.workspace, {}).ok);

    TempDir elsewhere;
    std::filesystem::copy(s.dir.path(), elsewhere.path() / "copy", std::filesystem::copy_options::recursive);
    std::filesystem::remove_all(s.dir.path() / "presets"); // the original location is gone

    const LoadedProject loaded = loadProject(elsewhere.path() / "copy/moved.k5kproj");
    REQUIRE(loaded.ok);
    CHECK(loaded.present == 4);
    CHECK(loaded.missing == 0);
    CHECK(nameAt(loaded, BankId::A, 0) == "Pad");
    for (const Preset& preset : loaded.presets) {
        CHECK(preset.sourceFile.string().find(elsewhere.path().string()) == 0);
    }
}

TEST_CASE("a placeholder is saved again with its original reference", "[project]") {
    Session s;
    s.place("Lead", BankId::A, 0);
    const auto file = s.dir.path() / "keep.k5kproj";
    REQUIRE(saveProject(file, s.library, s.workspace, {}).ok);
    const auto leadPath = s.dir.path() / "presets/Lead.KA1";
    const auto leadBytes = readAll(leadPath);
    std::filesystem::remove(leadPath);

    // Open with the file missing, save, then put the file back.
    LoadedProject loaded = loadProject(file);
    REQUIRE(loaded.missing == 1);
    Library library;
    const auto stored = library.add(std::move(loaded.presets));
    Workspace workspace;
    std::vector<std::pair<SlotRef, PresetPtr>> contents;
    for (const auto& [ref, index] : loaded.slots) {
        contents.emplace_back(ref, stored[index]);
    }
    workspace.reset(contents);
    REQUIRE(saveProject(file, library, workspace, {}).ok);
    s.dir.write("presets/Lead.KA1", leadBytes);

    const LoadedProject again = loadProject(file);
    REQUIRE(again.ok);
    CHECK(again.missing == 0);
    CHECK(again.present == 4);
    CHECK(nameAt(again, BankId::A, 0) == "Lead");
}

TEST_CASE("damaged or foreign project files are refused whole", "[project][errors]") {
    Session s;
    s.place("Bass", BankId::A, 0);
    const auto file = s.dir.path() / "good.k5kproj";
    REQUIRE(saveProject(file, s.library, s.workspace, {}).ok);
    const std::string good = readText(file);
    REQUIRE(parseProject(good).ok);

    const auto refused = [](const std::string& text) {
        const ParsedProject parsed = parseProject(text);
        CHECK_FALSE(parsed.message.empty());
        return !parsed.ok;
    };
    const auto replaced = [&good](const std::string& from, const std::string& to) {
        std::string text = good;
        const auto at = text.find(from);
        REQUIRE(at != std::string::npos);
        return text.replace(at, from.size(), to);
    };

    CHECK(refused(good.substr(0, good.size() / 2))); // truncated
    CHECK(refused(""));                              // empty
    CHECK(refused("[]"));                            // wrong shape
    CHECK(refused("{\"format\":\"something-else\",\"version\":1}"));
    CHECK(refused(replaced("\"version\": 1", "\"version\": 2"))); // newer
    CHECK(refused(replaced("\"version\": 1", "\"version\": \"1\"")));
    CHECK(refused(replaced("\"container\": \"KAA\"", "\"container\": \"KCA\"")));
    CHECK(refused(replaced("\"slot\": 0,", "\"slot\": 128,"))); // KAA slot out of range
    CHECK(refused(replaced("\"size\": 1060", "\"size\": 99999")));
    CHECK(refused(replaced("\"preset\": 1", "\"preset\": 7"))); // no such entry
    CHECK(refused(replaced("\"sha256\": \"", "\"sha256\": \"zz")));

    // One slot assigned twice.
    std::string twice = good;
    const auto bankA = twice.find("\"A\": [");
    REQUIRE(bankA != std::string::npos);
    twice.insert(bankA + 6, "{\"slot\": 0, \"preset\": 0},");
    CHECK(refused(twice));

    // A file that is not even read: too large.
    writeText(s.dir.path() / "huge.k5kproj",
              std::string(static_cast<std::size_t>(kMaxProjectFileSize) + 1, ' '));
    CHECK_FALSE(loadProject(s.dir.path() / "huge.k5kproj").ok);
    CHECK_FALSE(loadProject(s.dir.path() / "absent.k5kproj").ok);
}

TEST_CASE("presets can be removed from the Library and restored by undo", "[library][undo]") {
    Session s;
    const PresetPtr lead = s.named("Lead");
    const PresetPtr organ = s.named("Organ");
    const auto leadPath = s.dir.path() / "presets/Lead.KA1";

    const RemovalPlan plan = planRemoval(s.library, s.workspace, {lead, organ});
    REQUIRE(plan.ok);
    CHECK(plan.text == "Remove 2 presets from the Library");
    REQUIRE(applyRemoval(s.library, plan, s.stack));

    CHECK(s.library.size() == 2);
    CHECK(s.library.find(lead->id) == nullptr);
    CHECK(std::filesystem::exists(leadPath)); // no file is touched
    // Lead.KA1 can now be imported again; BANK.KAA still has Bass in the list.
    CHECK(s.library.knownSources().count(normalizedSource(leadPath)) == 0);
    CHECK(s.library.knownSources().count(normalizedSource(s.dir.path() / "presets/BANK.KAA")) == 1);

    s.stack.undo();
    REQUIRE(s.library.size() == 4);
    CHECK(s.library.presets()[0] == organ); // back in its old position
    CHECK(s.library.find(lead->id) == lead);
    CHECK(s.library.knownSources().count(normalizedSource(leadPath)) == 1);

    s.stack.redo();
    CHECK(s.library.size() == 2);
}

TEST_CASE("a preset still placed in a bank is not removed from the Library", "[library][safety]") {
    Session s;
    s.place("Bass", BankId::D, 9);
    const RemovalPlan plan = planRemoval(s.library, s.workspace, {s.named("Lead"), s.named("Bass")});
    CHECK_FALSE(plan.ok);
    CHECK(plan.message.find("Bass (D010)") != std::string::npos);
    CHECK_FALSE(applyRemoval(s.library, plan, s.stack));
    CHECK(s.library.size() == 4); // refused whole: Lead stays too
}

TEST_CASE("the library observer brackets every removal, restore and clear", "[library]") {
    Session s;
    int before = 0;
    int after = 0;
    s.library.setObserver([&] { ++before; },
                          [&] {
                              CHECK(before == after + 1);
                              ++after;
                          });

    REQUIRE(applyRemoval(s.library, planRemoval(s.library, s.workspace, {s.named("Pad")}), s.stack));
    s.stack.undo();
    s.library.clear();
    CHECK(before == 3);
    CHECK(after == 3);
    CHECK(s.library.size() == 0);
    CHECK(s.library.knownSources().empty());
}
