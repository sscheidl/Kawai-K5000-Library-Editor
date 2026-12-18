#include "k5000/library/BankExport.h"

#include "k5000/kaa/Bank.h"
#include "k5000/kaa/Writer.h"
#include "k5000/library/DiskImage.h"

#include <cstdio>

namespace k5000::library {
namespace {

namespace fs = std::filesystem;

ExportResult refuse(ExportOutcome outcome, const fs::path& target, std::string message) {
    ExportResult r;
    r.outcome = outcome;
    r.target = target;
    r.message = std::move(message);
    return r;
}

bool hasExtension(const fs::path& target, std::string_view wanted) {
    std::string ext = target.extension().string();
    for (char& c : ext) {
        c = static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
    }
    return ext == wanted;
}

} // namespace

sysex::SingleBank deviceBank(BankId bank) noexcept {
    switch (bank) {
    case BankId::A:
        return sysex::SingleBank::A;
    case BankId::D:
        return sysex::SingleBank::D;
    case BankId::E:
        return sysex::SingleBank::E;
    case BankId::F:
        return sysex::SingleBank::F;
    }
    return sysex::SingleBank::A;
}

BankContent bankContent(const Workspace& workspace, BankId bank) {
    BankContent content;
    for (int slot = 0; slot < kSlotsPerBank; ++slot) {
        const PresetPtr& preset = workspace.at({bank, slot});
        if (!preset) {
            continue;
        }
        const std::string where = SlotRef{bank, slot}.label();
        if (!preset->usable() || preset->single.validationState != ValidationState::Valid) {
            content.message = where + " holds a preset that is not Valid (" +
                              std::string(k5000::toString(preset->single.validationState)) +
                              "); a damaged preset is never written into a bank";
            return content;
        }
        content.bytes += preset->single.rawPayload.size();
        content.slots.emplace_back(slot, preset->single.rawPayload);
    }
    if (content.bytes > kaa::kDataRegionSize) {
        content.slots.clear();
        content.message = std::string("Bank ") + bankLetter(bank) + " needs " +
                          std::to_string(content.bytes) + " bytes; a bank holds " +
                          std::to_string(kaa::kDataRegionSize);
        return content;
    }
    if (content.slots.empty()) {
        content.message = std::string("Bank ") + bankLetter(bank) +
                          " is empty; an empty bank is reported to corrupt the instrument's memory";
        return content;
    }
    content.ok = true;
    return content;
}

ExportResult saveBankAsKaa(const Workspace& workspace, BankId bank, const fs::path& target) {
    if (!hasExtension(target, ".KAA")) {
        return refuse(ExportOutcome::NotExportable, target, "a bank must be saved as a .KAA file");
    }
    const BankContent content = bankContent(workspace, bank);
    if (!content.ok) {
        return refuse(ExportOutcome::NotExportable, target, content.message);
    }
    std::vector<kaa::BankEntry> entries;
    for (const auto& [slot, patch] : content.slots) {
        entries.push_back({slot, patch});
    }
    const kaa::BuildResult built = kaa::buildBank(std::move(entries));
    if (!built.ok) {
        return refuse(ExportOutcome::NotExportable, target, built.message);
    }
    ExportResult written = writeNewFileExactly(built.bytes, target);
    if (written.ok()) {
        written.message = built.message + ", verified";
    }
    return written;
}

ExportResult saveBankAsSyx(const Workspace& workspace, BankId bank, std::uint8_t channel,
                           const fs::path& target) {
    if (!hasExtension(target, ".SYX")) {
        return refuse(ExportOutcome::NotExportable, target, "a SysEx dump must be saved as a .SYX file");
    }
    const BankContent content = bankContent(workspace, bank);
    if (!content.ok) {
        return refuse(ExportOutcome::NotExportable, target, content.message);
    }
    std::vector<sysex::BlockEntry> entries;
    for (const auto& [slot, patch] : content.slots) {
        entries.push_back({slot, patch});
    }
    const sysex::EncodeResult encoded =
        sysex::encodeSingleBlock(channel, deviceBank(bank), std::move(entries));
    if (!encoded.ok) {
        return refuse(ExportOutcome::NotExportable, target, encoded.message);
    }
    // Decode what is about to be written; it must give back every slot.
    const sysex::DecodedSingles check = sysex::decodeSingles(encoded.frame);
    if (check.validationState != ValidationState::Valid || check.singles.size() != content.slots.size()) {
        return refuse(ExportOutcome::VerificationFailed, target, "the dump does not decode as the bank");
    }
    ExportResult written = writeNewFileExactly(encoded.frame, target);
    if (written.ok()) {
        written.message = std::to_string(content.slots.size()) + " presets, " +
                          std::to_string(encoded.frame.size()) + " bytes, verified";
    }
    return written;
}

ExportResult exportSyxSingle(const Preset& preset, BankId bank, int slot, std::uint8_t channel,
                             const fs::path& target) {
    if (!hasExtension(target, ".SYX")) {
        return refuse(ExportOutcome::NotExportable, target, "a SysEx dump must be saved as a .SYX file");
    }
    if (!preset.usable() || preset.single.validationState != ValidationState::Valid) {
        return refuse(ExportOutcome::NotExportable, target,
                      "only a preset that reads as Valid is written as SysEx");
    }
    const sysex::EncodeResult encoded =
        sysex::encodeOneSingle(channel, deviceBank(bank), slot, preset.single.rawPayload);
    if (!encoded.ok) {
        return refuse(ExportOutcome::NotExportable, target, encoded.message);
    }
    ExportResult written = writeNewFileExactly(encoded.frame, target);
    if (written.ok()) {
        written.message = std::to_string(encoded.frame.size()) + " bytes, verified";
    }
    return written;
}

} // namespace k5000::library
