#pragma once

// One imported single preset with its provenance (specification section 4).
//
// A Preset is immutable after import. It keeps the parsed view, the raw payload
// exactly as read, and where it came from. Nothing here renames, repairs or
// re-checksums: the application has no KA1 serializer, so the only thing that
// can ever be written back is `single.rawPayload`, byte for byte.

#include "k5000/ka1/Single.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace k5000::library {

/// Whether the preset's bytes are actually here. Presets imported in this
/// session are always Present. A preset restored from a saved project is
/// Present only if its source file still holds exactly the bytes that were
/// saved; otherwise it is a placeholder that keeps the reference and nothing
/// else.
enum class SourceState {
    Present, ///< parsed from the source, bytes as recorded
    Missing, ///< the source file, or the slot in it, could not be found or read
    Changed  ///< found, but the bytes are not the ones the project recorded
};

std::string_view toString(SourceState state) noexcept;

enum class ContainerKind {
    Ka1File, ///< a standalone .KA1 file
    KaaBank, ///< a slot inside a .KAA bank
    SyxDump  ///< a Single inside a .SYX file (one-Single or bank dump)
};

std::string_view toString(ContainerKind kind) noexcept;

struct Preset {
    /// Assigned by Library::add. Zero until then.
    std::uint64_t id = 0;

    ka1::Single single;

    std::filesystem::path sourceFile;
    ContainerKind container = ContainerKind::Ka1File;

    /// Zero-based slot inside the originating KAA bank. Empty for a standalone
    /// KA1: a loose file carries no slot, and none is invented for it. Nothing
    /// in a KAA says whether it was Bank A or Bank D (docs/FORMAT_NOTES.md), so
    /// this is a number without a bank letter.
    std::optional<int> sourceSlot;

    /// For a Single from a SysEx dump: the bank letter the dump names ('A',
    /// 'D', 'E', 'F'). Zero for KA1 and KAA, which do not record one.
    char sourceBank = 0;

    SourceState sourceState = SourceState::Present;

    /// Placeholders only: where the project's relative path pointed when it
    /// was opened. Kept so that saving the project again preserves that
    /// reference instead of rebuilding it from a stale absolute path.
    std::filesystem::path alternateSource;

    /// SHA-256 of `single.rawPayload`, lowercase hex. For a placeholder, the
    /// digest the project recorded - the bytes it is waiting for.
    std::string payloadSha256;

    /// True when the structure could be traversed, so `single.structuralSize`
    /// and the payload extent are known.
    bool structureKnown = false;

    /// Set for every preset of a KAA bank whose derived base address is
    /// suspect (every readable slot failed its checksum). The bytes then most
    /// likely belong to other patches entirely - a shifted bank, not damaged
    /// presets - so they are shown but never placed or exported.
    bool containerSuspect = false;

    /// Whether this preset may be placed in a bank workspace or exported.
    ///
    /// Valid and ChecksumMismatch qualify: in both the payload extent is known
    /// and is preserved verbatim, wrong checksum included. Everything worse is
    /// listed for inspection only - a file with trailing bytes or an ambiguous
    /// extent cannot be reproduced without choosing which bytes belong to it,
    /// and neither can a slot of a bank whose base address is suspect, nor a
    /// placeholder whose source is missing or has changed.
    [[nodiscard]] bool usable() const noexcept;

    [[nodiscard]] std::size_t size() const noexcept { return single.structuralSize; }
    [[nodiscard]] int pcmSourceCount() const noexcept { return single.sourceCount - single.addSourceCount; }

    /// "2 ADD + 1 PCM", "3 ADD", "2 PCM"; empty when the sources are unknown.
    [[nodiscard]] std::string composition() const;

    /// "017" for a bank slot (one-based, three digits), empty for a loose KA1.
    [[nodiscard]] std::string sourceSlotLabel() const;
};

using PresetPtr = std::shared_ptr<const Preset>;

} // namespace k5000::library
