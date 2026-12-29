#include "Fixtures.h"

#include "k5000/kaa/Bank.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

using namespace k5000;
using k5000::test::BankEntry;
using k5000::test::SourceSpec;

namespace {

const SourceSpec add{true, 0};
const SourceSpec pcm{false, 400};

} // namespace

TEST_CASE("a contiguous bank round-trips through extraction", "[kaa]") {
    const auto a = test::makeSingle("First   ", {add, pcm});
    const auto b = test::makeSingle("Second  ", {pcm, pcm});
    const auto c = test::makeSingle("Third   ", {add, add, add});

    const auto built = test::makeBank({{0, a, 0}, {1, b, 0}, {2, c, 0}});
    const auto parsed = kaa::parseBank(built.bytes);

    REQUIRE(parsed.usable);
    CHECK(parsed.bank.occupiedSlotCount() == 3);
    CHECK(parsed.bank.baseAddress == built.baseAddress);
    CHECK(parsed.bank.usedBytes() == a.size() + b.size() + c.size());

    const auto extraction = kaa::extractAll(parsed.bank, built.bytes);
    REQUIRE(extraction.patches.size() == 3);
    CHECK(extraction.failedSlots.empty());

    CHECK(extraction.patches[0].payload() == a);
    CHECK(extraction.patches[1].payload() == b);
    CHECK(extraction.patches[2].payload() == c);
    for (const auto& patch : extraction.patches) {
        CHECK(patch.single.validationState == ValidationState::Valid);
        CHECK(patch.payload().size() == patch.single.structuralSize);
    }
}

TEST_CASE("a sparse bank extracts only its occupied slots", "[kaa]") {
    const auto a = test::makeSingle("Slot1   ", {pcm, pcm});
    const auto b = test::makeSingle("Slot64  ", {add, pcm});
    const auto c = test::makeSingle("Slot128 ", {add, add});

    const auto built = test::makeBank({{0, a, 0}, {63, b, 0}, {127, c, 0}});
    const auto parsed = kaa::parseBank(built.bytes);
    REQUIRE(parsed.usable);
    CHECK(parsed.bank.occupiedSlotCount() == 3);

    const auto extraction = kaa::extractAll(parsed.bank, built.bytes);
    REQUIRE(extraction.patches.size() == 3);
    CHECK(extraction.patches[0].slot == 0);
    CHECK(extraction.patches[1].slot == 63);
    CHECK(extraction.patches[2].slot == 127);
    CHECK(extraction.patches[0].payload() == a);
    CHECK(extraction.patches[2].payload() == c);
}

// --------------------------------------------------------------------------
// Invariant A. This is the regression test the whole phase turns on.
// --------------------------------------------------------------------------

TEST_CASE("INVARIANT A: patch length never comes from the pointer delta", "[kaa][invariant]") {
    // A fragmented bank: 96 bytes of dead space sit between patch one and
    // patch two, exactly as in the corpus banks. A parser that computes
    // `size = next_pointer - pointer` would hand back a first patch that is
    // 96 bytes too long, with padding welded onto the end of the payload.
    constexpr std::size_t kGap = 96;

    const auto first = test::makeSingle("Fragment", {add, pcm});
    const auto second = test::makeSingle("AfterGap", {pcm, pcm});

    const auto built = test::makeBank({{0, first, 0}, {1, second, kGap}});
    const auto parsed = kaa::parseBank(built.bytes);
    REQUIRE(parsed.usable);

    // The hazard is real: the pointers really are further apart than the patch.
    const std::uint32_t pointerDelta = parsed.bank.slots[1].patchPointer - parsed.bank.slots[0].patchPointer;
    REQUIRE(pointerDelta == first.size() + kGap);
    REQUIRE(pointerDelta != first.size());

    const auto extraction = kaa::extractAll(parsed.bank, built.bytes);
    REQUIRE(extraction.patches.size() == 2);

    const auto& extracted = extraction.patches[0];
    CHECK(extracted.single.structuralSize == first.size());
    CHECK(extracted.payload().size() == first.size());
    CHECK(extracted.payload().size() != pointerDelta);
    CHECK(extracted.payload() == first);

    // The dead space really does sit between the two patches in the bank, so
    // the equality above is what rules the padding out - not the absence of a
    // particular byte value, which a 7-bit payload may legitimately contain.
    REQUIRE(built.offsets.size() == 2);
    const std::size_t endOfFirst = built.offsets[0] + first.size();
    CHECK(built.offsets[1] == endOfFirst + kGap);
    for (std::size_t i = 0; i < kGap; ++i) {
        CHECK(built.bytes[endOfFirst + i] == 0x7F);
    }

    CHECK(extraction.patches[1].payload() == second);
}

TEST_CASE("INVARIANT A: a stale ADD-kit pointer does not lengthen the patch", "[kaa][invariant]") {
    // A slot carrying an ADD wave kit pointer for a source that does not
    // exist - left behind by a larger patch that previously lived there.
    // 28 corpus slots look like this. Sizing from the pointer count would add
    // a phantom 806-byte wave kit to the payload.
    const auto payload = test::makeSingle("Stale   ", {pcm, pcm});
    REQUIRE(payload.size() == 254);

    const auto built = test::makeBank({{0, payload, 0}}, 0x00344E70, /*staleKitPointerSlot=*/0);
    const auto parsed = kaa::parseBank(built.bytes);
    REQUIRE(parsed.usable);

    // The stale entry is present and is surfaced as a diagnostic.
    CHECK(parsed.bank.slots[0].addWaveKitPointerCount() == 1);
    bool reported = false;
    for (const auto& d : parsed.bank.diagnostics) {
        reported = reported || d.code == DiagnosticCode::BankStaleAddKitPointer;
    }
    CHECK(reported);

    const auto extraction = kaa::extractAll(parsed.bank, built.bytes);
    REQUIRE(extraction.patches.size() == 1);

    // Sized from the descriptors, so the phantom kit is not included.
    CHECK(extraction.patches[0].single.addSourceCount == 0);
    CHECK(extraction.patches[0].single.structuralSize == 254);
    CHECK(extraction.patches[0].payload() == payload);
    CHECK(extraction.patches[0].payload().size() != 254 + ka1::kAddWaveKitSize);
}

namespace {

void setPointer(test::BuiltBank& bank, int slot, int column, std::uint32_t value) {
    const std::size_t at = static_cast<std::size_t>(slot * kaa::kPointersPerSlot + column) * 4;
    for (std::size_t i = 0; i < 4; ++i) {
        bank.bytes[at + i] = static_cast<std::uint8_t>(value >> (24 - 8 * i));
    }
}

/// Slot 2 of 3 holds `patch` with `gap` foreign bytes between its header and its
/// kits, and kit pointers that skip them - as in one corpus bank.
struct DisplacedBank {
    std::vector<std::uint8_t> before = test::makeSingle("Before", {pcm, add}, 0x11);
    std::vector<std::uint8_t> patch = test::makeSingle("Moved", {add, pcm, add}, 0x22);
    std::vector<std::uint8_t> after = test::makeSingle("After", {add, add, add}, 0x33);
    std::size_t header = ka1::addWaveKitOffset(3, 0);
    test::BuiltBank built;
    std::uint32_t pointer = 0; ///< of slot 2

    explicit DisplacedBank(std::size_t gap) {
        std::vector<std::uint8_t> stored(patch.begin(), patch.begin() + static_cast<std::ptrdiff_t>(header));
        stored.insert(stored.end(), gap, 0x55);
        stored.insert(stored.end(), patch.begin() + static_cast<std::ptrdiff_t>(header), patch.end());
        built = test::makeBank({{0, before, 0, {}}, {1, stored, 0, {}}, {2, after, 0, {}}});
        pointer = built.baseAddress + static_cast<std::uint32_t>(before.size());
        setKits(static_cast<std::uint32_t>(header + gap));
    }
    /// Point sources 1 and 3 at kits `distance` bytes behind the patch start.
    void setKits(std::uint32_t distance) {
        setPointer(built, 1, 1, pointer + distance);
        setPointer(built, 1, 3, pointer + distance + 806);
    }
    [[nodiscard]] std::size_t kitsAt(std::size_t gap) const { return built.offsets[1] + header + gap; }
    [[nodiscard]] kaa::ExtractionResult extract() const {
        const auto parsed = kaa::parseBank(built.bytes);
        REQUIRE(parsed.usable);
        auto x = kaa::extractAll(parsed.bank, built.bytes);
        REQUIRE(x.patches.size() == 3);
        CHECK(x.patches[0].payload() == before); // never affected by its neighbour
        CHECK(x.patches[2].payload() == after);
        return x;
    }
    /// The pointers were not followed: the slot reads as it always did.
    void checkNotFollowed() const {
        const auto x = extract();
        CHECK_FALSE(x.patches[1].displacedKitsOffset);
        const auto at = built.bytes.begin() + static_cast<std::ptrdiff_t>(built.offsets[1]);
        CHECK(std::equal(x.patches[1].payload().begin(), x.patches[1].payload().end(), at));
        CHECK(x.patches[1].single.validationState == ValidationState::ChecksumMismatch);
    }
};

} // namespace

TEST_CASE("wave kits away from their header are read through the slot's pointers", "[kaa][displaced]") {
    for (const std::size_t gap : {std::size_t{1}, std::size_t{340}, std::size_t{806}}) {
        CAPTURE(gap);
        const DisplacedBank bank(gap);
        const auto x = bank.extract();
        CHECK(x.failedSlots.empty());
        CHECK(x.patches[1].payload() == bank.patch);
        CHECK(x.patches[1].single.validationState == ValidationState::Valid);
        CHECK(x.patches[1].fileOffset == bank.built.offsets[1]);
        CHECK(x.patches[1].displacedKitsOffset == bank.kitsAt(gap));
        CHECK_FALSE(x.patches[0].displacedKitsOffset);
        // The bank is unusual and says so, once, naming the slot.
        CHECK(x.validationState == ValidationState::UnsupportedVariant);
        REQUIRE(x.diagnostics.size() == 1);
        CHECK(x.diagnostics[0].code == DiagnosticCode::BankKitsDisplaced);
        CHECK(x.diagnostics[0].detail == "slot 2");
    }
}

TEST_CASE("kit pointers are not followed without a complete, intact set of kits", "[kaa][displaced]") {
    DisplacedBank bank(340);
    SECTION("one of the kits they name is damaged") {
        bank.built.bytes[bank.kitsAt(340) + ka1::kAddWaveKitSize + 5] ^= 1;
        bank.checkNotFollowed();
    }
    SECTION("one pointer is missing") {
        setPointer(bank.built, 1, 3, 0);
        bank.checkNotFollowed();
    }
    SECTION("the pointers are not one run in source order") {
        setPointer(bank.built, 1, 1, bank.pointer + static_cast<std::uint32_t>(bank.header) + 340 + 806);
        setPointer(bank.built, 1, 3, bank.pointer + static_cast<std::uint32_t>(bank.header) + 340);
        bank.checkNotFollowed();
    }
    SECTION("they name intact kits of the next patch") {
        const std::size_t kits = bank.built.offsets[2] + ka1::addWaveKitOffset(3, 0);
        bank.setKits(static_cast<std::uint32_t>(kits - bank.built.offsets[1]));
        bank.checkNotFollowed();
    }
    SECTION("they name intact kits of a patch whose slot was cleared") {
        // Its bytes are still there, between this patch and the next one.
        const auto deleted = test::makeSingle("Deleted", {add, add, add}, 0x44);
        bank.built = test::makeBank(
            {{0, bank.before, 0, {}}, {1, bank.patch, 0, {}}, {2, bank.after, deleted.size(), deleted}});
        bank.built.bytes[bank.kitsAt(0) + 5] ^= 1;
        bank.built.bytes[bank.kitsAt(0) + ka1::kAddWaveKitSize + 5] ^= 1;
        const std::size_t kits = bank.patch.size() + ka1::addWaveKitOffset(3, 0);
        bank.setKits(static_cast<std::uint32_t>(kits)); // its first two kits
        bank.checkNotFollowed();
        bank.setKits(static_cast<std::uint32_t>(kits + ka1::kAddWaveKitSize)); // its last two
        bank.checkNotFollowed();
    }
    SECTION("a kit in the normal place is intact and not one of them") {
        bank = DisplacedBank(2 * ka1::kAddWaveKitSize + 40);
        const auto kits = bank.built.bytes.begin() + static_cast<std::ptrdiff_t>(bank.kitsAt(0));
        std::copy_n(kits + 2 * ka1::kAddWaveKitSize + 40, ka1::kAddWaveKitSize, kits);
        bank.checkNotFollowed();
    }
    SECTION("they name an intact kit in front of the patch") {
        const std::size_t kit = bank.built.offsets[0] + ka1::addWaveKitOffset(2, 0);
        bank.setKits(static_cast<std::uint32_t>(kit) - static_cast<std::uint32_t>(bank.built.offsets[1]));
        bank.checkNotFollowed();
    }
    SECTION("they lead outside the data region") {
        bank.setKits(static_cast<std::uint32_t>(kaa::kDataRegionSize));
        bank.checkNotFollowed();
        bank.setKits(0xF0000000u);
        bank.checkNotFollowed();
    }
    SECTION("the used data ends before them") {
        const std::uint32_t end = bank.pointer + static_cast<std::uint32_t>(bank.header) + 340 + 806;
        for (std::size_t i = 0; i < 4; ++i) {
            bank.built.bytes[kaa::kEndOfDataPointerOffset + i] =
                static_cast<std::uint8_t>(end >> (24 - 8 * i));
        }
        bank.checkNotFollowed();
    }
    SECTION("the header itself fails its checksum") {
        bank.built.bytes[bank.built.offsets[1] + ka1::kNameOffset] ^= 1;
        bank.checkNotFollowed();
    }
}

TEST_CASE("intact kits behind the header win over differing pointers", "[kaa][displaced]") {
    DisplacedBank bank(0);
    // Behind the patch: a second intact pair of kits that the pointers name.
    const auto decoy = test::makeSingle("Decoy", {add, add}, 0x44);
    bank.built = test::makeBank(
        {{0, bank.before, 0, {}}, {1, bank.patch, 0, {}}, {2, bank.after, decoy.size(), decoy}});
    bank.setKits(static_cast<std::uint32_t>(bank.patch.size() + ka1::addWaveKitOffset(2, 0)));
    const auto x = bank.extract();
    CHECK(x.patches[1].payload() == bank.patch);
    CHECK_FALSE(x.patches[1].displacedKitsOffset);
    CHECK(x.validationState == ValidationState::Valid);
}

TEST_CASE("a patch with a damaged kit in its normal place stays as it is", "[kaa][displaced]") {
    DisplacedBank bank(0); // pointers and structure agree
    bank.built.bytes[bank.kitsAt(0) + 5] ^= 1;
    bank.checkNotFollowed();
}

TEST_CASE("a bank whose every slot fails its checksum reports the base, not the slots", "[kaa][malformed]") {
    // The base address is derived, not read: it is the lowest address any
    // pointer still names. Delete the patches that sat at the start of the data
    // region and that assumption breaks - the derived base is now too high, and
    // every slot in the bank reads bytes belonging to something else.
    //
    // Here the two deleted patches are still physically present (deletion only
    // clears the pointer table), so every slot parses cleanly and only the
    // checksum objects. Reported per slot, that reads as two damaged patches.
    // It is one damaged assumption, and the bank-level diagnostic says so.
    auto ghost = test::makeSingle("Deleted ", {pcm, pcm});
    REQUIRE(ghost.size() == 254);
    ghost[ka1::kChecksumOffset] = static_cast<std::uint8_t>((ghost[ka1::kChecksumOffset] + 5) & 0x7F);

    std::vector<std::uint8_t> dead;
    dead.insert(dead.end(), ghost.begin(), ghost.end());
    dead.insert(dead.end(), ghost.begin(), ghost.end());

    const auto a = test::makeSingle("Live A  ", {pcm, pcm});
    const auto b = test::makeSingle("Live B  ", {pcm, pcm});
    const auto built = test::makeBank({{0, a, dead.size(), dead}, {1, b, 0, {}}});

    const auto parsed = kaa::parseBank(built.bytes);
    REQUIRE(parsed.usable);

    const auto extraction = kaa::extractAll(parsed.bank, built.bytes);
    REQUIRE(extraction.patches.size() == 2);
    for (const auto& patch : extraction.patches) {
        CHECK_FALSE(patch.single.checksumMatches());
    }

    CHECK(extraction.baseAddressSuspect);
    bool reported = false;
    for (const auto& d : extraction.diagnostics) {
        reported = reported || d.code == DiagnosticCode::BankBaseAddressSuspect;
    }
    CHECK(reported);
    CHECK(extraction.validationState == ValidationState::Malformed);
}

TEST_CASE("one bad patch is not blamed on the base address", "[kaa][malformed]") {
    // The counterpart to the test above. A single mismatching patch among
    // healthy ones is a damaged patch, and calling that a base-address failure
    // would trade a precise report for a dramatic one.
    const auto good = test::makeSingle("Good    ", {pcm, pcm});
    auto bad = test::makeSingle("Bad     ", {pcm, pcm});
    bad[ka1::kChecksumOffset] = static_cast<std::uint8_t>((bad[ka1::kChecksumOffset] + 1) & 0x7F);

    const auto built = test::makeBank({{0, good, 0, {}}, {1, bad, 0, {}}});
    const auto parsed = kaa::parseBank(built.bytes);
    REQUIRE(parsed.usable);

    const auto extraction = kaa::extractAll(parsed.bank, built.bytes);
    REQUIRE(extraction.patches.size() == 2);
    CHECK_FALSE(extraction.baseAddressSuspect);
    for (const auto& d : extraction.diagnostics) {
        CHECK(d.code != DiagnosticCode::BankBaseAddressSuspect);
    }
}

TEST_CASE("extraction is byte preservation", "[kaa][preservation]") {
    // Deliberately imperfect input: the stored checksum is wrong. Extraction
    // must hand back exactly those bytes, wrong checksum included.
    auto payload = test::makeSingle("Preserve", {add, pcm});
    payload[ka1::kChecksumOffset] = static_cast<std::uint8_t>((payload[ka1::kChecksumOffset] + 3) & 0x7F);

    const auto built = test::makeBank({{5, payload, 0}});
    const auto parsed = kaa::parseBank(built.bytes);
    REQUIRE(parsed.usable);

    const auto extraction = kaa::extractAll(parsed.bank, built.bytes);
    REQUIRE(extraction.patches.size() == 1);

    const auto& extracted = extraction.patches[0];
    CHECK(extracted.payload() == payload);
    CHECK(extracted.single.validationState == ValidationState::ChecksumMismatch);
    CHECK_FALSE(extracted.single.checksumMatches());
    // The bad checksum byte survives untouched - no rewrite on the read path.
    CHECK(extracted.payload()[ka1::kChecksumOffset] == payload[ka1::kChecksumOffset]);
}

TEST_CASE("a bank of the wrong size is rejected", "[kaa][malformed]") {
    std::vector<std::uint8_t> bytes(kaa::kFileSize - 1, 0);
    const auto parsed = kaa::parseBank(bytes);

    CHECK_FALSE(parsed.usable);
    CHECK(parsed.bank.validationState == ValidationState::Malformed);
    bool reported = false;
    for (const auto& d : parsed.bank.diagnostics) {
        reported = reported || d.code == DiagnosticCode::BankUnexpectedFileSize;
    }
    CHECK(reported);
}

TEST_CASE("an empty bank is rejected rather than reported as valid", "[kaa][malformed]") {
    const std::vector<std::uint8_t> bytes(kaa::kFileSize, 0);
    const auto parsed = kaa::parseBank(bytes);

    CHECK_FALSE(parsed.usable);
    bool reported = false;
    for (const auto& d : parsed.bank.diagnostics) {
        reported = reported || d.code == DiagnosticCode::BankNoOccupiedSlots;
    }
    CHECK(reported);
}

TEST_CASE("a slot pointing outside the data region fails loudly", "[kaa][malformed]") {
    const auto payload = test::makeSingle("Valid   ", {pcm, pcm});
    auto built = test::makeBank({{0, payload, 0}, {1, payload, 0}});

    // Push slot 2 far past the end of the data region.
    const std::size_t row = 1 * kaa::kPointersPerSlot * 4;
    const std::uint32_t bad = built.baseAddress + static_cast<std::uint32_t>(kaa::kDataRegionSize) + 16;
    built.bytes[row] = static_cast<std::uint8_t>((bad >> 24) & 0xFF);
    built.bytes[row + 1] = static_cast<std::uint8_t>((bad >> 16) & 0xFF);
    built.bytes[row + 2] = static_cast<std::uint8_t>((bad >> 8) & 0xFF);
    built.bytes[row + 3] = static_cast<std::uint8_t>(bad & 0xFF);

    const auto parsed = kaa::parseBank(built.bytes);
    REQUIRE(parsed.usable);

    const auto extraction = kaa::extractAll(parsed.bank, built.bytes);
    CHECK(extraction.patches.size() == 1);
    REQUIRE(extraction.failedSlots.size() == 1);
    CHECK(extraction.failedSlots[0] == 1);
    CHECK(extraction.validationState == ValidationState::Malformed);
}

TEST_CASE("a slot whose patch is malformed is reported, not silently dropped", "[kaa][malformed]") {
    const auto good = test::makeSingle("Good    ", {pcm, pcm});
    auto bad = test::makeSingle("Bad     ", {pcm, pcm});
    bad[ka1::kSourceCountOffset] = 0; // impossible

    const auto built = test::makeBank({{0, good, 0}, {1, bad, 0}});
    const auto parsed = kaa::parseBank(built.bytes);
    REQUIRE(parsed.usable);

    const auto extraction = kaa::extractAll(parsed.bank, built.bytes);
    CHECK(extraction.patches.size() == 1);
    REQUIRE(extraction.failedSlots.size() == 1);
    CHECK(extraction.failedSlots[0] == 1);
    CHECK_FALSE(extraction.diagnostics.empty());
}

TEST_CASE("bank capacity is bounded by slots and by bytes", "[kaa][capacity]") {
    CHECK(kaa::kMaxPatches == 128);
    CHECK(kaa::kPatchDataBudget == 131072);
    CHECK(kaa::kFileSize == kaa::kHeaderSize + kaa::kDataRegionSize);
    CHECK(kaa::kFileSize == 134660);
    CHECK(kaa::kHeaderSize == 0x0E04);

    const auto payload = test::makeSingle("Budget  ", {add, add});
    const auto built = test::makeBank({{0, payload, 0}});
    const auto parsed = kaa::parseBank(built.bytes);
    REQUIRE(parsed.usable);
    CHECK(parsed.bank.usedBytes() == payload.size());
    CHECK(parsed.bank.freeBytes() == kaa::kPatchDataBudget - payload.size());
}
