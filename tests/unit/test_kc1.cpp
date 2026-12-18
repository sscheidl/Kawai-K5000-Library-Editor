// KC1 / KCA reader (stage E2d). Fixtures are built here from the documented
// layout with their own checksum code.

#include "k5000/kc1/Multi.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

using namespace k5000;
using namespace k5000::kc1;

namespace {

std::vector<std::uint8_t> makeMulti(const std::string& name, const std::array<int, 4>& instruments,
                                    std::uint8_t mute = 0x0F, std::uint8_t filler = 0x11) {
    std::vector<std::uint8_t> m(103, filler);
    for (std::size_t i = 0; i < 8; ++i) {
        m[39 + i] = i < name.size() ? static_cast<std::uint8_t>(name[i]) : ' ';
    }
    m[48] = mute;
    for (std::size_t s = 0; s < 4; ++s) {
        m[55 + 12 * s] = static_cast<std::uint8_t>(instruments[s] >> 7);
        m[55 + 12 * s + 1] = static_cast<std::uint8_t>(instruments[s] & 0x7F);
    }
    unsigned total = 0xA5;
    for (std::size_t i = 1; i < 103; ++i) {
        total += m[i];
    }
    m[0] = static_cast<std::uint8_t>(total & 0x7F);
    return m;
}

} // namespace

TEST_CASE("instrument numbers map to banks and slots", "[kc1]") {
    CHECK(decodeInstrument(256).label() == "A001");
    CHECK(decodeInstrument(256 + 127).label() == "A128");
    CHECK(decodeInstrument(384).label() == "D001");
    CHECK(decodeInstrument(512 + 4).label() == "E005");
    CHECK(decodeInstrument(767).label() == "F128");
    CHECK(decodeInstrument(130).label() == "B003");
    CHECK(decodeInstrument(4).label() == "GM 5");
    CHECK(decodeInstrument(768).bank == InstrumentBank::OutOfRange);
    CHECK(decodeInstrument(768).label() == "#768");
    for (const InstrumentBank bank : {InstrumentBank::GM, InstrumentBank::B, InstrumentBank::A,
                                      InstrumentBank::D, InstrumentBank::E, InstrumentBank::F}) {
        for (const int slot : {0, 63, 127}) {
            const auto number = encodeInstrument(bank, slot);
            REQUIRE(number);
            CHECK(decodeInstrument(*number).bank == bank);
            CHECK(decodeInstrument(*number).slot == slot);
        }
    }
    CHECK_FALSE(encodeInstrument(InstrumentBank::A, 128));
    CHECK_FALSE(encodeInstrument(InstrumentBank::OutOfRange, 0));
}

TEST_CASE("a KC1 parses with its name, sections and checksum", "[kc1]") {
    const auto bytes = makeMulti("Split 1", {256, 384 + 9, 512, 767}, 0b0101);
    const Multi m = parseMulti(bytes);
    CHECK(m.validationState == ValidationState::Valid);
    CHECK(m.trimmedName() == "Split 1");
    CHECK(m.sections[0].instrument.label() == "A001");
    CHECK(m.sections[1].instrument.label() == "D010");
    CHECK(m.sections[2].instrument.label() == "E001");
    CHECK(m.sections[3].instrument.label() == "F128");
    CHECK(m.sections[0].active);
    CHECK_FALSE(m.sections[1].active);
    CHECK(m.sections[2].active);
    CHECK_FALSE(m.sections[3].active);
    CHECK(m.rawPayload == bytes);
}

TEST_CASE("a wrong Multi checksum is reported, the bytes are kept", "[kc1]") {
    auto bytes = makeMulti("Bad", {256, 256, 256, 256});
    bytes[0] ^= 0x01;
    const Multi m = parseMulti(bytes);
    CHECK(m.validationState == ValidationState::ChecksumMismatch);
    CHECK(m.rawPayload == bytes);
    CHECK(m.trimmedName() == "Bad");
}

TEST_CASE("out-of-range instruments, 8-bit bytes and wrong sizes are reported", "[kc1]") {
    const Multi out = parseMulti(makeMulti("Far", {800, 256, 256, 256}));
    CHECK(out.validationState == ValidationState::UnsupportedVariant);
    CHECK(out.sections[0].instrument.bank == InstrumentBank::OutOfRange);

    auto eight = makeMulti("Eight", {256, 256, 256, 256});
    eight[10] = 0x80;
    CHECK(parseMulti(eight).validationState == ValidationState::Malformed);

    CHECK(parseMulti(std::vector<std::uint8_t>(102, 0)).validationState == ValidationState::Malformed);
    CHECK(parseMulti(std::vector<std::uint8_t>(104, 0)).validationState == ValidationState::Malformed);
    CHECK(parseMulti({}).rawPayload.empty());
}

TEST_CASE("a KCA is 64 Multis, each a byte-exact slice", "[kc1][kca]") {
    std::vector<std::uint8_t> bank;
    for (int i = 0; i < 64; ++i) {
        const auto m = makeMulti("M" + std::to_string(i), {256 + i, 384 + i, 512, 640},
                                 static_cast<std::uint8_t>(i & 0x0F), static_cast<std::uint8_t>(i));
        bank.insert(bank.end(), m.begin(), m.end());
    }
    REQUIRE(bank.size() == kBankSize);
    const MultiBank parsed = parseMultiBank(bank);
    CHECK(parsed.validationState == ValidationState::Valid);
    REQUIRE(parsed.multis.size() == 64);
    CHECK(parsed.multis[63].trimmedName() == "M63");
    CHECK(parsed.multis[5].sections[0].instrument.label() == "A006");
    CHECK(std::equal(parsed.multis[7].rawPayload.begin(), parsed.multis[7].rawPayload.end(),
                     bank.begin() + 7 * 103));

    // One damaged entry marks the bank, the others stay readable.
    bank[103 * 10] ^= 1;
    const MultiBank damaged = parseMultiBank(bank);
    CHECK(damaged.validationState == ValidationState::ChecksumMismatch);
    CHECK(damaged.multis[10].validationState == ValidationState::ChecksumMismatch);
    CHECK(damaged.multis[11].validationState == ValidationState::Valid);

    CHECK(parseMultiBank(std::vector<std::uint8_t>(6591, 0)).multis.empty());
    CHECK(parseMultiBank(std::vector<std::uint8_t>(6655, 0)).validationState == ValidationState::Malformed);
}

TEST_CASE("Multi parsing is GoldenTested and writing Unsupported", "[kc1][verification]") {
    CHECK(support().parsing == VerificationLevel::GoldenTested);
    CHECK(support().writing == VerificationLevel::Unsupported);
}
