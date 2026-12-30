#pragma once

// Bank A / Bank D workspace (specification sections 7 and 15).
//
// A workspace is two arrays of 128 slots, each empty or holding a preset taken
// from the Library. It is an arrangement only: nothing here is a KAA bank, no
// bank file can be written from it yet, and placing a preset copies no bytes
// and changes none.
//
// Every mutation is planned first, as a list of slot changes or a refusal with
// a reason, and then pushed onto the CommandStack as one undoable step. A plan
// that would overwrite an occupied slot is refused, never silently carried out.

#include "k5000/core/CommandStack.h"
#include "k5000/kaa/Bank.h"
#include "k5000/library/Preset.h"

#include <array>
#include <compare>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace k5000::library {

/// The K5000S/R single banks that can hold user data. A and D exist on every
/// K5000S/R. E and F are added by the ME-1 memory expansion, which not every
/// instrument has: the workspace holds them always, the GUI shows them only
/// when the user says an ME-1 is installed (docs/FORMAT_NOTES.md, "Banks").
/// B (and C on a K5000W) are ROM/PCM banks and are not offered.
enum class BankId { A = 0, D = 1, E = 2, F = 3 };

inline constexpr int kBankCount = 4;
inline constexpr int kSlotsPerBank = kaa::kSlotCount; // 128
inline constexpr std::array<BankId, kBankCount> kAllBanks{BankId::A, BankId::D, BankId::E, BankId::F};

[[nodiscard]] char bankLetter(BankId bank) noexcept;
/// 'A', 'D', 'E' or 'F' (either case); nullopt otherwise.
[[nodiscard]] std::optional<BankId> bankFromLetter(char letter) noexcept;
/// True for E and F, which need an ME-1.
[[nodiscard]] constexpr bool needsMe1(BankId bank) noexcept {
    return bank == BankId::E || bank == BankId::F;
}

struct SlotRef {
    BankId bank = BankId::A;
    int slot = 0; ///< zero-based

    [[nodiscard]] bool valid() const noexcept { return slot >= 0 && slot < kSlotsPerBank; }
    /// "A001" / "D128".
    [[nodiscard]] std::string label() const;

    friend auto operator<=>(const SlotRef&, const SlotRef&) = default;
};

struct SlotChange {
    SlotRef where;
    PresetPtr before;
    PresetPtr after;
};

/// The outcome of planning an operation. `ok` false means nothing may be
/// applied and `message` says why. `changes` may be non-empty together with
/// `unplaced` for a fill operation that ran out of free slots.
struct Plan {
    bool ok = false;
    std::string text;    ///< undo text, e.g. "Move 3 presets"
    std::string message; ///< refusal reason, or a note about unplaced items
    std::vector<SlotChange> changes;
    std::vector<PresetPtr> unplaced;
};

class Workspace {
public:
    [[nodiscard]] const PresetPtr& at(SlotRef ref) const;
    [[nodiscard]] bool occupied(SlotRef ref) const { return at(ref) != nullptr; }

    [[nodiscard]] int occupiedCount(BankId bank) const noexcept;
    /// Sum of the payload sizes in a bank. Compared against the 131072-byte
    /// KAA data region as a WARNING while arranging (decision Q3). Writing a
    /// bank (BankExport) refuses more than the region holds, which is physical.
    [[nodiscard]] std::size_t usedBytes(BankId bank) const noexcept;
    [[nodiscard]] bool overByteBudget(BankId bank) const noexcept {
        return usedBytes(bank) > kaa::kPatchDataBudget;
    }
    [[nodiscard]] std::optional<int> firstFreeSlot(BankId bank, int from = 0) const noexcept;

    // --- planning: none of these change the workspace -----------------------

    /// Put `presets` into consecutive slots starting at `start`. Every
    /// destination must be free, otherwise the whole plan is refused.
    [[nodiscard]] Plan planPlace(const std::vector<PresetPtr>& presets, SlotRef start) const;

    /// Put each preset into the slot named with it - not necessarily
    /// consecutive ones, as when a bank file is opened with its own slot
    /// numbers. Every destination must be free and named once, otherwise the
    /// whole plan is refused.
    [[nodiscard]] Plan planPlaceEach(const std::vector<std::pair<SlotRef, PresetPtr>>& placements) const;

    /// Put `presets` into the free slots at or after `start`, skipping occupied
    /// ones. Presets that do not fit are returned in `unplaced`, never dropped
    /// in silence.
    [[nodiscard]] Plan planFill(const std::vector<PresetPtr>& presets, SlotRef start) const;

    /// Move the presets in `sources` (taken in slot order, empty ones ignored)
    /// to consecutive slots starting at `target`. A destination must be free
    /// or be one of the slots being vacated.
    [[nodiscard]] Plan planMove(std::vector<SlotRef> sources, SlotRef target) const;

    /// Exchange the contents of two slots. Either may be empty.
    [[nodiscard]] Plan planSwap(SlotRef a, SlotRef b) const;

    [[nodiscard]] Plan planClear(const std::vector<SlotRef>& slots) const;

    /// Reassign the bank's presets, ordered by name, to the slots that are
    /// occupied now. This CHANGES SLOT NUMBERS - it is not a view sort.
    [[nodiscard]] Plan planSortByName(BankId bank) const;

    /// Close the gaps: occupied presets keep their order and move to the front.
    [[nodiscard]] Plan planCompact(BankId bank) const;

    /// Every slot, in either bank, that holds this preset.
    [[nodiscard]] std::vector<SlotRef> slotsHolding(const PresetPtr& preset) const;

    // --- execution -----------------------------------------------------------

    /// Push `plan` as one undoable command. Returns false, and changes nothing,
    /// when the plan was refused or is empty.
    bool apply(const Plan& plan, CommandStack& stack);

    /// Replace the whole workspace, bypassing the undo history. Only for
    /// loading a project or starting a new one; the caller clears the
    /// history at the same time. Invalid slots are ignored.
    void reset(const std::vector<std::pair<SlotRef, PresetPtr>>& contents);

    /// Called after every applied, undone or redone change, and after reset().
    void setChangedCallback(std::function<void()> callback) { changed_ = std::move(callback); }

private:
    friend class SlotEditCommand;

    [[nodiscard]] PresetPtr& slot(SlotRef ref);
    void notify() const;

    std::array<std::array<PresetPtr, kSlotsPerBank>, kBankCount> banks_{};
    std::function<void()> changed_;
};

} // namespace k5000::library
