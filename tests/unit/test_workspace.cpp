// Bank A/D workspace: placement, movement, slot-changing sort, and Undo/Redo.

#include "Fixtures.h"
#include "k5000/ka1/Parser.h"
#include "k5000/library/Library.h"
#include "k5000/library/Workspace.h"

#include <catch2/catch_test_macros.hpp>

using namespace k5000;
using namespace k5000::library;
using k5000::test::makeSingle;

namespace {

Preset makePreset(const std::string& name, bool additive = false) {
    Preset preset;
    const auto payload = makeSingle(name, {{additive}});
    auto parsed = ka1::parse(payload);
    preset.single = std::move(parsed.single);
    preset.structureKnown = parsed.structureKnown;
    preset.sourceFile = name + ".KA1";
    return preset;
}

struct Rig {
    Library library;
    Workspace workspace;
    CommandStack stack;

    std::vector<PresetPtr> add(const std::vector<std::string>& names) {
        std::vector<Preset> presets;
        for (const auto& name : names) {
            presets.push_back(makePreset(name));
        }
        return library.add(std::move(presets));
    }

    std::string nameAt(BankId bank, int slot) const {
        const PresetPtr& p = workspace.at({bank, slot});
        return p ? p->single.trimmedName() : std::string();
    }
};

} // namespace

TEST_CASE("slot labels use the A001 / D128 form", "[workspace]") {
    CHECK(SlotRef{BankId::A, 0}.label() == "A001");
    CHECK(SlotRef{BankId::D, 127}.label() == "D128");
    CHECK_FALSE(SlotRef{BankId::A, 128}.valid());
    CHECK_FALSE(SlotRef{BankId::A, -1}.valid());
}

TEST_CASE("placing presets fills consecutive slots and is undoable", "[workspace][undo]") {
    Rig rig;
    const auto presets = rig.add({"One", "Two", "Three"});

    const Plan plan = rig.workspace.planPlace(presets, {BankId::A, 10});
    REQUIRE(plan.ok);
    REQUIRE(rig.workspace.apply(plan, rig.stack));

    CHECK(rig.nameAt(BankId::A, 10) == "One");
    CHECK(rig.nameAt(BankId::A, 11) == "Two");
    CHECK(rig.nameAt(BankId::A, 12) == "Three");
    CHECK(rig.workspace.occupiedCount(BankId::A) == 3);
    CHECK(rig.workspace.occupiedCount(BankId::D) == 0);
    CHECK(rig.workspace.usedBytes(BankId::A) == 3 * ka1::patchSize(1, 0));
    CHECK(rig.stack.undoText() == "Place 3 presets");

    rig.stack.undo();
    CHECK(rig.workspace.occupiedCount(BankId::A) == 0);
    rig.stack.redo();
    CHECK(rig.nameAt(BankId::A, 12) == "Three");
}

TEST_CASE("placing onto an occupied slot is refused and overwrites nothing", "[workspace][safety]") {
    Rig rig;
    const auto presets = rig.add({"Resident", "New1", "New2"});
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace({presets[0]}, {BankId::A, 5}), rig.stack));

    const Plan plan = rig.workspace.planPlace({presets[1], presets[2]}, {BankId::A, 4});
    CHECK_FALSE(plan.ok);
    CHECK(plan.message.find("A006") != std::string::npos);
    CHECK_FALSE(rig.workspace.apply(plan, rig.stack));

    CHECK(rig.nameAt(BankId::A, 5) == "Resident");
    CHECK(rig.nameAt(BankId::A, 4).empty());
    CHECK(rig.stack.size() == 1);
}

TEST_CASE("placing presets at named slots keeps the slots and is one undo step", "[workspace][undo]") {
    Rig rig;
    const auto presets = rig.add({"First", "Middle", "Last", "Resident"});
    const Plan plan = rig.workspace.planPlaceEach(
        {{{BankId::D, 0}, presets[0]}, {{BankId::D, 41}, presets[1]}, {{BankId::D, 127}, presets[2]}});
    REQUIRE(plan.ok);
    REQUIRE(rig.workspace.apply(plan, rig.stack));
    CHECK(rig.nameAt(BankId::D, 0) == "First");
    CHECK(rig.nameAt(BankId::D, 41) == "Middle");
    CHECK(rig.nameAt(BankId::D, 127) == "Last");
    CHECK(rig.workspace.occupiedCount(BankId::D) == 3);
    rig.stack.undo();
    CHECK(rig.workspace.occupiedCount(BankId::D) == 0);
    rig.stack.redo();

    // One occupied destination refuses the whole plan.
    const Plan onto =
        rig.workspace.planPlaceEach({{{BankId::D, 5}, presets[3]}, {{BankId::D, 41}, presets[3]}});
    CHECK_FALSE(onto.ok);
    CHECK(onto.message.find("D042") != std::string::npos);
    CHECK(rig.nameAt(BankId::D, 5).empty());

    // So does a slot named twice, an invalid slot, and an empty list.
    CHECK_FALSE(rig.workspace.planPlaceEach({{{BankId::A, 7}, presets[0]}, {{BankId::A, 7}, presets[1]}}).ok);
    CHECK_FALSE(rig.workspace.planPlaceEach({{{BankId::A, 128}, presets[0]}}).ok);
    CHECK_FALSE(rig.workspace.planPlaceEach({}).ok);
}

TEST_CASE("placing past the end of a bank is refused", "[workspace]") {
    Rig rig;
    const auto presets = rig.add({"One", "Two"});
    CHECK_FALSE(rig.workspace.planPlace(presets, {BankId::D, 127}).ok);
    CHECK(rig.workspace.planPlace({presets[0]}, {BankId::D, 127}).ok);
}

TEST_CASE("fill skips occupied slots and reports what did not fit", "[workspace]") {
    Rig rig;
    const auto presets = rig.add({"R1", "R2", "N1", "N2", "N3"});
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace({presets[0]}, {BankId::A, 125}), rig.stack));
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace({presets[1]}, {BankId::A, 127}), rig.stack));

    // Free from A125 on: only A125 (index 124) and A127 (index 126).
    const Plan plan = rig.workspace.planFill({presets[2], presets[3], presets[4]}, {BankId::A, 124});
    REQUIRE(plan.ok);
    REQUIRE(plan.changes.size() == 2);
    REQUIRE(plan.unplaced.size() == 1);
    CHECK(plan.unplaced.front() == presets[4]);
    CHECK(plan.message.find("1 preset could not be placed") != std::string::npos);

    REQUIRE(rig.workspace.apply(plan, rig.stack));
    CHECK(rig.nameAt(BankId::A, 124) == "N1");
    CHECK(rig.nameAt(BankId::A, 125) == "R1");
    CHECK(rig.nameAt(BankId::A, 126) == "N2");
    CHECK(rig.nameAt(BankId::A, 127) == "R2");
}

TEST_CASE("a preset with an unknown or damaged structure cannot be placed", "[workspace][safety]") {
    Rig rig;
    Preset broken = makePreset("Broken");
    broken.single.validationState = ValidationState::Malformed;
    const auto presets = rig.library.add({broken, makePreset("Fine")});

    CHECK_FALSE(rig.workspace.planPlace({presets[0]}, {BankId::A, 0}).ok);

    const Plan fill = rig.workspace.planFill(presets, {BankId::A, 0});
    REQUIRE(fill.ok);
    CHECK(fill.changes.size() == 1);
    CHECK(fill.unplaced.size() == 1);
    CHECK(fill.unplaced.front() == presets[0]);

    CHECK_FALSE(rig.workspace.planFill({presets[0]}, {BankId::A, 0}).ok);
}

TEST_CASE("a preset with a wrong stored checksum can be placed unchanged", "[workspace][preservation]") {
    Rig rig;
    auto payload = makeSingle("BadSum", {{false}});
    payload[0] ^= 0x01;
    Preset preset;
    auto parsed = ka1::parse(payload);
    preset.single = std::move(parsed.single);
    preset.structureKnown = parsed.structureKnown;
    const auto stored = rig.library.add({preset});

    REQUIRE(rig.workspace.apply(rig.workspace.planPlace(stored, {BankId::D, 0}), rig.stack));
    CHECK(rig.workspace.at({BankId::D, 0})->single.rawPayload == payload);
}

TEST_CASE("moving a block keeps its order, vacates the sources and undoes exactly", "[workspace][undo]") {
    Rig rig;
    const auto presets = rig.add({"One", "Two", "Three"});
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace({presets[0]}, {BankId::A, 0}), rig.stack));
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace({presets[1]}, {BankId::A, 3}), rig.stack));
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace({presets[2]}, {BankId::A, 7}), rig.stack));

    // Sources given out of order; an empty slot among them is ignored.
    const Plan plan = rig.workspace.planMove(
        {{BankId::A, 7}, {BankId::A, 0}, {BankId::A, 50}, {BankId::A, 3}}, {BankId::D, 20});
    REQUIRE(plan.ok);
    CHECK(plan.text == "Move 3 presets");
    REQUIRE(rig.workspace.apply(plan, rig.stack));

    CHECK(rig.workspace.occupiedCount(BankId::A) == 0);
    CHECK(rig.nameAt(BankId::D, 20) == "One");
    CHECK(rig.nameAt(BankId::D, 21) == "Two");
    CHECK(rig.nameAt(BankId::D, 22) == "Three");

    rig.stack.undo();
    CHECK(rig.workspace.occupiedCount(BankId::D) == 0);
    CHECK(rig.nameAt(BankId::A, 0) == "One");
    CHECK(rig.nameAt(BankId::A, 3) == "Two");
    CHECK(rig.nameAt(BankId::A, 7) == "Three");
}

TEST_CASE("a move may land on slots it vacates itself", "[workspace]") {
    Rig rig;
    const auto presets = rig.add({"One", "Two", "Three"});
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace(presets, {BankId::A, 0}), rig.stack));

    // Shift the block A001..A003 one slot to the right.
    const Plan plan =
        rig.workspace.planMove({{BankId::A, 0}, {BankId::A, 1}, {BankId::A, 2}}, {BankId::A, 1});
    REQUIRE(plan.ok);
    REQUIRE(rig.workspace.apply(plan, rig.stack));
    CHECK(rig.nameAt(BankId::A, 0).empty());
    CHECK(rig.nameAt(BankId::A, 1) == "One");
    CHECK(rig.nameAt(BankId::A, 2) == "Two");
    CHECK(rig.nameAt(BankId::A, 3) == "Three");
    CHECK(rig.workspace.occupiedCount(BankId::A) == 3);

    rig.stack.undo();
    CHECK(rig.nameAt(BankId::A, 0) == "One");
    CHECK(rig.nameAt(BankId::A, 3).empty());
}

TEST_CASE("a move onto a foreign occupied slot is refused whole", "[workspace][safety]") {
    Rig rig;
    const auto presets = rig.add({"One", "Two", "Resident"});
    REQUIRE(
        rig.workspace.apply(rig.workspace.planPlace({presets[0], presets[1]}, {BankId::A, 0}), rig.stack));
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace({presets[2]}, {BankId::A, 11}), rig.stack));

    const Plan plan = rig.workspace.planMove({{BankId::A, 0}, {BankId::A, 1}}, {BankId::A, 10});
    CHECK_FALSE(plan.ok);
    CHECK(plan.message.find("A012") != std::string::npos);
    CHECK(rig.nameAt(BankId::A, 0) == "One");
    CHECK(rig.nameAt(BankId::A, 11) == "Resident");

    CHECK_FALSE(rig.workspace.planMove({{BankId::A, 0}}, {BankId::A, 0}).ok);  // already there
    CHECK_FALSE(rig.workspace.planMove({{BankId::A, 60}}, {BankId::A, 0}).ok); // nothing to move
    CHECK_FALSE(rig.workspace.planMove({{BankId::A, 0}, {BankId::A, 1}}, {BankId::A, 127}).ok);
}

TEST_CASE("swap exchanges two slots, including with an empty one", "[workspace][undo]") {
    Rig rig;
    const auto presets = rig.add({"One", "Two"});
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace({presets[0]}, {BankId::A, 0}), rig.stack));
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace({presets[1]}, {BankId::D, 9}), rig.stack));

    REQUIRE(rig.workspace.apply(rig.workspace.planSwap({BankId::A, 0}, {BankId::D, 9}), rig.stack));
    CHECK(rig.nameAt(BankId::A, 0) == "Two");
    CHECK(rig.nameAt(BankId::D, 9) == "One");

    REQUIRE(rig.workspace.apply(rig.workspace.planSwap({BankId::A, 0}, {BankId::A, 1}), rig.stack));
    CHECK(rig.nameAt(BankId::A, 0).empty());
    CHECK(rig.nameAt(BankId::A, 1) == "Two");

    CHECK_FALSE(rig.workspace.planSwap({BankId::A, 5}, {BankId::A, 6}).ok); // both empty
    CHECK_FALSE(rig.workspace.planSwap({BankId::A, 1}, {BankId::A, 1}).ok);

    rig.stack.undo();
    rig.stack.undo();
    CHECK(rig.nameAt(BankId::A, 0) == "One");
    CHECK(rig.nameAt(BankId::D, 9) == "Two");
}

TEST_CASE("clear empties slots and can be undone", "[workspace][undo]") {
    Rig rig;
    const auto presets = rig.add({"One", "Two"});
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace(presets, {BankId::A, 0}), rig.stack));

    const Plan plan = rig.workspace.planClear({{BankId::A, 0}, {BankId::A, 0}, {BankId::A, 40}});
    REQUIRE(plan.ok);
    CHECK(plan.text == "Clear 1 slot");
    REQUIRE(rig.workspace.apply(plan, rig.stack));
    CHECK(rig.nameAt(BankId::A, 0).empty());
    CHECK(rig.nameAt(BankId::A, 1) == "Two");
    // Clearing a slot removes it from the workspace only; the Library keeps it.
    CHECK(rig.library.size() == 2);

    rig.stack.undo();
    CHECK(rig.nameAt(BankId::A, 0) == "One");
    CHECK_FALSE(rig.workspace.planClear({{BankId::A, 40}}).ok);
}

TEST_CASE("sorting slots by name is a real, undoable slot change that keeps the gaps", "[workspace][sort]") {
    Rig rig;
    const auto presets = rig.add({"delta", "Alpha", "charlie", "Bravo"});
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace({presets[0]}, {BankId::A, 2}), rig.stack));
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace({presets[1]}, {BankId::A, 5}), rig.stack));
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace({presets[2]}, {BankId::A, 6}), rig.stack));
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace({presets[3]}, {BankId::A, 90}), rig.stack));

    const Plan plan = rig.workspace.planSortByName(BankId::A);
    REQUIRE(plan.ok);
    REQUIRE(rig.workspace.apply(plan, rig.stack));

    // The same four slots are occupied; their contents are now in name order.
    CHECK(rig.nameAt(BankId::A, 2) == "Alpha");
    CHECK(rig.nameAt(BankId::A, 5) == "Bravo");
    CHECK(rig.nameAt(BankId::A, 6) == "charlie");
    CHECK(rig.nameAt(BankId::A, 90) == "delta");
    CHECK(rig.workspace.occupiedCount(BankId::A) == 4);

    CHECK_FALSE(rig.workspace.planSortByName(BankId::A).ok); // already sorted
    CHECK_FALSE(rig.workspace.planSortByName(BankId::D).ok); // nothing there

    rig.stack.undo();
    CHECK(rig.nameAt(BankId::A, 2) == "delta");
    CHECK(rig.nameAt(BankId::A, 90) == "Bravo");
}

TEST_CASE("compact closes gaps without reordering", "[workspace]") {
    Rig rig;
    const auto presets = rig.add({"One", "Two", "Three"});
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace({presets[0]}, {BankId::D, 4}), rig.stack));
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace({presets[1]}, {BankId::D, 9}), rig.stack));
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace({presets[2]}, {BankId::D, 100}), rig.stack));

    REQUIRE(rig.workspace.apply(rig.workspace.planCompact(BankId::D), rig.stack));
    CHECK(rig.nameAt(BankId::D, 0) == "One");
    CHECK(rig.nameAt(BankId::D, 1) == "Two");
    CHECK(rig.nameAt(BankId::D, 2) == "Three");
    CHECK(rig.workspace.occupiedCount(BankId::D) == 3);
    CHECK_FALSE(rig.workspace.planCompact(BankId::D).ok);

    rig.stack.undo();
    CHECK(rig.nameAt(BankId::D, 100) == "Three");
}

TEST_CASE("a stale plan is not applied", "[workspace][safety]") {
    Rig rig;
    const auto presets = rig.add({"One", "Two"});
    const Plan stale = rig.workspace.planPlace({presets[0]}, {BankId::A, 0});
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace({presets[1]}, {BankId::A, 0}), rig.stack));

    // The slot was free when `stale` was planned and is occupied now.
    CHECK_FALSE(rig.workspace.apply(stale, rig.stack));
    CHECK(rig.nameAt(BankId::A, 0) == "Two");
    CHECK(rig.stack.size() == 1);
}

TEST_CASE("the byte budget is tracked per bank as a warning figure", "[workspace][capacity]") {
    Rig rig;
    // 6 ADD sources = 5434 bytes each; 25 of them exceed 131072 bytes.
    std::vector<Preset> big;
    for (int i = 0; i < 25; ++i) {
        Preset preset;
        auto parsed = ka1::parse(
            makeSingle("Big" + std::to_string(i), {{true}, {true}, {true}, {true}, {true}, {true}}));
        preset.single = std::move(parsed.single);
        preset.structureKnown = parsed.structureKnown;
        big.push_back(std::move(preset));
    }
    const auto stored = rig.library.add(std::move(big));

    const std::vector<PresetPtr> first24(stored.begin(), stored.begin() + 24);
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace(first24, {BankId::A, 0}), rig.stack));
    CHECK(rig.workspace.usedBytes(BankId::A) == 24 * ka1::kMaxPatchSize);
    CHECK_FALSE(rig.workspace.overByteBudget(BankId::A));

    // Exceeding the budget is allowed here and flagged (decision Q3): nothing
    // is written to a bank file from the workspace.
    REQUIRE(rig.workspace.apply(rig.workspace.planPlace({stored[24]}, {BankId::A, 24}), rig.stack));
    CHECK(rig.workspace.overByteBudget(BankId::A));
    CHECK_FALSE(rig.workspace.overByteBudget(BankId::D));
}

TEST_CASE("the workspace notifies on apply, undo and redo", "[workspace]") {
    Rig rig;
    int notifications = 0;
    rig.workspace.setChangedCallback([&notifications] { ++notifications; });
    const auto presets = rig.add({"One"});

    REQUIRE(rig.workspace.apply(rig.workspace.planPlace(presets, {BankId::A, 0}), rig.stack));
    rig.stack.undo();
    rig.stack.redo();
    CHECK(notifications == 3);
}
