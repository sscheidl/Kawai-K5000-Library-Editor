// K5000 SysEx codecs (stage E4), on synthetic patches.

#include "Fixtures.h"

#include "k5000/ka1/Parser.h"
#include "k5000/sysex/K5000.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <random>
#include <string>
#include <vector>

using namespace k5000;
using namespace k5000::sysex;
using test::makeSingle;

namespace {

const test::SourceSpec add{true, 0};
const test::SourceSpec pcm{false, 400};

std::vector<std::uint8_t> makeMultiBytes(const std::string& name, int instrument) {
    std::vector<std::uint8_t> m(103, 0x10);
    for (std::size_t i = 0; i < 8; ++i) {
        m[39 + i] = i < name.size() ? static_cast<std::uint8_t>(name[i]) : ' ';
    }
    for (std::size_t s = 0; s < 4; ++s) {
        m[55 + 12 * s] = static_cast<std::uint8_t>(instrument >> 7);
        m[55 + 12 * s + 1] = static_cast<std::uint8_t>(instrument & 0x7F);
    }
    m[0] = kc1::computeChecksum(m).value();
    return m;
}

} // namespace

TEST_CASE("a one-Single dump is the KA1 bytes in the documented frame", "[sysex][k5000]") {
    const auto patch = makeSingle("Pad", {add, pcm});
    const EncodeResult r = encodeOneSingle(3, SingleBank::D, 41, patch);
    REQUIRE(r.ok);
    const std::vector<std::uint8_t> head{0xF0, 0x40, 0x03, 0x20, 0x00, 0x0A, 0x00, 0x02, 41};
    CHECK(std::equal(head.begin(), head.end(), r.frame.begin()));
    CHECK(r.frame.size() == patch.size() + 10);
    CHECK(r.frame.back() == 0xF7);
    CHECK(std::equal(patch.begin(), patch.end(), r.frame.begin() + 9));
    // The name sits at message offset 49 and the checksum at 9.
    CHECK(r.frame[49] == 'P');
    CHECK(r.frame[9] == patch[0]);

    CHECK(classify(r.frame).type == MessageType::OneSingleDump);
    CHECK(classify(r.frame).channel == 3);
    const DecodedSingles d = decodeSingles(r.frame);
    REQUIRE(d.recognised);
    CHECK(d.validationState == ValidationState::Valid);
    CHECK(d.bank == SingleBank::D);
    REQUIRE(d.singles.size() == 1);
    CHECK(d.singles[0].slot == 41);
    CHECK(d.singles[0].single.rawPayload == patch);
}

TEST_CASE("only healthy patches and sane addresses are encoded", "[sysex][k5000]") {
    auto bad = makeSingle("Bad", {pcm});
    bad[0] ^= 1;
    CHECK_FALSE(encodeOneSingle(0, SingleBank::A, 0, bad).ok);
    CHECK_FALSE(encodeOneSingle(0, SingleBank::A, 128, makeSingle("X", {pcm})).ok);
    CHECK_FALSE(encodeOneSingle(16, SingleBank::A, 0, makeSingle("X", {pcm})).ok);
    auto trailing = makeSingle("T", {pcm});
    trailing.push_back(0);
    CHECK_FALSE(encodeOneSingle(0, SingleBank::A, 0, trailing).ok);
}

TEST_CASE("the tone map packs seven slots per byte, least significant bit first", "[sysex][k5000]") {
    ToneMap map;
    map.set(0);
    map.set(6);
    map.set(7);
    map.set(126);
    map.set(127);
    const auto bytes = encodeToneMap(map);
    CHECK(bytes[0] == 0x41);
    CHECK(bytes[1] == 0x01);
    CHECK(bytes[18] == 0x03);
    CHECK(decodeToneMap(bytes) == map);

    std::mt19937 rng(7);
    for (int round = 0; round < 100; ++round) {
        ToneMap random;
        for (int slot = 0; slot < 128; ++slot) {
            random.set(static_cast<std::size_t>(slot), (rng() & 1u) != 0);
        }
        REQUIRE(decodeToneMap(encodeToneMap(random)) == random);
    }
    auto beyond = bytes;
    beyond[18] = 0x04; // slot 129 does not exist
    CHECK_FALSE(decodeToneMap(beyond));
    beyond[18] = 0x03;
    beyond[3] = 0x80;
    CHECK_FALSE(decodeToneMap(beyond));
    CHECK_FALSE(decodeToneMap(std::vector<std::uint8_t>(18, 0)));
}

TEST_CASE("a Single bank dump holds the patches in slot order with no filler", "[sysex][k5000]") {
    const auto p0 = makeSingle("First", {add, add});
    const auto p5 = makeSingle("Middle", {pcm});
    const auto p127 = makeSingle("Last", {pcm, add, pcm});
    const EncodeResult r = encodeSingleBlock(0, SingleBank::E, {{127, p127}, {0, p0}, {5, p5}});
    REQUIRE(r.ok);
    CHECK(r.frame.size() == 8 + 19 + p0.size() + p5.size() + p127.size() + 1);
    CHECK(r.frame[3] == 0x21);
    CHECK(r.frame[7] == 0x03);
    CHECK(classify(r.frame).type == MessageType::SingleBlockDump);
    CHECK(std::equal(p0.begin(), p0.end(), r.frame.begin() + 27));

    const DecodedSingles d = decodeSingles(r.frame);
    CHECK(d.validationState == ValidationState::Valid);
    CHECK(d.bank == SingleBank::E);
    REQUIRE(d.singles.size() == 3);
    CHECK(d.singles[0].slot == 0);
    CHECK(d.singles[1].slot == 5);
    CHECK(d.singles[2].slot == 127);
    CHECK(d.singles[0].single.rawPayload == p0);
    CHECK(d.singles[1].single.rawPayload == p5);
    CHECK(d.singles[2].single.rawPayload == p127);
}

TEST_CASE("a bank dump is refused when empty, duplicated, unhealthy or for bank B", "[sysex][k5000]") {
    const auto p = makeSingle("P", {pcm});
    CHECK_FALSE(encodeSingleBlock(0, SingleBank::A, {}).ok);
    CHECK_FALSE(encodeSingleBlock(0, SingleBank::A, {{1, p}, {1, p}}).ok);
    CHECK_FALSE(encodeSingleBlock(0, SingleBank::A, {{128, p}}).ok);
    CHECK_FALSE(encodeSingleBlock(0, SingleBank::B, {{0, p}}).ok);
    auto bad = p;
    bad[0] ^= 1;
    CHECK_FALSE(encodeSingleBlock(0, SingleBank::A, {{0, p}, {1, bad}}).ok);
}

TEST_CASE("a patch with a high-bit byte is never framed, though its checksum still matches",
          "[sysex][k5000]") {
    auto patch = makeSingle("High", {pcm});
    patch[1] ^= 0x80; // invisible to the 7-bit checksum
    REQUIRE(ka1::parse(patch).state() == ValidationState::Valid);
    const EncodeResult one = encodeOneSingle(0, SingleBank::A, 0, patch);
    CHECK_FALSE(one.ok);
    CHECK(one.message.find("0x80") != std::string::npos);
    CHECK_FALSE(encodeSingleBlock(0, SingleBank::A, {{0, makeSingle("Ok", {pcm})}, {1, patch}}).ok);
}

TEST_CASE("a bank dump larger than a bank's memory is refused", "[sysex][k5000]") {
    const auto big = makeSingle("Big", {add, add, add, add, add, add}); // 5414 bytes
    std::vector<BlockEntry> entries;
    for (int slot = 0; slot < 24; ++slot) {
        entries.push_back({slot, big}); // 129936 bytes: fits
    }
    CHECK(encodeSingleBlock(0, SingleBank::A, entries).ok);
    entries.push_back({24, big}); // 135350 bytes: does not
    const EncodeResult over = encodeSingleBlock(0, SingleBank::A, entries);
    CHECK_FALSE(over.ok);
    CHECK(over.message.find("131072") != std::string::npos);
}

TEST_CASE("a damaged bank dump is reported, never repaired", "[sysex][k5000]") {
    const auto p0 = makeSingle("One", {add});
    const auto p1 = makeSingle("Two", {pcm, pcm});
    const auto p2 = makeSingle("Three", {pcm});
    const Frame good = encodeSingleBlock(0, SingleBank::A, {{0, p0}, {1, p1}, {2, p2}}).frame;

    SECTION("a bad ADD kit checksum is a warning on that patch") {
        Frame f = good;
        f[27 + ka1::addWaveKitOffset(1, 0)] ^= 1;
        const DecodedSingles d = decodeSingles(f);
        CHECK(d.validationState == ValidationState::ChecksumMismatch);
        REQUIRE(d.singles.size() == 3);
        CHECK(d.singles[0].single.validationState == ValidationState::ChecksumMismatch);
        CHECK(d.singles[1].single.validationState == ValidationState::Valid);
    }
    SECTION("an unreadable patch stops the walk; later slots are listed as unreadable") {
        Frame f = good;
        f[27 + p0.size() + ka1::kSourceCountOffset] = 0; // slot 2: source count 0
        const DecodedSingles d = decodeSingles(f);
        CHECK(d.singles.size() == 1);
        CHECK(d.unreadableSlots == std::vector<int>{1, 2});
        CHECK(d.validationState == ValidationState::Malformed);
    }
    SECTION("bytes after the last patch") {
        Frame f = good;
        f.insert(f.end() - 1, {0x00, 0x00});
        CHECK(decodeSingles(f).validationState == ValidationState::Malformed);
    }
    SECTION("cut short") {
        Frame f(good.begin(), good.end() - 50);
        f.push_back(0xF7);
        const DecodedSingles d = decodeSingles(f);
        CHECK(d.validationState >= ValidationState::Truncated);
        CHECK_FALSE(d.unreadableSlots.empty());
    }
    SECTION("an empty tone map") {
        Frame f = good;
        std::fill(f.begin() + 8, f.begin() + 27, 0x00);
        CHECK(decodeSingles(f).validationState == ValidationState::Malformed);
    }
    SECTION("an unknown bank byte") {
        Frame f = good;
        f[7] = 0x05;
        CHECK(decodeSingles(f).diagnostics.front().code == DiagnosticCode::SysexBankUnknown);
    }
}

namespace {

/// `blocks` leftover blocks inserted into the message at `at`. `copy` repeats
/// the bytes that follow, as most real dumps do; otherwise it is filler.
Frame withSurplus(Frame f, std::size_t at, std::size_t blocks, bool copy) {
    std::vector<std::uint8_t> surplus(blocks * ka1::kAddWaveKitSize, 0x11);
    if (copy) {
        std::copy_n(f.begin() + static_cast<std::ptrdiff_t>(at), surplus.size(), surplus.begin());
    }
    f.insert(f.begin() + static_cast<std::ptrdiff_t>(at), surplus.begin(), surplus.end());
    return f;
}

std::size_t surplusBlocks(const DecodedSingles& d) {
    std::size_t blocks = 0;
    for (const Diagnostic& diagnostic : d.diagnostics) {
        if (diagnostic.code == DiagnosticCode::SysexSurplusBlocks) {
            blocks += static_cast<std::size_t>(diagnostic.actual.value());
        }
    }
    return blocks;
}

} // namespace

TEST_CASE("leftover wave-kit blocks between patches are skipped and reported", "[sysex][k5000][surplus]") {
    const std::vector<BlockEntry> entries{{0, makeSingle("One", {pcm, pcm}, 3)},
                                          {4, makeSingle("Two", {add, pcm, add}, 5)},
                                          {9, makeSingle("Three", {pcm, pcm, pcm}, 7)},
                                          {127, makeSingle("Four", {add}, 9)}};
    const Frame good = encodeSingleBlock(0, SingleBank::A, entries).frame;
    const std::size_t afterOne = 27 + entries[0].patch.size();
    const std::size_t afterTwo = afterOne + entries[1].patch.size();

    const auto readsAll = [&](const Frame& f, std::size_t blocks) {
        const DecodedSingles d = decodeSingles(f);
        CHECK(d.unreadableSlots.empty());
        CHECK(d.validationState == ValidationState::UnsupportedVariant); // never passed off as clean
        CHECK(surplusBlocks(d) == blocks);
        REQUIRE(d.singles.size() == entries.size());
        for (std::size_t i = 0; i < entries.size(); ++i) {
            CHECK(d.singles[i].slot == entries[i].slot);
            CHECK(d.singles[i].single.rawPayload == entries[i].patch);
            CHECK(d.singles[i].single.validationState == ValidationState::Valid);
        }
    };
    SECTION("a copy of what follows: the copied header must not win with the wrong kits") {
        readsAll(withSurplus(good, afterOne, 1, true), 1);
        readsAll(withSurplus(good, afterOne, 2, true), 2);
    }
    SECTION("filler, also behind a patch that has kits of its own") {
        readsAll(withSurplus(good, afterOne, 4, false), 4);
        readsAll(withSurplus(good, afterTwo, 1, false), 1);
    }
    SECTION("in two places, and at the very end") {
        readsAll(withSurplus(withSurplus(good, afterTwo, 1, false), afterOne, 1, true), 2);
        readsAll(withSurplus(good, good.size() - 1, 1, false), 1);
    }
    SECTION("a damaged kit elsewhere does not stop the search and stays reported") {
        Frame f = good;
        const std::size_t four = afterTwo + entries[2].patch.size();
        f[four + ka1::addWaveKitOffset(1, 0)] ^= 1;
        const DecodedSingles d = decodeSingles(withSurplus(f, afterOne, 1, true));
        REQUIRE(d.singles.size() == 4);
        CHECK(surplusBlocks(d) == 1);
        CHECK(d.singles[1].single.rawPayload == entries[1].patch);
        CHECK(d.singles[3].single.validationState == ValidationState::ChecksumMismatch);
    }
    SECTION("damaged kits in the repeated patch: only that slot is left out") {
        Frame f = good;
        f[afterOne + ka1::addWaveKitOffset(3, 1)] ^= 1;
        const DecodedSingles d = decodeSingles(withSurplus(f, afterOne, 1, true));
        CHECK(d.validationState == ValidationState::StructurallyAmbiguous);
        CHECK(d.unreadableSlots == std::vector<int>{4});
        REQUIRE(d.singles.size() == 3);
        CHECK(d.singles[0].single.rawPayload == entries[0].patch);
        CHECK(d.singles[1].single.rawPayload == entries[2].patch);
        CHECK(d.singles[2].single.rawPayload == entries[3].patch);
    }
    SECTION("a surplus that is not a whole number of blocks is not skipped") {
        Frame f = withSurplus(good, afterOne, 1, false);
        f.erase(f.begin() + static_cast<std::ptrdiff_t>(afterOne));
        const DecodedSingles d = decodeSingles(f);
        CHECK(surplusBlocks(d) == 0);
        CHECK(d.validationState == ValidationState::Malformed);
    }
}

TEST_CASE("a reading with fewer damaged kits is not preferred", "[sysex][k5000][surplus]") {
    // The real patch has two bad kits; read from the stale header in front of
    // it, only one of six fails. Fewer errors must not win with wrong bytes.
    auto big = makeSingle("Big", {add, add, add, add, add, add}, 3);
    const auto first = makeSingle("One", {pcm}, 5);
    Frame f = encodeSingleBlock(0, SingleBank::A, {{0, first}, {1, big}}).frame;
    const std::size_t at = 27 + first.size();
    f[at + ka1::addWaveKitOffset(6, 4) + 10] ^= 1;
    f[at + ka1::addWaveKitOffset(6, 5) + 10] ^= 1;
    for (std::size_t blocks = 2; blocks <= 4; ++blocks) {
        const DecodedSingles d = decodeSingles(withSurplus(f, at, blocks, true));
        REQUIRE(d.singles.size() == 1);
        CHECK(d.singles[0].single.rawPayload == first);
        CHECK(d.unreadableSlots == std::vector<int>{1});
    }
}

TEST_CASE("two different patches that fit the same slot are not guessed between", "[sysex][k5000][surplus]") {
    const auto first = makeSingle("One", {pcm}, 3);
    const auto a = makeSingle("Left", {pcm, pcm}, 5);
    auto b = makeSingle("Right", {pcm, pcm}, 7);
    SECTION("both intact") {}
    SECTION("the later one with a damaged kit") {
        b = makeSingle("Right", {pcm, add}, 7);
        b[ka1::addWaveKitOffset(2, 0) + 10] ^= 1;
    }
    Frame f = encodeSingleBlock(0, SingleBank::A, {{0, first}, {1, a}}).frame;
    // Behind `first`, two patches one block apart: either may be slot 2.
    f.pop_back();
    f.resize(f.size() + ka1::kAddWaveKitSize - a.size(), 0x11);
    f.insert(f.end(), b.begin(), b.end());
    f.push_back(0xF7);
    const DecodedSingles d = decodeSingles(f);
    CHECK(d.validationState == ValidationState::StructurallyAmbiguous);
    REQUIRE(d.singles.size() == 1);
    CHECK(d.singles[0].single.rawPayload == first);
    CHECK(d.unreadableSlots == std::vector<int>{1});
}

TEST_CASE("slots 127 and 128 follow unmarked, as a K5000 sends them", "[sysex][k5000][unannounced]") {
    // Seen on a K5000S: its dumps never mark the last two slots.
    const auto unmarked = [](std::vector<BlockEntry> entries) {
        Frame f = encodeSingleBlock(0, SingleBank::F, std::move(entries)).frame;
        f[8 + 18] = 0;
        return f;
    };
    const auto last = makeSingle("Last", {pcm, add}, 9);
    const auto butOne = makeSingle("ButOne", {add}, 4);

    SECTION("both: read at their slots, and the dump is Valid") {
        const Frame f = unmarked({{0, makeSingle("One", {pcm}, 3)}, {126, butOne}, {127, last}});
        const DecodedSingles d = decodeSingles(f);
        CHECK(d.validationState == ValidationState::Valid);
        REQUIRE(d.singles.size() == 3);
        CHECK(d.singles[1].slot == 126);
        CHECK(d.singles[1].single.rawPayload == butOne);
        CHECK(d.singles[2].slot == 127);
        CHECK(d.singles[2].single.rawPayload == last);
        REQUIRE(d.diagnostics.size() == 1);
        CHECK(d.diagnostics[0].code == DiagnosticCode::SysexLastSlotsUnmarked);
    }
    SECTION("both in a bank that holds nothing else") {
        const DecodedSingles d = decodeSingles(unmarked({{126, butOne}, {127, last}}));
        CHECK(d.validationState == ValidationState::Valid);
        REQUIRE(d.singles.size() == 2);
        CHECK(d.singles[0].slot == 126);
        CHECK(d.singles[1].slot == 127);
    }
    SECTION("one alone is slot 127 or 128, which the dump does not say: reported, not placed") {
        for (const int slot : {126, 127}) {
            const DecodedSingles d = decodeSingles(unmarked({{slot, last}}));
            CHECK(d.validationState == ValidationState::StructurallyAmbiguous);
            CHECK(d.singles.empty());
            REQUIRE(d.diagnostics.size() == 1);
            CHECK(d.diagnostics[0].code == DiagnosticCode::SysexUnannouncedPatch);
            CHECK(d.diagnostics[0].detail == "\"Last\"");
        }
    }
    SECTION("an empty tone map with nothing behind it is still refused") {
        Frame f = unmarked({{127, last}});
        f.erase(f.begin() + 27, f.end() - 1);
        const DecodedSingles d = decodeSingles(f);
        CHECK(d.validationState == ValidationState::Malformed);
        REQUIRE(d.diagnostics.size() == 1);
        CHECK(d.diagnostics[0].code == DiagnosticCode::SysexToneMapEmpty);
    }
}

TEST_CASE("one patch more than the tone map marks is reported, not placed", "[sysex][k5000][unannounced]") {
    const auto extra = makeSingle("Extra", {pcm, add}, 9);
    std::vector<BlockEntry> entries{{0, makeSingle("One", {pcm, pcm}, 3)},
                                    {1, makeSingle("Two", {add, pcm}, 5)},
                                    {2, makeSingle("Three", {pcm}, 7)}};
    // The dump a complete bank gives, with the bit of its last slot cleared.
    const auto withoutBit = [&entries, &extra](int slot, int cleared) {
        auto all = entries;
        all.push_back({slot, extra});
        Frame f = encodeSingleBlock(0, SingleBank::A, all).frame;
        f[8 + static_cast<std::size_t>(cleared / 7)] &= static_cast<std::uint8_t>(~(1u << (cleared % 7)));
        return f;
    };
    const auto codes = [](const DecodedSingles& d, DiagnosticCode code) {
        return std::count_if(d.diagnostics.begin(), d.diagnostics.end(),
                             [code](const Diagnostic& x) { return x.code == code; });
    };
    const auto checkMalformed = [&codes](const Frame& f) {
        const DecodedSingles d = decodeSingles(f);
        CHECK(d.validationState == ValidationState::Malformed);
        CHECK(codes(d, DiagnosticCode::SysexUnannouncedPatch) == 0);
        CHECK(codes(d, DiagnosticCode::SysexTrailingBytes) == 1);
    };

    SECTION("whatever slot behind the marked ones it had") {
        for (const int slot : {3, 126, 127}) {
            CAPTURE(slot);
            const Frame f = withoutBit(slot, slot);
            const DecodedSingles d = decodeSingles(f);
            CHECK(d.validationState == ValidationState::StructurallyAmbiguous);
            CHECK(d.unreadableSlots.empty());
            REQUIRE(d.singles.size() == entries.size());
            for (std::size_t i = 0; i < entries.size(); ++i) {
                CHECK(d.singles[i].slot == entries[i].slot);
                CHECK(d.singles[i].single.rawPayload == entries[i].patch);
            }
            REQUIRE(d.diagnostics.size() == 1);
            const Diagnostic& x = d.diagnostics[0];
            CHECK(x.code == DiagnosticCode::SysexUnannouncedPatch);
            CHECK(x.expected == 3);
            CHECK(x.actual == 4);
            CHECK(x.detail == "\"Extra\"");
            CHECK(x.message().find("left out the last patch at offset 0x") != std::string::npos);
            REQUIRE(x.offset);
            CHECK(std::equal(extra.begin(), extra.end(), f.begin() + static_cast<std::ptrdiff_t>(*x.offset)));
            CHECK(*x.offset + extra.size() + 1 == f.size());
        }
    }
    SECTION("also when a marked patch has a damaged wave kit: its place is still known") {
        Frame f = withoutBit(127, 127);
        const std::size_t end = 27 + entries[0].patch.size() + entries[1].patch.size();
        f[end - 1] ^= 1;
        const DecodedSingles d = decodeSingles(f);
        CHECK(d.validationState == ValidationState::StructurallyAmbiguous);
        CHECK(codes(d, DiagnosticCode::SysexUnannouncedPatch) == 1);
        REQUIRE(d.singles.size() == 3);
        CHECK(d.singles[1].single.validationState == ValidationState::ChecksumMismatch);
    }
    SECTION("an extra patch in between shifts those behind it, which is why the dump is ambiguous") {
        Frame f = encodeSingleBlock(0, SingleBank::A, entries).frame;
        f.insert(f.begin() + 27 + static_cast<std::ptrdiff_t>(entries[0].patch.size()), extra.begin(),
                 extra.end());
        const DecodedSingles d = decodeSingles(f);
        CHECK(d.validationState == ValidationState::StructurallyAmbiguous);
        REQUIRE(d.singles.size() == 3);
        CHECK(d.singles[0].single.rawPayload == entries[0].patch);
        CHECK(d.singles[1].single.rawPayload == extra);
        CHECK(d.singles[2].slot == 2);
        CHECK(d.singles[2].single.rawPayload == entries[1].patch); // belongs in slot 1
        REQUIRE(d.diagnostics.size() == 1);
        CHECK(d.diagnostics[0].code == DiagnosticCode::SysexUnannouncedPatch);
        CHECK(d.diagnostics[0].detail == "\"Three\"");
    }
    SECTION("also with gaps between the marked ones, as long as the last two slots are unmarked") {
        const DecodedSingles d = decodeSingles(withoutBit(3, 1)); // slots 1, 3 and 4 are marked
        CHECK(d.validationState == ValidationState::StructurallyAmbiguous);
        CHECK(codes(d, DiagnosticCode::SysexUnannouncedPatch) == 1);
    }
    SECTION("not when a last slot is marked and the missing one could lie between") {
        entries[2].slot = 127;
        checkMalformed(withoutBit(9, 9)); // slots 1, 2 and 128 are marked
    }
    SECTION("not when it is damaged") {
        Frame f = withoutBit(127, 127);
        SECTION("in its header") {
            f[f.size() - 1 - extra.size() + 45] ^= 1;
        }
        SECTION("in a wave kit") {
            f[f.size() - 2] ^= 1;
        }
        checkMalformed(f);
    }
    SECTION("not when a marked patch fails its checksum") {
        Frame f = withoutBit(127, 127);
        f[27 + 45] ^= 1;
        checkMalformed(f);
    }
    SECTION("not when a stray byte follows that patch") {
        Frame f = withoutBit(127, 127);
        f.insert(f.end() - 1, 0);
        checkMalformed(f);
    }
    SECTION("two patches behind the marked ones are slots 127 and 128") {
        Frame f = withoutBit(127, 127);
        f.insert(f.end() - 1, extra.begin(), extra.end());
        const DecodedSingles d = decodeSingles(f);
        CHECK(d.validationState == ValidationState::Valid);
        REQUIRE(d.singles.size() == 5);
        CHECK(d.singles[3].slot == 126);
        CHECK(d.singles[4].slot == 127);
        CHECK(codes(d, DiagnosticCode::SysexLastSlotsUnmarked) == 1);
    }
    SECTION("not when all 128 slots are marked") {
        std::vector<BlockEntry> full;
        for (int slot = 0; slot < kSinglesPerBank; ++slot) {
            full.push_back({slot, makeSingle("P", {pcm})});
        }
        Frame f = encodeSingleBlock(0, SingleBank::A, full).frame;
        f.insert(f.end() - 1, extra.begin(), extra.end());
        checkMalformed(f);
    }
}

TEST_CASE("a dump built to have very many splits is given up quickly", "[sysex][k5000][surplus]") {
    // Eleven PCM patches with 27 sources in all fill exactly four blocks, so a
    // chain of them can be left and re-entered at many places. The stray byte at
    // the end makes every one of those splits fail.
    std::vector<std::uint8_t> chain;
    for (int i = 0; i < 11; ++i) {
        const auto p = i < 5 ? makeSingle("P", {pcm, pcm, pcm}) : makeSingle("P", {pcm, pcm});
        chain.insert(chain.end(), p.begin(), p.end());
    }
    REQUIRE(chain.size() == 4 * ka1::kAddWaveKitSize);
    std::vector<BlockEntry> entries;
    for (int slot = 0; slot < kSinglesPerBank; ++slot) {
        entries.push_back({slot, makeSingle("P", {pcm})});
    }
    const Frame head = encodeSingleBlock(0, SingleBank::A, entries).frame;
    Frame f(head.begin(), head.begin() + 27);
    for (int i = 0; i < 100; ++i) {
        f.insert(f.end(), chain.begin(), chain.end());
    }
    f.insert(f.end(), {std::uint8_t{0}, kEnd});
    const DecodedSingles d = decodeSingles(f);
    CHECK(d.singles.size() == 128);
    CHECK(d.validationState == ValidationState::Malformed);
}

TEST_CASE("Multi dumps wrap KC1 bytes; numbers are 1 to 64", "[sysex][k5000][multi]") {
    const auto m = makeMultiBytes("Combi", 256 + 3);
    const EncodeResult one = encodeOneMulti(0, 63, m);
    REQUIRE(one.ok);
    CHECK(one.frame.size() == 112);
    CHECK(classify(one.frame).type == MessageType::OneMultiDump);
    const DecodedMultis d = decodeMultis(one.frame);
    CHECK(d.validationState == ValidationState::Valid);
    REQUIRE(d.multis.size() == 1);
    CHECK(d.multis[0].number == 63);
    CHECK(d.multis[0].multi.trimmedName() == "Combi");
    CHECK(d.multis[0].multi.sections[0].instrument.label() == "A004");
    CHECK_FALSE(encodeOneMulti(0, 64, m).ok);
    CHECK_FALSE(encodeOneMulti(0, 0, std::vector<std::uint8_t>(102, 0)).ok);

    std::vector<std::uint8_t> bank;
    for (int i = 0; i < 64; ++i) {
        const auto entry = makeMultiBytes("M", 384 + i);
        bank.insert(bank.end(), entry.begin(), entry.end());
    }
    const EncodeResult block = encodeMultiBlock(0, bank);
    REQUIRE(block.ok);
    CHECK(block.frame.size() == 6600);
    const DecodedMultis all = decodeMultis(block.frame);
    REQUIRE(all.multis.size() == 64);
    CHECK(all.multis[10].multi.sections[0].instrument.label() == "D011");

    Frame shortened = block.frame;
    shortened.erase(shortened.begin() + 100);
    CHECK(decodeMultis(shortened).multis.empty());
}

TEST_CASE("requests, write replies and foreign messages are classified", "[sysex][k5000]") {
    CHECK(oneSingleRequest(0, SingleBank::A, 5) ==
          Frame{0xF0, 0x40, 0x00, 0x00, 0x00, 0x0A, 0x00, 0x00, 0x05, 0xF7});
    CHECK(singleBlockRequest(1, SingleBank::F) ==
          Frame{0xF0, 0x40, 0x01, 0x01, 0x00, 0x0A, 0x00, 0x04, 0x00, 0xF7});
    CHECK(oneMultiRequest(0, 7) == Frame{0xF0, 0x40, 0x00, 0x00, 0x00, 0x0A, 0x20, 0x00, 0x07, 0xF7});
    CHECK(multiBlockRequest(0) == Frame{0xF0, 0x40, 0x00, 0x01, 0x00, 0x0A, 0x20, 0x00, 0x00, 0xF7});
    CHECK(classify(oneSingleRequest(0, SingleBank::A, 5)).type == MessageType::OneSingleRequest);
    CHECK(classify(singleBlockRequest(0, SingleBank::A)).type == MessageType::SingleBlockRequest);
    CHECK(classify(oneMultiRequest(0, 1)).type == MessageType::OneMultiRequest);

    CHECK(classify(Frame{0xF0, 0x40, 0x00, 0x40, 0x00, 0x0A, 0xF7}).type == MessageType::WriteComplete);
    CHECK(classify(Frame{0xF0, 0x40, 0x00, 0x41, 0x00, 0x0A, 0xF7}).type == MessageType::WriteError);
    CHECK(classify(Frame{0xF0, 0x40, 0x00, 0x42, 0x00, 0x0A, 0xF7}).type == MessageType::WriteProtected);
    CHECK(classify(Frame{0xF0, 0x40, 0x00, 0x44, 0x00, 0x0A, 0xF7}).type == MessageType::MemoryFull);
    CHECK(classify(Frame{0xF0, 0x40, 0x00, 0x45, 0x00, 0x0A, 0xF7}).type == MessageType::NoExpansion);

    CHECK(classify(Frame{0xF0, 0x41, 0x00, 0x20, 0x00, 0x0A, 0x00, 0xF7}).type ==
          MessageType::NotK5000); // Roland
    CHECK(classify(Frame{0xF0, 0x40, 0x00, 0x20, 0x00, 0x0B, 0x00, 0xF7}).type ==
          MessageType::NotK5000); // other Kawai
    CHECK(classify(Frame{0xF0, 0x40, 0x10, 0x20, 0x00, 0x0A, 0x00, 0xF7}).type ==
          MessageType::NotK5000); // channel 17
    CHECK(classify(Frame{0xF0, 0x40, 0x00, 0x10, 0x00, 0x0A, 0x00, 0x01, 0xF7}).type ==
          MessageType::OtherK5000);
    CHECK(classify(Frame{0xF0, 0x40, 0x00, 0x20, 0x00, 0x0A, 0x10, 0x00, 0xF7}).type ==
          MessageType::OtherK5000); // drum kit
    CHECK_FALSE(decodeSingles(Frame{0xF0, 0x7E, 0x00, 0xF7}).recognised);
}

TEST_CASE("the identity reply names the model and the ME-1", "[sysex][k5000]") {
    CHECK(identityRequest(2) == Frame{0xF0, 0x7E, 0x02, 0x06, 0x01, 0xF7});
    const Frame reply{0xF0, 0x7E, 0x00, 0x06, 0x02, 0x40, 0x00, 0x00,
                      0x0A, 0x03, 0x01, 0x00, 0x00, 0x01, 0xF7};
    const auto id = parseIdentityReply(reply);
    REQUIRE(id);
    CHECK(id->model == Model::K5000R);
    CHECK(id->me1Installed);
    Frame other = reply;
    other[8] = 0x0B;
    CHECK_FALSE(parseIdentityReply(other));
}

TEST_CASE("random patches survive a bank dump round trip", "[sysex][k5000]") {
    std::mt19937 rng(42);
    std::vector<BlockEntry> entries;
    for (int slot = 0; slot < 128; slot += 1 + static_cast<int>(rng() % 5)) {
        std::vector<test::SourceSpec> sources;
        const int count = 1 + static_cast<int>(rng() % 6);
        for (int s = 0; s < count; ++s) {
            sources.push_back((rng() & 1u) ? add : pcm);
        }
        entries.push_back(
            {slot, makeSingle("S" + std::to_string(slot), sources, static_cast<std::uint8_t>(rng() & 0x7F))});
    }
    const EncodeResult r = encodeSingleBlock(9, SingleBank::A, entries);
    REQUIRE(r.ok);
    const DecodedSingles d = decodeSingles(r.frame);
    REQUIRE(d.validationState == ValidationState::Valid);
    REQUIRE(d.singles.size() == entries.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        CHECK(d.singles[i].slot == entries[i].slot);
        CHECK(d.singles[i].single.rawPayload == entries[i].patch);
    }
}
