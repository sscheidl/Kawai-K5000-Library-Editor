#include "k5000/core/Diagnostics.h"
#include "k5000/core/VerificationLevel.h"

#include <algorithm>

namespace k5000 {

std::string_view toString(ValidationState state) noexcept {
    switch (state) {
    case ValidationState::Valid:
        return "Valid";
    case ValidationState::ChecksumMismatch:
        return "ChecksumMismatch";
    case ValidationState::StructurallyAmbiguous:
        return "StructurallyAmbiguous";
    case ValidationState::UnsupportedVariant:
        return "UnsupportedVariant";
    case ValidationState::Truncated:
        return "Truncated";
    case ValidationState::Malformed:
        return "Malformed";
    }
    return "Malformed";
}

std::string_view toString(VerificationLevel level) noexcept {
    switch (level) {
    case VerificationLevel::Unsupported:
        return "Unsupported";
    case VerificationLevel::Experimental:
        return "Experimental";
    case VerificationLevel::Observed:
        return "Observed";
    case VerificationLevel::GoldenTested:
        return "GoldenTested";
    case VerificationLevel::HardwareVerified:
        return "HardwareVerified";
    }
    return "Unsupported";
}

std::string_view toString(DiagnosticCode code) noexcept {
    switch (code) {
    case DiagnosticCode::TruncatedCommonBlock:
        return "truncated common block";
    case DiagnosticCode::TruncatedSourceDescriptors:
        return "truncated source descriptors";
    case DiagnosticCode::TruncatedAddWaveKit:
        return "truncated ADD wave kit";
    case DiagnosticCode::SourceCountOutOfRange:
        return "source count out of range";
    case DiagnosticCode::TrailingBytes:
        return "trailing bytes after the patch";
    case DiagnosticCode::PatchChecksumMismatch:
        return "patch checksum mismatch";
    case DiagnosticCode::AddWaveKitChecksumMismatch:
        return "ADD wave kit checksum mismatch";
    case DiagnosticCode::LengthConflictsWithSourceDescriptors:
        return "file length and source descriptors disagree on the ADD source count";
    case DiagnosticCode::WaveKitNumberOutOfRange:
        return "wave kit number out of range";
    case DiagnosticCode::BankUnexpectedFileSize:
        return "unexpected bank file size";
    case DiagnosticCode::BankNoOccupiedSlots:
        return "bank has no occupied slot";
    case DiagnosticCode::BankPointerBelowBase:
        return "pointer below the bank base address";
    case DiagnosticCode::BankPointerOutsideDataRegion:
        return "pointer outside the data region";
    case DiagnosticCode::BankPatchExceedsDataRegion:
        return "patch extends past the data region";
    case DiagnosticCode::BankStaleAddKitPointer:
        return "ADD wave kit pointer set beyond the source count (stale)";
    case DiagnosticCode::BankSlotUnreadable:
        return "slot could not be read";
    case DiagnosticCode::BankKitsDisplaced:
        return "ADD wave kits do not follow their patch header; read where the slot's pointers place them";
    case DiagnosticCode::BankBaseAddressSuspect:
        return "every occupied slot failed its checksum - the derived base address is suspect";
    case DiagnosticCode::ImageUnexpectedSize:
        return "not the size of a 1.44 MB floppy image";
    case DiagnosticCode::ImageBootSignatureMissing:
        return "boot sector signature 0x55AA missing";
    case DiagnosticCode::ImageGeometryNotSupported:
        return "boot sector does not describe a standard 1.44 MB FAT12 floppy";
    case DiagnosticCode::ImageMediaDescriptorMismatch:
        return "media descriptor in the FAT does not match the boot sector";
    case DiagnosticCode::ImageFatCopiesDiffer:
        return "the two FAT copies differ";
    case DiagnosticCode::ImageClusterOutOfRange:
        return "cluster number outside the data area";
    case DiagnosticCode::ImageClusterChainLoop:
        return "cluster chain loops back on itself";
    case DiagnosticCode::ImageClusterCrossLinked:
        return "cluster belongs to more than one file";
    case DiagnosticCode::ImageClusterChainTooShort:
        return "cluster chain ends before the file size it declares";
    case DiagnosticCode::ImageClusterChainTooLong:
        return "cluster chain is longer than the file size needs";
    case DiagnosticCode::ImageFreeClusterInChain:
        return "cluster chain runs into a free cluster";
    case DiagnosticCode::ImageBadClusterInChain:
        return "cluster chain runs into a cluster marked bad";
    case DiagnosticCode::ImageDirectoryEntryInvalid:
        return "invalid directory entry";
    case DiagnosticCode::ImageDirectoryTooDeep:
        return "directories nested too deeply or looping";
    case DiagnosticCode::ImageLostClusters:
        return "clusters allocated in the FAT but used by no file";
    case DiagnosticCode::ImageLongFileNamesIgnored:
        return "long file name entries present; only the 8.3 names are used";
    case DiagnosticCode::MultiUnexpectedSize:
        return "Multi data is not the expected size";
    case DiagnosticCode::MultiChecksumMismatch:
        return "Multi checksum does not match";
    case DiagnosticCode::MultiInstrumentOutOfRange:
        return "Multi section refers to an instrument number outside every bank";
    case DiagnosticCode::MultiNotSevenBit:
        return "Multi data holds a byte of 0x80 or above";
    case DiagnosticCode::SysexNotKawaiK5000:
        return "not a Kawai K5000 SysEx message";
    case DiagnosticCode::SysexUnsupportedMessage:
        return "K5000 SysEx message of a kind this version does not read";
    case DiagnosticCode::SysexMessageTooShort:
        return "SysEx message shorter than its header requires";
    case DiagnosticCode::SysexBankUnknown:
        return "SysEx message names an unknown bank";
    case DiagnosticCode::SysexSlotOutOfRange:
        return "SysEx message names a slot that does not exist";
    case DiagnosticCode::SysexToneMapInvalid:
        return "tone map has bits set beyond slot 128";
    case DiagnosticCode::SysexToneMapEmpty:
        return "bank dump marks no slot as present";
    case DiagnosticCode::SysexPatchUnreadable:
        return "a patch in the dump cannot be read; the rest of the dump cannot be located";
    case DiagnosticCode::SysexTrailingBytes:
        return "bytes left over after the last patch of the dump";
    case DiagnosticCode::SysexSurplusBlocks:
        return "leftover wave-kit blocks between the patches of the dump were skipped";
    case DiagnosticCode::SysexPatchAmbiguous:
        return "leftover bytes allow more than one reading of a patch in the dump; it was left out";
    case DiagnosticCode::SysexUnannouncedPatch:
        // message() puts the offset and the name of that last patch behind this.
        return "the dump holds one patch more than it announces, so slots may be one off; left out the last "
               "patch";
    case DiagnosticCode::SysexLastSlotsUnmarked:
        return "the dump holds slots 127 and 128 without marking them, as a K5000 sends them";
    }
    return "unknown diagnostic";
}

std::string Diagnostic::message() const {
    std::string text;
    if (!format.empty()) {
        text += std::string(format);
        text += ": ";
    }
    text += std::string(toString(code));
    if (offset) {
        text += " at offset 0x";
        constexpr char digits[] = "0123456789ABCDEF";
        std::string hex;
        auto value = *offset;
        do {
            hex.insert(hex.begin(), digits[value & 0xF]);
            value >>= 4;
        } while (value != 0);
        text += hex;
    }
    if (expected || actual) {
        text += " (expected ";
        text += expected ? std::to_string(*expected) : std::string("-");
        text += ", actual ";
        text += actual ? std::to_string(*actual) : std::string("-");
        text += ")";
    }
    if (!detail.empty()) {
        text += " - ";
        text += detail;
    }
    return text;
}

void DiagnosticSink::add(Diagnostic diagnostic) {
    state_ = worst(state_, diagnostic.severity);
    entries_.push_back(std::move(diagnostic));
}

bool DiagnosticSink::has(DiagnosticCode code) const noexcept {
    return std::any_of(entries_.begin(), entries_.end(),
                       [code](const Diagnostic& d) { return d.code == code; });
}

} // namespace k5000
