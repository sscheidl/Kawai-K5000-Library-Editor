// KA1 name-only writer (stage E2b). The oracle for every expected payload is
// test::makeSingle, whose checksum code is separate from the parser's.

#include "Fixtures.h"

#include "k5000/ka1/Parser.h"
#include "k5000/ka1/Writer.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <random>
#include <string>
#include <vector>

using namespace k5000;
using test::SourceSpec;

namespace {

const SourceSpec add{true, 0};
const SourceSpec pcm{false, 400};

std::vector<std::size_t> differingOffsets(const std::vector<std::uint8_t>& a,
                                          const std::vector<std::uint8_t>& b) {
    std::vector<std::size_t> offsets;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
        if (a[i] != b[i]) {
            offsets.push_back(i);
        }
    }
    return offsets;
}

} // namespace

TEST_CASE("a name is encoded space-padded, trailing spaces are padding", "[ka1][writer]") {
    const auto raw = ka1::encodeName("Pad");
    REQUIRE(raw);
    CHECK(std::string(raw->begin(), raw->end()) == "Pad     ");
    CHECK(ka1::encodeName("Pad     ") == raw);
    CHECK(ka1::encodeName("Pad          ") == raw); // padding beyond 8 is still padding

    const auto inner = ka1::encodeName(" A B~!{}");
    REQUIRE(inner);
    CHECK(std::string(inner->begin(), inner->end()) == " A B~!{}");
    CHECK(ka1::encodeName("12345678"));
}

TEST_CASE("names that cannot be stored are refused with a reason", "[ka1][writer]") {
    std::string error;
    CHECK_FALSE(ka1::encodeName("", &error));
    CHECK(error.find("empty") != std::string::npos);
    CHECK_FALSE(ka1::encodeName("        ", &error));
    CHECK_FALSE(ka1::encodeName("123456789", &error));
    CHECK(error.find("at most 8") != std::string::npos);
    CHECK_FALSE(ka1::encodeName("Tab\tX", &error));
    CHECK(error.find("character 4") != std::string::npos);
    CHECK_FALSE(ka1::encodeName("Gl\x7F", &error));      // the K5000 glyph is read, not written
    CHECK_FALSE(ka1::encodeName("Caf\xC3\xA9", &error)); // UTF-8 is not ASCII
    CHECK_FALSE(ka1::encodeName(std::string_view("A\0B", 3), &error));

    // UTF-8 is reported as a character problem, not as a miscounted length.
    CHECK_FALSE(ka1::encodeName("\xC3\x84\xC3\x84\xC3\x84\xC3\x84\xC3\x84", &error));
    CHECK(error.find("character 1 is not printable ASCII") != std::string::npos);
    CHECK_FALSE(ka1::encodeName("Ab\xC3\xA9", &error));
    CHECK(error.find("character 3") != std::string::npos);
}

TEST_CASE("renaming changes exactly the name and the checksum", "[ka1][writer]") {
    const std::vector<std::vector<SourceSpec>> layouts{{pcm},
                                                       {add},
                                                       {add, pcm},
                                                       {pcm, pcm, add},
                                                       {add, add, add, add, add, add},
                                                       {pcm, add, pcm, add, pcm, add}};
    for (const auto& layout : layouts) {
        for (const std::uint8_t filler : {std::uint8_t{0x00}, std::uint8_t{0x40}, std::uint8_t{0x7F}}) {
            const auto original = test::makeSingle("OldName", layout, filler);
            const auto expected = test::makeSingle("New One", layout, filler);

            const auto result = ka1::rename(original, "New One");
            REQUIRE(result.ok());
            CHECK(result.payload == expected);

            for (const std::size_t offset : differingOffsets(original, result.payload)) {
                const bool allowed =
                    offset == ka1::kChecksumOffset ||
                    (offset >= ka1::kNameOffset && offset < ka1::kNameOffset + ka1::kNameLength);
                CHECK(allowed);
            }
            const auto reparsed = ka1::parse(result.payload);
            CHECK(reparsed.state() == ValidationState::Valid);
            CHECK(reparsed.single.trimmedName() == "New One");
        }
    }
}

TEST_CASE("renaming to the same name gives back the same bytes", "[ka1][writer]") {
    const auto original = test::makeSingle("Strings", {add, pcm});
    const auto same = ka1::rename(original, "Strings");
    REQUIRE(same.ok());
    CHECK(same.payload == original);

    const auto there = ka1::rename(original, "Elsewhere"); // 9 characters: refused
    CHECK(there.outcome == ka1::RenameOutcome::InvalidName);
    CHECK(there.payload.empty());

    const auto away = ka1::rename(original, "Away");
    REQUIRE(away.ok());
    const auto back = ka1::rename(away.payload, "Strings");
    REQUIRE(back.ok());
    CHECK(back.payload == original);
}

TEST_CASE("every printable name round-trips through the checksum", "[ka1][writer]") {
    // The checksum is a 7-bit sum, so names whose bytes add up to the same
    // total get the same checksum; the loop covers every printable byte in
    // every name position.
    const auto original = test::makeSingle("Base", {pcm, add});
    for (std::size_t position = 0; position < ka1::kNameLength; ++position) {
        for (int c = 0x20; c <= 0x7E; ++c) {
            std::string name(ka1::kNameLength, 'x');
            name[position] = static_cast<char>(c);
            const auto result = ka1::rename(original, name);
            REQUIRE(result.ok());
            REQUIRE(result.payload == test::makeSingle(name, {pcm, add}));
        }
    }
}

TEST_CASE("an unhealthy patch is refused, not re-checksummed", "[ka1][writer]") {
    const auto good = test::makeSingle("Damaged", {add, pcm});

    SECTION("patch checksum wrong") {
        auto bad = good;
        bad[ka1::kChecksumOffset] = static_cast<std::uint8_t>((bad[ka1::kChecksumOffset] + 1) & 0x7F);
        const auto result = ka1::rename(bad, "Fixed");
        CHECK(result.outcome == ka1::RenameOutcome::NotRenamable);
        CHECK(result.payload.empty());
        CHECK(result.message.find("ChecksumMismatch") != std::string::npos);
    }
    SECTION("ADD wave kit checksum wrong") {
        auto bad = good;
        const std::size_t kit = ka1::addWaveKitOffset(2, 0);
        bad[kit] = static_cast<std::uint8_t>((bad[kit] + 1) & 0x7F);
        CHECK(ka1::rename(bad, "Fixed").outcome == ka1::RenameOutcome::NotRenamable);
    }
    SECTION("trailing bytes") {
        auto bad = good;
        bad.push_back(0x00);
        bad.push_back(0x00);
        CHECK(ka1::rename(bad, "Fixed").outcome == ka1::RenameOutcome::NotRenamable);
    }
    SECTION("truncated") {
        auto bad = good;
        bad.resize(bad.size() - 1);
        CHECK(ka1::rename(bad, "Fixed").outcome == ka1::RenameOutcome::NotRenamable);
    }
    SECTION("source count out of range") {
        auto bad = good;
        bad[ka1::kSourceCountOffset] = 0;
        CHECK(ka1::rename(bad, "Fixed").outcome == ka1::RenameOutcome::NotRenamable);
    }
    SECTION("empty input") {
        CHECK(ka1::rename(std::vector<std::uint8_t>{}, "Fixed").outcome == ka1::RenameOutcome::NotRenamable);
    }
}

TEST_CASE("a name containing a K5000 glyph can be replaced", "[ka1][writer]") {
    auto original = test::makeSingle("Glyph", {pcm});
    original[ka1::kNameOffset + 5] = 0x7F;
    test::refreshChecksum(original);
    REQUIRE(ka1::parse(original).state() == ValidationState::Valid);

    const auto result = ka1::rename(original, "Plain");
    REQUIRE(result.ok());
    CHECK(result.payload == test::makeSingle("Plain", {pcm}));
}

TEST_CASE("a raw name outside printable ASCII is refused", "[ka1][writer]") {
    const auto original = test::makeSingle("Raw", {pcm});
    ka1::RawName raw;
    raw.fill(0x20);
    raw[0] = 0x7F;
    CHECK(ka1::rename(original, raw).outcome == ka1::RenameOutcome::InvalidName);
    raw[0] = 0x80;
    CHECK(ka1::rename(original, raw).outcome == ka1::RenameOutcome::InvalidName);
    raw.fill(0x20); // blank, as encodeName forbids
    CHECK(ka1::rename(original, raw).outcome == ka1::RenameOutcome::InvalidName);
}

TEST_CASE("random healthy patches rename and restore exactly", "[ka1][writer]") {
    std::mt19937 rng(0x5000);
    std::uniform_int_distribution<int> sourceCount(1, 6);
    std::uniform_int_distribution<int> coin(0, 1);
    std::uniform_int_distribution<int> byte(0, 0x7F);
    std::uniform_int_distribution<int> printable(0x20, 0x7E);
    for (int round = 0; round < 200; ++round) {
        std::vector<SourceSpec> layout;
        const int count = sourceCount(rng);
        for (int i = 0; i < count; ++i) {
            layout.push_back(
                coin(rng) != 0 ? add : SourceSpec{false, static_cast<std::uint16_t>(341 + round % 171)});
        }
        auto original = test::makeSingle("Seed", layout);
        // Randomise every byte the writer must not touch, keeping only what
        // defines the structure: the source count and each wave kit number.
        // The name is randomised below, the checksums are recomputed.
        const auto structural = [&](std::size_t i) {
            if (i == ka1::kChecksumOffset || i == ka1::kSourceCountOffset ||
                (i >= ka1::kNameOffset && i < ka1::kNameOffset + ka1::kNameLength)) {
                return true;
            }
            for (int s = 0; s < count; ++s) {
                const std::size_t wave = ka1::sourceDescriptorOffset(s) + ka1::kWaveKitOffsetInSource;
                if (i == wave || i == wave + 1) {
                    return true;
                }
            }
            return false;
        };
        for (std::size_t i = 0; i < original.size(); ++i) {
            if (!structural(i)) {
                original[i] = static_cast<std::uint8_t>(byte(rng));
            }
        }
        const int addCount = ka1::parse(original).single.addSourceCount;
        for (int kit = 0; kit < addCount; ++kit) {
            const std::size_t start = ka1::addWaveKitOffset(count, kit);
            std::uint32_t total = ka1::kChecksumSeed;
            for (std::size_t i = 1; i < ka1::kAddWaveKitSize; ++i) {
                total += original[start + i];
            }
            original[start] = static_cast<std::uint8_t>(total & 0x7F);
        }
        test::refreshChecksum(original);
        REQUIRE(ka1::parse(original).state() == ValidationState::Valid);

        std::string name(ka1::kNameLength, ' ');
        for (char& c : name) {
            c = static_cast<char>(printable(rng));
        }
        name[0] = 'N'; // never all spaces
        const auto renamed = ka1::rename(original, name);
        REQUIRE(renamed.ok());
        CHECK(std::equal(renamed.payload.begin() + 1, renamed.payload.begin() + ka1::kNameOffset,
                         original.begin() + 1));
        CHECK(std::equal(renamed.payload.begin() + ka1::kNameOffset + ka1::kNameLength, renamed.payload.end(),
                         original.begin() + ka1::kNameOffset + ka1::kNameLength));
        auto expected = original;
        std::copy(name.begin(), name.end(), expected.begin() + ka1::kNameOffset);
        test::refreshChecksum(expected); // the fixtures' own checksum code
        CHECK(renamed.payload == expected);

        auto restoredName = std::string(original.begin() + ka1::kNameOffset,
                                        original.begin() + ka1::kNameOffset + ka1::kNameLength);
        const auto restored = ka1::rename(renamed.payload, restoredName);
        REQUIRE(restored.ok());
        CHECK(restored.payload == original);
    }
}

TEST_CASE("KA1 writing is Experimental: implemented, off by default", "[ka1][writer][verification]") {
    CHECK(ka1::support().writing == VerificationLevel::Experimental);
    CHECK_FALSE(isSupportedForWriting(ka1::support().writing));
    CHECK(ka1::support().writingEvidence.find("name") != std::string_view::npos);
}
