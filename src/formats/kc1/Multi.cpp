#include "k5000/kc1/Multi.h"

#include <cstdio>
#include <numeric>

namespace k5000::kc1 {
namespace {

constexpr std::string_view kFormat = "KC1";

Diagnostic makeDiagnostic(DiagnosticCode code, ValidationState severity,
                          std::optional<std::size_t> offset = {}, std::optional<std::int64_t> expected = {},
                          std::optional<std::int64_t> actual = {}, std::string detail = {}) {
    Diagnostic d;
    d.code = code;
    d.severity = severity;
    d.format = kFormat;
    d.offset = offset;
    d.expected = expected;
    d.actual = actual;
    d.detail = std::move(detail);
    return d;
}

struct BankRange {
    InstrumentBank bank;
    int first;
};

// Global instrument numbers, 128 per bank (docs/FORMAT_NOTES.md).
constexpr std::array<BankRange, 6> kRanges{{{InstrumentBank::GM, 0},
                                            {InstrumentBank::B, 128},
                                            {InstrumentBank::A, 256},
                                            {InstrumentBank::D, 384},
                                            {InstrumentBank::E, 512},
                                            {InstrumentBank::F, 640}}};

} // namespace

std::string_view toString(InstrumentBank bank) noexcept {
    switch (bank) {
    case InstrumentBank::GM:
        return "GM";
    case InstrumentBank::B:
        return "B";
    case InstrumentBank::A:
        return "A";
    case InstrumentBank::D:
        return "D";
    case InstrumentBank::E:
        return "E";
    case InstrumentBank::F:
        return "F";
    case InstrumentBank::OutOfRange:
        break;
    }
    return "?";
}

std::string InstrumentRef::label() const {
    if (bank == InstrumentBank::OutOfRange) {
        return "#" + std::to_string(number);
    }
    if (bank == InstrumentBank::GM) {
        return "GM " + std::to_string(slot + 1);
    }
    char buffer[8];
    std::snprintf(buffer, sizeof buffer, "%s%03d", std::string(toString(bank)).c_str(), slot + 1);
    return buffer;
}

InstrumentRef decodeInstrument(int number) noexcept {
    InstrumentRef ref;
    ref.number = number;
    for (const BankRange& range : kRanges) {
        if (number >= range.first && number < range.first + 128) {
            ref.bank = range.bank;
            ref.slot = number - range.first;
            return ref;
        }
    }
    ref.bank = InstrumentBank::OutOfRange;
    return ref;
}

std::optional<int> encodeInstrument(InstrumentBank bank, int slot) noexcept {
    if (slot < 0 || slot >= 128) {
        return std::nullopt;
    }
    for (const BankRange& range : kRanges) {
        if (range.bank == bank) {
            return range.first + slot;
        }
    }
    return std::nullopt;
}

std::string Multi::trimmedName() const {
    std::string trimmed = name;
    while (!trimmed.empty() && trimmed.back() == ' ') {
        trimmed.pop_back();
    }
    return trimmed;
}

std::optional<std::uint8_t> computeChecksum(std::span<const std::uint8_t> multi) {
    if (multi.size() != kMultiSize) {
        return std::nullopt;
    }
    const std::uint32_t sum = std::accumulate(multi.begin() + 1, multi.end(), std::uint32_t{0});
    return static_cast<std::uint8_t>((sum + kChecksumSeed) & 0x7F);
}

Multi parseMulti(std::span<const std::uint8_t> bytes) {
    Multi multi;
    DiagnosticSink sink;
    if (bytes.size() != kMultiSize) {
        sink.add(makeDiagnostic(DiagnosticCode::MultiUnexpectedSize, ValidationState::Malformed, std::nullopt,
                                static_cast<std::int64_t>(kMultiSize),
                                static_cast<std::int64_t>(bytes.size())));
        multi.validationState = sink.state();
        multi.diagnostics = sink.entries();
        return multi;
    }
    multi.rawPayload.assign(bytes.begin(), bytes.end());
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (bytes[i] >= 0x80) {
            // Every K5000 data byte is 7-bit; one that is not means this is
            // not a Multi, or a damaged one. Reported once, at the first.
            sink.add(makeDiagnostic(DiagnosticCode::MultiNotSevenBit, ValidationState::Malformed, i));
            break;
        }
    }
    for (std::size_t i = 0; i < kNameLength; ++i) {
        const std::uint8_t b = bytes[kNameOffset + i];
        multi.rawName[i] = b;
        multi.name.push_back((b >= 0x20 && b <= 0x7E) ? static_cast<char>(b) : '?');
    }
    const std::uint8_t mute = bytes[kMuteOffset];
    for (int s = 0; s < kSectionCount; ++s) {
        const std::size_t at = kSectionsOffset + kSectionSize * static_cast<std::size_t>(s);
        Section& section = multi.sections[static_cast<std::size_t>(s)];
        section.index = s;
        section.active = ((mute >> s) & 1) != 0;
        section.instrument = decodeInstrument((bytes[at] << 7) | bytes[at + 1]);
        if (section.instrument.bank == InstrumentBank::OutOfRange) {
            sink.add(makeDiagnostic(DiagnosticCode::MultiInstrumentOutOfRange,
                                    ValidationState::UnsupportedVariant, at, std::nullopt,
                                    section.instrument.number, "section " + std::to_string(s + 1)));
        }
    }
    multi.checksumStored = bytes[kChecksumOffset];
    multi.checksumCalculated = computeChecksum(bytes).value();
    if (multi.checksumStored != multi.checksumCalculated) {
        sink.add(makeDiagnostic(DiagnosticCode::MultiChecksumMismatch, ValidationState::ChecksumMismatch,
                                kChecksumOffset, multi.checksumCalculated, multi.checksumStored));
    }
    multi.validationState = sink.state();
    multi.diagnostics = sink.entries();
    return multi;
}

MultiBank parseMultiBank(std::span<const std::uint8_t> bytes) {
    MultiBank bank;
    DiagnosticSink sink;
    if (bytes.size() != kBankSize) {
        Diagnostic d = makeDiagnostic(DiagnosticCode::MultiUnexpectedSize, ValidationState::Malformed,
                                      std::nullopt, static_cast<std::int64_t>(kBankSize),
                                      static_cast<std::int64_t>(bytes.size()), "KCA");
        d.format = "KCA";
        sink.add(std::move(d));
        bank.validationState = sink.state();
        bank.diagnostics = sink.entries();
        return bank;
    }
    bank.multis.reserve(kMultisPerBank);
    ValidationState state = ValidationState::Valid;
    for (int i = 0; i < kMultisPerBank; ++i) {
        bank.multis.push_back(
            parseMulti(bytes.subspan(kMultiSize * static_cast<std::size_t>(i), kMultiSize)));
        state = worst(state, bank.multis.back().validationState);
    }
    bank.validationState = state;
    return bank;
}

const FormatSupport& support() noexcept {
    static const FormatSupport descriptor{
        "KC1/KCA",
        VerificationLevel::GoldenTested,
        "Layout from Edisyn and k5ktools/KSynthLib (docs/FORMAT_NOTES.md). Corpus "
        "run 2026-12-18: all 13 corpus KCA files read as 64 Multis, 832 of 832 "
        "checksums hold, asserted by the corpus-gated golden tests in tests/golden. "
        "The corpus holds no standalone KC1; a KC1 is read as one KCA slice. Field "
        "meanings beyond the instrument number are still from code only.",
        VerificationLevel::Unsupported,
        "No Multi writer. A KC1 taken from a KCA is a byte-exact slice.",
        VerificationLevel::Unsupported,
        "No conversion implemented."};
    return descriptor;
}

} // namespace k5000::kc1
