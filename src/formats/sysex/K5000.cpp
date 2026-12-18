#include "k5000/sysex/K5000.h"

#include "k5000/ka1/Parser.h"

#include <algorithm>

namespace k5000::sysex {
namespace {

constexpr std::string_view kFormat = "SysEx";
constexpr std::size_t kOneSingleHeader = 9;   // F0 40 cc 20 00 0A 00 BB NN
constexpr std::size_t kBlockSingleHeader = 8; // F0 40 cc 21 00 0A 00 BB
constexpr std::size_t kOneMultiHeader = 8;    // F0 40 cc 20 00 0A 20 NN
constexpr std::size_t kBlockMultiHeader = 7;  // F0 40 cc 21 00 0A 20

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

Frame header(std::uint8_t channel, Function function) {
    return {
        kStart, kKawai,       static_cast<std::uint8_t>(channel & 0x0F), static_cast<std::uint8_t>(function),
        kGroup, kMachineK5000};
}

bool sevenBit(std::span<const std::uint8_t> bytes) {
    return std::all_of(bytes.begin(), bytes.end(), [](std::uint8_t b) { return b < 0x80; });
}

EncodeResult refuse(std::string message) {
    EncodeResult r;
    r.message = std::move(message);
    return r;
}

/// The K5000 header without its last byte checked: F0 40 cc ff 00 0A.
bool isK5000(const Frame& f) noexcept {
    return f.size() >= 7 && f.front() == kStart && f.back() == kEnd && f[1] == kKawai && f[2] <= 0x0F &&
           f[4] == kGroup && f[5] == kMachineK5000;
}

} // namespace

std::optional<SingleBank> singleBankFromByte(std::uint8_t byte) noexcept {
    switch (byte) {
    case 0x00:
        return SingleBank::A;
    case 0x01:
        return SingleBank::B;
    case 0x02:
        return SingleBank::D;
    case 0x03:
        return SingleBank::E;
    case 0x04:
        return SingleBank::F;
    default:
        return std::nullopt;
    }
}

char bankLetter(SingleBank bank) noexcept {
    switch (bank) {
    case SingleBank::A:
        return 'A';
    case SingleBank::B:
        return 'B';
    case SingleBank::D:
        return 'D';
    case SingleBank::E:
        return 'E';
    case SingleBank::F:
        return 'F';
    }
    return '?';
}

std::string_view toString(MessageType type) noexcept {
    switch (type) {
    case MessageType::OneSingleDump:
        return "one Single dump";
    case MessageType::SingleBlockDump:
        return "Single bank dump";
    case MessageType::OneMultiDump:
        return "one Multi dump";
    case MessageType::MultiBlockDump:
        return "Multi bank dump";
    case MessageType::OneSingleRequest:
        return "one Single request";
    case MessageType::SingleBlockRequest:
        return "Single bank request";
    case MessageType::OneMultiRequest:
        return "one Multi request";
    case MessageType::MultiBlockRequest:
        return "Multi bank request";
    case MessageType::WriteComplete:
        return "write complete";
    case MessageType::WriteError:
        return "write error";
    case MessageType::WriteProtected:
        return "write error: protected";
    case MessageType::MemoryFull:
        return "write error: memory full";
    case MessageType::NoExpansion:
        return "write error: no expansion memory";
    case MessageType::OtherK5000:
        return "other K5000 message";
    case MessageType::NotK5000:
        return "not a K5000 message";
    }
    return "not a K5000 message";
}

Classified classify(const Frame& f) noexcept {
    Classified c;
    if (!isK5000(f)) {
        return c;
    }
    c.channel = f[2];
    c.type = MessageType::OtherK5000;
    const std::uint8_t function = f[3];
    if (f.size() == 7) {
        switch (function) {
        case 0x40:
            c.type = MessageType::WriteComplete;
            break;
        case 0x41:
            c.type = MessageType::WriteError;
            break;
        case 0x42:
            c.type = MessageType::WriteProtected;
            break;
        case 0x44:
            c.type = MessageType::MemoryFull;
            break;
        case 0x45:
            c.type = MessageType::NoExpansion;
            break;
        default:
            break;
        }
        return c;
    }
    const std::uint8_t kind = f[6];
    const bool single = kind == static_cast<std::uint8_t>(Kind::Single);
    const bool multi = kind == static_cast<std::uint8_t>(Kind::Multi);
    switch (function) {
    case 0x20:
        c.type = single ? MessageType::OneSingleDump : multi ? MessageType::OneMultiDump : c.type;
        break;
    case 0x21:
        c.type = single ? MessageType::SingleBlockDump : multi ? MessageType::MultiBlockDump : c.type;
        break;
    case 0x00:
        c.type = single ? MessageType::OneSingleRequest : multi ? MessageType::OneMultiRequest : c.type;
        break;
    case 0x01:
        c.type = single ? MessageType::SingleBlockRequest : multi ? MessageType::MultiBlockRequest : c.type;
        break;
    default:
        break;
    }
    return c;
}

// --- tone map ------------------------------------------------------------------

std::array<std::uint8_t, kToneMapSize> encodeToneMap(const ToneMap& map) {
    std::array<std::uint8_t, kToneMapSize> bytes{};
    for (int slot = 0; slot < kSinglesPerBank; ++slot) {
        if (map.test(static_cast<std::size_t>(slot))) {
            bytes[static_cast<std::size_t>(slot / 7)] |= static_cast<std::uint8_t>(1u << (slot % 7));
        }
    }
    return bytes;
}

std::optional<ToneMap> decodeToneMap(std::span<const std::uint8_t> bytes) {
    if (bytes.size() != kToneMapSize || !sevenBit(bytes) || (bytes[kToneMapSize - 1] & ~0x03u) != 0) {
        return std::nullopt;
    }
    ToneMap map;
    for (int slot = 0; slot < kSinglesPerBank; ++slot) {
        if ((bytes[static_cast<std::size_t>(slot / 7)] >> (slot % 7)) & 1u) {
            map.set(static_cast<std::size_t>(slot));
        }
    }
    return map;
}

// --- requests ------------------------------------------------------------------

Frame oneSingleRequest(std::uint8_t channel, SingleBank bank, int slot) {
    Frame f = header(channel, Function::OneRequest);
    f.insert(f.end(), {static_cast<std::uint8_t>(Kind::Single), static_cast<std::uint8_t>(bank),
                       static_cast<std::uint8_t>(std::clamp(slot, 0, 127)), kEnd});
    return f;
}

Frame singleBlockRequest(std::uint8_t channel, SingleBank bank) {
    Frame f = header(channel, Function::BlockRequest);
    f.insert(f.end(), {static_cast<std::uint8_t>(Kind::Single), static_cast<std::uint8_t>(bank), 0x00, kEnd});
    return f;
}

Frame oneMultiRequest(std::uint8_t channel, int number) {
    Frame f = header(channel, Function::OneRequest);
    f.insert(f.end(), {static_cast<std::uint8_t>(Kind::Multi), 0x00,
                       static_cast<std::uint8_t>(std::clamp(number, 0, kMultisPerBank - 1)), kEnd});
    return f;
}

Frame multiBlockRequest(std::uint8_t channel) {
    Frame f = header(channel, Function::BlockRequest);
    f.insert(f.end(), {static_cast<std::uint8_t>(Kind::Multi), 0x00, 0x00, kEnd});
    return f;
}

// --- dumps ---------------------------------------------------------------------

namespace {

std::optional<std::string> notHealthy(std::span<const std::uint8_t> patch) {
    const ka1::ParseResult parsed = ka1::parse(patch);
    if (!parsed.structureKnown || parsed.state() != ValidationState::Valid ||
        parsed.single.structuralSize != patch.size()) {
        return "the patch reads as " + std::string(k5000::toString(parsed.state())) +
               "; only a Valid patch is sent or written as SysEx";
    }
    // The KA1 parser does not require 7-bit bytes, and flipping bit 7 does not
    // change a 7-bit checksum. Inside SysEx such a byte is a status byte that
    // ends the message, so it is refused here, not framed.
    const auto high = std::find_if(patch.begin(), patch.end(), [](std::uint8_t b) { return b >= 0x80; });
    if (high != patch.end()) {
        return "the patch holds a byte of 0x80 or above at offset " +
               std::to_string(static_cast<std::size_t>(high - patch.begin())) +
               "; every K5000 data byte is 7-bit, so it cannot be framed as SysEx";
    }
    return std::nullopt;
}

} // namespace

EncodeResult encodeOneSingle(std::uint8_t channel, SingleBank bank, int slot,
                             std::span<const std::uint8_t> patch) {
    if (channel > 0x0F) {
        return refuse("the unit channel must be 1 to 16");
    }
    if (slot < 0 || slot >= kSinglesPerBank) {
        return refuse("the slot must be 1 to 128");
    }
    if (auto why = notHealthy(patch)) {
        return refuse(*why);
    }
    EncodeResult r;
    r.frame = header(channel, Function::OneDump);
    r.frame.insert(r.frame.end(), {static_cast<std::uint8_t>(Kind::Single), static_cast<std::uint8_t>(bank),
                                   static_cast<std::uint8_t>(slot)});
    r.frame.insert(r.frame.end(), patch.begin(), patch.end());
    r.frame.push_back(kEnd);
    r.ok = true;
    return r;
}

EncodeResult encodeSingleBlock(std::uint8_t channel, SingleBank bank, std::vector<BlockEntry> entries) {
    if (channel > 0x0F) {
        return refuse("the unit channel must be 1 to 16");
    }
    if (bank == SingleBank::B) {
        return refuse("bank B is a K5000W ROM/PCM bank and is not written");
    }
    if (entries.empty()) {
        // A bank with no patch at all is reported to corrupt the instrument's
        // memory (docs/FORMAT_NOTES.md); it is never produced.
        return refuse("a bank dump needs at least one patch");
    }
    std::sort(entries.begin(), entries.end(),
              [](const BlockEntry& a, const BlockEntry& b) { return a.slot < b.slot; });
    ToneMap map;
    std::size_t total = 0;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const BlockEntry& e = entries[i];
        if (e.slot < 0 || e.slot >= kSinglesPerBank) {
            return refuse("a slot is outside 1 to 128");
        }
        if (map.test(static_cast<std::size_t>(e.slot))) {
            return refuse("slot " + std::to_string(e.slot + 1) + " is given twice");
        }
        if (auto why = notHealthy(e.patch)) {
            return refuse("slot " + std::to_string(e.slot + 1) + ": " + *why);
        }
        map.set(static_cast<std::size_t>(e.slot));
        total += e.patch.size();
    }
    if (total > kBankMemory) {
        // A bank's memory is 131072 bytes (the KAA data region); an overfull
        // bank dump is reported to fail without a word (docs/FORMAT_NOTES.md).
        return refuse("the patches need " + std::to_string(total) + " bytes; a bank holds " +
                      std::to_string(kBankMemory));
    }
    EncodeResult r;
    r.frame = header(channel, Function::BlockDump);
    r.frame.insert(r.frame.end(), {static_cast<std::uint8_t>(Kind::Single), static_cast<std::uint8_t>(bank)});
    const auto tones = encodeToneMap(map);
    r.frame.insert(r.frame.end(), tones.begin(), tones.end());
    for (const BlockEntry& e : entries) {
        r.frame.insert(r.frame.end(), e.patch.begin(), e.patch.end());
    }
    r.frame.push_back(kEnd);
    r.ok = true;
    return r;
}

EncodeResult encodeOneMulti(std::uint8_t channel, int number, std::span<const std::uint8_t> multi) {
    if (channel > 0x0F) {
        return refuse("the unit channel must be 1 to 16");
    }
    if (number < 0 || number >= kMultisPerBank) {
        return refuse("the Multi number must be 1 to 64");
    }
    if (multi.size() != kc1::kMultiSize || !sevenBit(multi)) {
        return refuse("a Multi is exactly 103 7-bit bytes");
    }
    EncodeResult r;
    r.frame = header(channel, Function::OneDump);
    r.frame.insert(r.frame.end(),
                   {static_cast<std::uint8_t>(Kind::Multi), static_cast<std::uint8_t>(number)});
    r.frame.insert(r.frame.end(), multi.begin(), multi.end());
    r.frame.push_back(kEnd);
    r.ok = true;
    return r;
}

EncodeResult encodeMultiBlock(std::uint8_t channel, std::span<const std::uint8_t> multis) {
    if (channel > 0x0F) {
        return refuse("the unit channel must be 1 to 16");
    }
    if (multis.size() != kc1::kBankSize || !sevenBit(multis)) {
        return refuse("a Multi bank is exactly 6592 7-bit bytes");
    }
    EncodeResult r;
    r.frame = header(channel, Function::BlockDump);
    r.frame.push_back(static_cast<std::uint8_t>(Kind::Multi));
    r.frame.insert(r.frame.end(), multis.begin(), multis.end());
    r.frame.push_back(kEnd);
    r.ok = true;
    return r;
}

DecodedSingles decodeSingles(const Frame& f) {
    DecodedSingles out;
    DiagnosticSink sink;
    const Classified c = classify(f);
    const auto finish = [&]() {
        out.validationState = sink.state();
        out.diagnostics = sink.entries();
        return out;
    };
    if (c.type != MessageType::OneSingleDump && c.type != MessageType::SingleBlockDump) {
        sink.add(makeDiagnostic(DiagnosticCode::SysexNotKawaiK5000, ValidationState::Malformed));
        return finish();
    }
    out.recognised = true;
    out.channel = c.channel;
    const bool one = c.type == MessageType::OneSingleDump;
    const std::size_t minimum = one ? kOneSingleHeader + 1 : kBlockSingleHeader + kToneMapSize + 1;
    if (f.size() < minimum) {
        sink.add(makeDiagnostic(DiagnosticCode::SysexMessageTooShort, ValidationState::Truncated,
                                std::nullopt, static_cast<std::int64_t>(minimum),
                                static_cast<std::int64_t>(f.size())));
        return finish();
    }
    const auto bank = singleBankFromByte(f[7]);
    if (!bank) {
        sink.add(makeDiagnostic(DiagnosticCode::SysexBankUnknown, ValidationState::Malformed, 7, std::nullopt,
                                f[7]));
        return finish();
    }
    out.bank = *bank;
    const std::span<const std::uint8_t> body(f.data(), f.size() - 1); // without F7

    if (one) {
        const int slot = f[8];
        if (slot >= kSinglesPerBank) {
            sink.add(makeDiagnostic(DiagnosticCode::SysexSlotOutOfRange, ValidationState::Malformed, 8,
                                    std::nullopt, slot));
            return finish();
        }
        ka1::ParseResult parsed = ka1::parse(body.subspan(kOneSingleHeader));
        DumpSingle single{slot, std::move(parsed.single), parsed.structureKnown};
        for (Diagnostic d : single.single.diagnostics) {
            if (d.offset) {
                *d.offset += kOneSingleHeader; // offsets in the message, not the patch
            }
            sink.add(std::move(d));
        }
        if (!single.structureKnown) {
            out.unreadableSlots.push_back(slot);
        }
        out.singles.push_back(std::move(single));
        return finish();
    }

    if (*bank == SingleBank::B) {
        // Bank B dumps carry no tone map (KSynthLib); not read in this version.
        sink.add(makeDiagnostic(DiagnosticCode::SysexUnsupportedMessage, ValidationState::UnsupportedVariant,
                                7, std::nullopt, f[7], "bank B dump"));
        return finish();
    }
    const auto map = decodeToneMap(body.subspan(kBlockSingleHeader, kToneMapSize));
    if (!map) {
        sink.add(makeDiagnostic(DiagnosticCode::SysexToneMapInvalid, ValidationState::Malformed,
                                kBlockSingleHeader));
        return finish();
    }
    if (map->none()) {
        sink.add(makeDiagnostic(DiagnosticCode::SysexToneMapEmpty, ValidationState::Malformed,
                                kBlockSingleHeader));
        return finish();
    }
    std::size_t offset = kBlockSingleHeader + kToneMapSize;
    ka1::ParseOptions embedded;
    embedded.embedded = true;
    for (int slot = 0; slot < kSinglesPerBank; ++slot) {
        if (!map->test(static_cast<std::size_t>(slot))) {
            continue;
        }
        if (!out.unreadableSlots.empty()) {
            out.unreadableSlots.push_back(slot); // cannot be located after an unreadable patch
            continue;
        }
        ka1::ParseResult parsed = ka1::parse(body.subspan(offset), embedded);
        if (!parsed.structureKnown) {
            sink.add(makeDiagnostic(DiagnosticCode::SysexPatchUnreadable, ValidationState::Malformed, offset,
                                    std::nullopt, std::nullopt, "slot " + std::to_string(slot + 1)));
            out.unreadableSlots.push_back(slot);
            continue;
        }
        for (Diagnostic d : parsed.single.diagnostics) {
            if (d.offset) {
                *d.offset += offset;
            }
            d.detail = "slot " + std::to_string(slot + 1) + (d.detail.empty() ? "" : "; " + d.detail);
            sink.add(std::move(d));
        }
        offset += parsed.single.structuralSize;
        out.singles.push_back(DumpSingle{slot, std::move(parsed.single), true});
    }
    if (out.unreadableSlots.empty() && offset != body.size()) {
        sink.add(makeDiagnostic(DiagnosticCode::SysexTrailingBytes, ValidationState::Malformed, offset,
                                static_cast<std::int64_t>(offset), static_cast<std::int64_t>(body.size())));
    }
    return finish();
}

DecodedMultis decodeMultis(const Frame& f) {
    DecodedMultis out;
    DiagnosticSink sink;
    const Classified c = classify(f);
    const auto finish = [&]() {
        out.validationState = sink.state();
        out.diagnostics = sink.entries();
        return out;
    };
    if (c.type != MessageType::OneMultiDump && c.type != MessageType::MultiBlockDump) {
        sink.add(makeDiagnostic(DiagnosticCode::SysexNotKawaiK5000, ValidationState::Malformed));
        return finish();
    }
    out.recognised = true;
    out.channel = c.channel;
    const bool one = c.type == MessageType::OneMultiDump;
    const std::size_t expected =
        one ? kOneMultiHeader + kc1::kMultiSize + 1 : kBlockMultiHeader + kc1::kBankSize + 1;
    if (f.size() != expected) {
        sink.add(makeDiagnostic(
            f.size() < expected ? DiagnosticCode::SysexMessageTooShort : DiagnosticCode::SysexTrailingBytes,
            f.size() < expected ? ValidationState::Truncated : ValidationState::Malformed, std::nullopt,
            static_cast<std::int64_t>(expected), static_cast<std::int64_t>(f.size())));
        return finish();
    }
    const std::span<const std::uint8_t> body(f.data(), f.size() - 1);
    if (one) {
        const int number = f[7];
        if (number >= kMultisPerBank) {
            sink.add(makeDiagnostic(DiagnosticCode::SysexSlotOutOfRange, ValidationState::Malformed, 7,
                                    std::nullopt, number));
            return finish();
        }
        out.multis.push_back({number, kc1::parseMulti(body.subspan(kOneMultiHeader))});
    } else {
        const kc1::MultiBank bank = kc1::parseMultiBank(body.subspan(kBlockMultiHeader));
        for (std::size_t i = 0; i < bank.multis.size(); ++i) {
            out.multis.push_back({static_cast<int>(i), bank.multis[i]});
        }
    }
    for (const DumpMulti& m : out.multis) {
        sink.observe(m.multi.validationState);
        for (Diagnostic d : m.multi.diagnostics) {
            d.detail = "Multi " + std::to_string(m.number + 1) + (d.detail.empty() ? "" : "; " + d.detail);
            sink.add(std::move(d));
        }
    }
    return finish();
}

Frame identityRequest(std::uint8_t channel) {
    return {kStart, 0x7E, static_cast<std::uint8_t>(channel & 0x0F), 0x06, 0x01, kEnd};
}

std::optional<Identity> parseIdentityReply(const Frame& f) noexcept {
    if (f.size() != 15 || f[0] != kStart || f[1] != 0x7E || f[3] != 0x06 || f[4] != 0x02 || f[5] != kKawai ||
        f[6] != 0x00 || f[7] != 0x00 || f[8] != kMachineK5000 || f[14] != kEnd) {
        return std::nullopt;
    }
    Identity id;
    switch (f[9]) {
    case 0x01:
        id.model = Model::K5000W;
        break;
    case 0x02:
        id.model = Model::K5000S;
        break;
    case 0x03:
        id.model = Model::K5000R;
        break;
    default:
        id.model = Model::Unknown;
        break;
    }
    id.me1Installed = f[13] == 0x01;
    return id;
}

const FormatSupport& support() noexcept {
    static const FormatSupport descriptor{
        "SysEx",
        VerificationLevel::Experimental,
        "One-Single and Single bank dumps: three implementations agree and match three "
        "third-party K5000R captures; Multi dumps and write replies from code only. Not "
        "yet checked against the corpus .SYX files.",
        VerificationLevel::Experimental,
        "Encoders wrap Valid KA1/KC1 bytes unchanged in the documented framing; off by "
        "default. No real MIDI port exists in this version.",
        VerificationLevel::Experimental,
        "KA1/KAA <-> SysEx is framing only: the payload is the KA1 bytes."};
    return descriptor;
}

} // namespace k5000::sysex
