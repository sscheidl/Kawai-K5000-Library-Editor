#pragma once

// Kawai K5000 SysEx messages: classification, encoders and decoders.
//
// Sources and evidence: docs/FORMAT_NOTES.md, "Single SysEx" and "Multi
// SysEx". In short: the header, the one-Single dump and the Single block dump
// with its tone map agree across Edisyn, KnobKraft and k5ktools/KSynthLib and
// match three captured K5000R bank dumps (Observed, third-party capture). The
// Multi dumps, the write replies and the identity reply rested on code only;
// a K5000S has since sent and taken them (docs/HARDWARE_ACCEPTANCE.md).
// Everything stays Experimental (docs/OPEN_QUESTIONS.md Q4).
//
//   header        F0 40 cc ff 00 0A ...          cc = unit channel 0..15
//   one Single    F0 40 cc 20 00 0A 00 BB NN <KA1 bytes> F7
//   Single block  F0 40 cc 21 00 0A 00 BB <tone map 19> <KA1 images, slot order> F7
//   one Multi     F0 40 cc 20 00 0A 20 NN <KC1 103> F7
//   Multi block   F0 40 cc 21 00 0A 20 <64 x KC1 103> F7
//   requests      F0 40 cc 00|01 00 0A 00|20 ... F7
//   write replies F0 40 cc 40|41|42|44|45 00 0A F7
//
// A Single's SysEx payload is exactly its KA1 bytes: no packing, no extra
// checksum. Nothing here sends anything; see k5000/device for the protocol.

#include "k5000/core/Diagnostics.h"
#include "k5000/core/VerificationLevel.h"
#include "k5000/ka1/Single.h"
#include "k5000/kc1/Multi.h"
#include "k5000/sysex/Frames.h"

#include <array>
#include <bitset>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace k5000::sysex {

inline constexpr std::uint8_t kKawai = 0x40;
inline constexpr std::uint8_t kGroup = 0x00;
inline constexpr std::uint8_t kMachineK5000 = 0x0A;
inline constexpr std::size_t kToneMapSize = 19;
inline constexpr int kSinglesPerBank = 128;
inline constexpr int kMultisPerBank = 64;
/// Memory per Single bank: the 131072-byte KAA data region. That the same
/// limit applies to a bank dump is a Hypothesis (docs/FORMAT_NOTES.md).
inline constexpr std::size_t kBankMemory = 0x20000;

/// Byte 3 of a K5000 message.
enum class Function : std::uint8_t {
    OneRequest = 0x00,
    BlockRequest = 0x01,
    ParameterSend = 0x10,
    TrackControl = 0x11,
    OneDump = 0x20,
    BlockDump = 0x21,
    ModeChange = 0x31,
    Remote = 0x32,
    WriteComplete = 0x40,
    WriteError = 0x41,
    WriteProtected = 0x42,
    MemoryFull = 0x44,
    NoExpansion = 0x45
};

/// Byte 6 of a dump or request.
enum class Kind : std::uint8_t { Single = 0x00, DrumKit = 0x10, DrumInstrument = 0x11, Multi = 0x20 };

/// Single banks as numbered in SysEx (byte 7). There is no bank C. B is the
/// K5000W's PCM bank; D exists on the S and R; E and F need an ME-1.
enum class SingleBank : std::uint8_t { A = 0x00, B = 0x01, D = 0x02, E = 0x03, F = 0x04 };

[[nodiscard]] std::optional<SingleBank> singleBankFromByte(std::uint8_t byte) noexcept;
[[nodiscard]] char bankLetter(SingleBank bank) noexcept;

enum class MessageType {
    OneSingleDump,
    SingleBlockDump,
    OneMultiDump,
    MultiBlockDump,
    OneSingleRequest,
    SingleBlockRequest,
    OneMultiRequest,
    MultiBlockRequest,
    WriteComplete,
    WriteError,
    WriteProtected,
    MemoryFull,
    NoExpansion,
    OtherK5000, ///< a K5000 message this version does not read
    NotK5000    ///< not a Kawai K5000 message at all
};

std::string_view toString(MessageType type) noexcept;

struct Classified {
    MessageType type = MessageType::NotK5000;
    std::uint8_t channel = 0;
};

[[nodiscard]] Classified classify(const Frame& frame) noexcept;

// --- tone map -------------------------------------------------------------

using ToneMap = std::bitset<kSinglesPerBank>;

/// 19 bytes, 7 slots per byte, least significant bit first.
[[nodiscard]] std::array<std::uint8_t, kToneMapSize> encodeToneMap(const ToneMap& map);
/// nullopt when a byte is not 7-bit or the last byte has bits beyond slot 128.
[[nodiscard]] std::optional<ToneMap> decodeToneMap(std::span<const std::uint8_t> bytes);

// --- requests ---------------------------------------------------------------

[[nodiscard]] Frame oneSingleRequest(std::uint8_t channel, SingleBank bank, int slot);
/// With the trailing 0x00 that Edisyn and KnobKraft both send.
[[nodiscard]] Frame singleBlockRequest(std::uint8_t channel, SingleBank bank);
/// Edisyn's form, with a 0x00 before the number (Hypothesis: one source).
[[nodiscard]] Frame oneMultiRequest(std::uint8_t channel, int number);
[[nodiscard]] Frame multiBlockRequest(std::uint8_t channel);

// --- dumps ------------------------------------------------------------------

struct EncodeResult {
    bool ok = false;
    Frame frame;
    std::string message;
};

/// Wrap one healthy Single: `patch` must parse as Valid on its own.
[[nodiscard]] EncodeResult encodeOneSingle(std::uint8_t channel, SingleBank bank, int slot,
                                           std::span<const std::uint8_t> patch);

struct BlockEntry {
    int slot = 0;
    std::vector<std::uint8_t> patch;
};

/// A Single block dump: at least one entry (an empty bank is refused), slots
/// unique and 0..127, each patch Valid on its own, at most kBankMemory bytes
/// of patches. Written in slot order.
[[nodiscard]] EncodeResult encodeSingleBlock(std::uint8_t channel, SingleBank bank,
                                             std::vector<BlockEntry> entries);

/// Wrap one KC1 (exactly 103 bytes, 7-bit). The bytes are carried as they are.
[[nodiscard]] EncodeResult encodeOneMulti(std::uint8_t channel, int number,
                                          std::span<const std::uint8_t> multi);
/// Wrap a KCA (exactly 6592 bytes, 7-bit).
[[nodiscard]] EncodeResult encodeMultiBlock(std::uint8_t channel, std::span<const std::uint8_t> multis);

struct DumpSingle {
    int slot = 0;
    ka1::Single single; ///< rawPayload holds exactly the patch's bytes
    bool structureKnown = false;
};

struct DecodedSingles {
    bool recognised = false; ///< a Single dump at all
    std::uint8_t channel = 0;
    SingleBank bank = SingleBank::A;
    std::vector<DumpSingle> singles;
    std::vector<int> unreadableSlots; ///< marked present but not located, or ambiguous
    ValidationState validationState = ValidationState::Malformed;
    std::vector<Diagnostic> diagnostics;
};

/// Some real bank dumps hold leftover 806-byte blocks between their patches.
/// They are skipped and reported (SysexSurplusBlocks), so the dump is not Valid;
/// every patch is still returned as an unbroken run of bytes of the message. A
/// slot that the leftovers allow to be read in more than one way is listed in
/// unreadableSlots (SysexPatchAmbiguous) instead of being guessed at.
///
/// One real dump holds one patch more than its tone map marks. If the marked
/// slots have no gap, the last patch is reported (SysexUnannouncedPatch, offset
/// in the message) and not returned: the dump does not say which slot it has.
/// The dump is StructurallyAmbiguous, because the tone map may also be right and
/// another patch the extra one; those behind it would then be one slot off.
[[nodiscard]] DecodedSingles decodeSingles(const Frame& frame);

struct DumpMulti {
    int number = 0;
    kc1::Multi multi;
};

struct DecodedMultis {
    bool recognised = false;
    std::uint8_t channel = 0;
    std::vector<DumpMulti> multis;
    ValidationState validationState = ValidationState::Malformed;
    std::vector<Diagnostic> diagnostics;
};

[[nodiscard]] DecodedMultis decodeMultis(const Frame& frame);

// --- device identity (Hypothesis: KnobKraft only) ---------------------------

[[nodiscard]] Frame identityRequest(std::uint8_t channel);

enum class Model { K5000W, K5000S, K5000R, Unknown };

struct Identity {
    Model model = Model::Unknown;
    bool me1Installed = false;
};

/// The 15-byte universal identity reply as KnobKraft reads it: byte 9 the
/// model, byte 13 the ME-1. nullopt for anything else.
[[nodiscard]] std::optional<Identity> parseIdentityReply(const Frame& frame) noexcept;

[[nodiscard]] const FormatSupport& support() noexcept;

} // namespace k5000::sysex
