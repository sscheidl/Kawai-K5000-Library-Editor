#pragma once

// Writing workspace banks and single presets in instrument formats
// (stages E2c and E4). All of it is Experimental (decision Q4): callers offer
// it only after the user enabled it. Every file is new - an existing one is
// never replaced - and is read back before it gets its name.

#include "k5000/library/Exporter.h"
#include "k5000/library/Workspace.h"
#include "k5000/sysex/K5000.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace k5000::library {

/// The SysEx bank number for a workspace bank.
[[nodiscard]] sysex::SingleBank deviceBank(BankId bank) noexcept;

struct BankContent {
    bool ok = false;
    std::vector<std::pair<int, std::vector<std::uint8_t>>> slots; ///< (slot, patch), slot order
    std::size_t bytes = 0;
    std::string message; ///< why not, when !ok
};

/// The presets of one workspace bank, checked for writing: at least one, and
/// every one Valid with its source present. A damaged preset is never written
/// into a bank, not even one that a byte-exact KA1 export would copy.
[[nodiscard]] BankContent bankContent(const Workspace& workspace, BankId bank);

/// Write the bank as a new KAA (`target` must end in .KAA).
[[nodiscard]] ExportResult saveBankAsKaa(const Workspace& workspace, BankId bank,
                                         const std::filesystem::path& target);

/// Write the bank as a new .SYX holding one Single bank dump for `channel`
/// (0..15), addressed to the same bank letter.
[[nodiscard]] ExportResult saveBankAsSyx(const Workspace& workspace, BankId bank, std::uint8_t channel,
                                         const std::filesystem::path& target);

/// Write one preset as a new .SYX holding one Single dump for bank/slot.
[[nodiscard]] ExportResult exportSyxSingle(const Preset& preset, BankId bank, int slot, std::uint8_t channel,
                                           const std::filesystem::path& target);

} // namespace k5000::library
