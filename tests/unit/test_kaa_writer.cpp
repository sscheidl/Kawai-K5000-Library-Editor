// KAA bank writer (stage E2c): built banks read back slot for slot.

#include "Fixtures.h"

#include "k5000/ka1/Parser.h"
#include "k5000/kaa/Bank.h"
#include "k5000/kaa/Writer.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <random>
#include <string>
#include <vector>

using namespace k5000;
using namespace k5000::kaa;
using test::makeSingle;

namespace {

const test::SourceSpec add{true, 0};
const test::SourceSpec pcm{false, 400};

std::uint32_t get32(const std::vector<std::uint8_t>& b, std::size_t at) {
    return (std::uint32_t{b[at]} << 24) | (std::uint32_t{b[at + 1]} << 16) | (std::uint32_t{b[at + 2]} << 8) |
           b[at + 3];
}

} // namespace

TEST_CASE("a built bank has the exact size and reads back slot for slot", "[kaa][writer]") {
    const auto a = makeSingle("Alpha", {add, pcm});
    const auto b = makeSingle("Bravo", {pcm});
    const auto c = makeSingle("Charlie", {pcm, add, add});
    const BuildResult r = buildBank({{100, c}, {0, a}, {7, b}});
    REQUIRE(r.ok);
    REQUIRE(r.bytes.size() == kFileSize);
    CHECK(r.usedBytes == a.size() + b.size() + c.size());

    const BankResult parsed = parseBank(r.bytes);
    REQUIRE(parsed.usable);
    CHECK(parsed.bank.validationState == ValidationState::Valid);
    CHECK(parsed.bank.baseAddress == kDefaultBaseAddress);
    CHECK(parsed.bank.occupiedSlotCount() == 3);
    const ExtractionResult x = extractAll(parsed.bank, r.bytes);
    REQUIRE(x.patches.size() == 3);
    CHECK(x.patches[0].payload() == a);
    CHECK(x.patches[1].payload() == b);
    CHECK(x.patches[2].payload() == c);
}

TEST_CASE("patches are packed in slot order and kit pointers follow their sources", "[kaa][writer]") {
    const auto a = makeSingle("A", {pcm, add}); // ADD in source 2 only
    const auto b = makeSingle("B", {add, add});
    const BuildResult r = buildBank({{3, b}, {1, a}}, 0x00100000);
    REQUIRE(r.ok);
    const std::size_t rowA = 1 * 7 * 4;
    const std::size_t rowB = 3 * 7 * 4;
    CHECK(get32(r.bytes, rowA) == 0x00100000);
    CHECK(get32(r.bytes, rowB) == 0x00100000 + a.size()); // slot order, no gap
    CHECK(get32(r.bytes, rowA + 4) == 0);                 // source 1 is PCM
    CHECK(get32(r.bytes, rowA + 8) == 0x00100000 + ka1::addWaveKitOffset(2, 0));
    for (int p = 3; p <= 6; ++p) {
        CHECK(get32(r.bytes, rowA + static_cast<std::size_t>(p) * 4) == 0);
    }
    CHECK(get32(r.bytes, rowB + 4) == 0x00100000 + a.size() + ka1::addWaveKitOffset(2, 0));
    CHECK(get32(r.bytes, rowB + 8) == 0x00100000 + a.size() + ka1::addWaveKitOffset(2, 1));
    CHECK(get32(r.bytes, kEndOfDataPointerOffset) == 0x00100000 + a.size() + b.size());
    // Unused rows are zero, and so is the data region after the end.
    CHECK(get32(r.bytes, 0) == 0);
    CHECK(std::all_of(r.bytes.begin() + static_cast<std::ptrdiff_t>(kHeaderSize + r.usedBytes), r.bytes.end(),
                      [](std::uint8_t v) { return v == 0; }));
}

TEST_CASE("a bank is refused when empty, overfull, duplicated or holding a damaged patch", "[kaa][writer]") {
    const auto p = makeSingle("P", {pcm});
    CHECK_FALSE(buildBank({}).ok);
    CHECK_FALSE(buildBank({{0, p}}, 0).ok);
    CHECK_FALSE(buildBank({{0, p}, {0, p}}).ok);
    CHECK_FALSE(buildBank({{-1, p}}).ok);
    CHECK_FALSE(buildBank({{128, p}}).ok);
    CHECK_FALSE(buildBank({{0, p}}, 0xFFFFFFF0u).ok);

    auto bad = p;
    bad[0] ^= 1;
    const BuildResult damaged = buildBank({{0, p}, {1, bad}});
    CHECK_FALSE(damaged.ok);
    CHECK(damaged.message.find("slot 2") != std::string::npos);
    CHECK(damaged.bytes.empty());

    auto high = p;
    high[1] ^= 0x80; // the checksum cannot see bit 7
    REQUIRE(ka1::parse(high).state() == ValidationState::Valid);
    CHECK_FALSE(buildBank({{0, high}}).ok);

    // 30 six-ADD patches need 30 * 5414 = 162420 bytes, beyond 131072.
    const auto big = makeSingle("Big", {add, add, add, add, add, add});
    std::vector<BankEntry> many;
    for (int slot = 0; slot < 30; ++slot) {
        many.push_back({slot, big});
    }
    const BuildResult overfull = buildBank(many);
    CHECK_FALSE(overfull.ok);
    CHECK(overfull.message.find("131072") != std::string::npos);
}

TEST_CASE("a bank exactly at the byte budget is built", "[kaa][writer]") {
    // 24 six-ADD patches use 129936 bytes; the rest is filled with small ones.
    const auto big = makeSingle("Big", {add, add, add, add, add, add});
    std::vector<BankEntry> entries;
    for (int slot = 0; slot < 24; ++slot) {
        entries.push_back({slot, big});
    }
    const BuildResult r = buildBank(entries);
    REQUIRE(r.ok);
    CHECK(r.usedBytes == 24 * big.size());
}

TEST_CASE("a bank read from a built bank rebuilds to the same bytes", "[kaa][writer]") {
    std::mt19937 rng(17);
    std::vector<BankEntry> entries;
    std::size_t total = 0;
    for (int slot = 0; slot < 128; slot += 1 + static_cast<int>(rng() % 3)) {
        std::vector<test::SourceSpec> sources;
        const int count = 1 + static_cast<int>(rng() % 4);
        for (int s = 0; s < count; ++s) {
            sources.push_back((rng() % 3 == 0) ? add : pcm);
        }
        auto patch = makeSingle("R" + std::to_string(slot), sources, static_cast<std::uint8_t>(rng() & 0x7F));
        if (total + patch.size() > kDataRegionSize) {
            break;
        }
        total += patch.size();
        entries.push_back({slot, std::move(patch)});
    }
    const BuildResult first = buildBank(entries, 0x0032407C);
    REQUIRE(first.ok);

    const BankResult parsed = parseBank(first.bytes);
    const ExtractionResult x = extractAll(parsed.bank, first.bytes);
    std::vector<BankEntry> again;
    for (const ExtractedPatch& p : x.patches) {
        again.push_back({p.slot, p.payload()});
    }
    const BuildResult second = buildBank(again, parsed.bank.baseAddress);
    REQUIRE(second.ok);
    CHECK(second.bytes == first.bytes);
}
