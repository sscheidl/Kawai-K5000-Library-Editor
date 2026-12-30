#include "k5000/library/Workspace.h"

#include "k5000/library/Library.h"

#include <algorithm>
#include <cstdio>
#include <set>

namespace k5000::library {
namespace {

std::string countText(std::size_t count) {
    return std::to_string(count) + (count == 1 ? " preset" : " presets");
}

Plan refuse(std::string message) {
    Plan plan;
    plan.ok = false;
    plan.message = std::move(message);
    return plan;
}

/// Drops entries that would not change anything, so an empty plan really means
/// "nothing to do".
void pruneNoOps(std::vector<SlotChange>& changes) {
    changes.erase(std::remove_if(changes.begin(), changes.end(),
                                 [](const SlotChange& c) { return c.before == c.after; }),
                  changes.end());
}

} // namespace

/// The one command type the workspace uses: a set of slot values before and
/// after. Undo and redo are symmetric by construction.
class SlotEditCommand final : public Command {
public:
    SlotEditCommand(Workspace& workspace, std::vector<SlotChange> changes, std::string text)
        : workspace_(workspace), changes_(std::move(changes)), text_(std::move(text)) {}

    void redo() override {
        for (const SlotChange& change : changes_) {
            workspace_.slot(change.where) = change.after;
        }
        workspace_.notify();
    }

    void undo() override {
        for (const SlotChange& change : changes_) {
            workspace_.slot(change.where) = change.before;
        }
        workspace_.notify();
    }

    [[nodiscard]] std::string text() const override { return text_; }

private:
    Workspace& workspace_;
    std::vector<SlotChange> changes_;
    std::string text_;
};

char bankLetter(BankId bank) noexcept {
    switch (bank) {
    case BankId::A:
        return 'A';
    case BankId::D:
        return 'D';
    case BankId::E:
        return 'E';
    case BankId::F:
        return 'F';
    }
    return '?';
}

std::optional<BankId> bankFromLetter(char letter) noexcept {
    switch (letter) {
    case 'A':
    case 'a':
        return BankId::A;
    case 'D':
    case 'd':
        return BankId::D;
    case 'E':
    case 'e':
        return BankId::E;
    case 'F':
    case 'f':
        return BankId::F;
    default:
        return std::nullopt;
    }
}

std::string SlotRef::label() const {
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%c%03d", bankLetter(bank), slot + 1);
    return buffer;
}

const PresetPtr& Workspace::at(SlotRef ref) const {
    static const PresetPtr empty;
    if (!ref.valid()) {
        return empty;
    }
    return banks_[static_cast<std::size_t>(ref.bank)][static_cast<std::size_t>(ref.slot)];
}

PresetPtr& Workspace::slot(SlotRef ref) {
    return banks_[static_cast<std::size_t>(ref.bank)][static_cast<std::size_t>(ref.slot)];
}

int Workspace::occupiedCount(BankId bank) const noexcept {
    const auto& slots = banks_[static_cast<std::size_t>(bank)];
    return static_cast<int>(
        std::count_if(slots.begin(), slots.end(), [](const PresetPtr& p) { return p != nullptr; }));
}

std::size_t Workspace::usedBytes(BankId bank) const noexcept {
    std::size_t total = 0;
    for (const PresetPtr& preset : banks_[static_cast<std::size_t>(bank)]) {
        if (preset) {
            total += preset->size();
        }
    }
    return total;
}

std::optional<int> Workspace::firstFreeSlot(BankId bank, int from) const noexcept {
    for (int i = std::max(from, 0); i < kSlotsPerBank; ++i) {
        if (!banks_[static_cast<std::size_t>(bank)][static_cast<std::size_t>(i)]) {
            return i;
        }
    }
    return std::nullopt;
}

Plan Workspace::planPlace(const std::vector<PresetPtr>& presets, SlotRef start) const {
    if (presets.empty()) {
        return refuse("Nothing to place.");
    }
    if (!start.valid()) {
        return refuse("The destination slot does not exist.");
    }
    for (const PresetPtr& preset : presets) {
        if (!preset || !preset->usable()) {
            return refuse("A preset with an unknown or damaged structure, or whose source is missing or has "
                          "changed, cannot be placed in a bank. It stays in the Library for inspection.");
        }
    }
    if (start.slot + static_cast<int>(presets.size()) > kSlotsPerBank) {
        return refuse(countText(presets.size()) + " do not fit from " + start.label() +
                      " to the end of Bank " + bankLetter(start.bank) + ".");
    }

    Plan plan;
    for (std::size_t i = 0; i < presets.size(); ++i) {
        const SlotRef where{start.bank, start.slot + static_cast<int>(i)};
        if (occupied(where)) {
            return refuse("Slot " + where.label() + " is occupied. Nothing was overwritten.");
        }
        plan.changes.push_back(SlotChange{where, nullptr, presets[i]});
    }
    plan.ok = true;
    plan.text = "Place " + countText(presets.size());
    return plan;
}

Plan Workspace::planPlaceEach(const std::vector<std::pair<SlotRef, PresetPtr>>& placements) const {
    if (placements.empty()) {
        return refuse("Nothing to place.");
    }
    Plan plan;
    for (const auto& [where, preset] : placements) {
        if (!where.valid()) {
            return refuse("A destination slot does not exist.");
        }
        if (!preset || !preset->usable()) {
            return refuse("A preset with an unknown or damaged structure, or whose source is missing or has "
                          "changed, cannot be placed in a bank. It stays in the Library for inspection.");
        }
        if (occupied(where)) {
            return refuse("Slot " + where.label() + " is occupied. Nothing was overwritten.");
        }
        for (const SlotChange& earlier : plan.changes) {
            if (earlier.where == where) {
                return refuse("Slot " + where.label() + " is named twice. Nothing was placed.");
            }
        }
        plan.changes.push_back(SlotChange{where, nullptr, preset});
    }
    plan.ok = true;
    plan.text = "Place " + countText(placements.size());
    return plan;
}

Plan Workspace::planFill(const std::vector<PresetPtr>& presets, SlotRef start) const {
    if (presets.empty()) {
        return refuse("Nothing to place.");
    }
    if (!start.valid()) {
        return refuse("The destination slot does not exist.");
    }

    Plan plan;
    std::size_t unusable = 0;
    int cursor = start.slot;
    for (const PresetPtr& preset : presets) {
        if (!preset || !preset->usable()) {
            ++unusable;
            if (preset) {
                plan.unplaced.push_back(preset);
            }
            continue;
        }
        const auto free = firstFreeSlot(start.bank, cursor);
        if (!free) {
            plan.unplaced.push_back(preset);
            continue;
        }
        plan.changes.push_back(SlotChange{SlotRef{start.bank, *free}, nullptr, preset});
        cursor = *free + 1;
    }

    if (plan.changes.empty()) {
        Plan refused = refuse(unusable == presets.size()
                                  ? "None of the selected presets can be placed: their structure is "
                                    "unknown or damaged."
                                  : std::string("Bank ") + bankLetter(start.bank) +
                                        " has no free slot from " + start.label() + " on.");
        refused.unplaced = std::move(plan.unplaced);
        return refused;
    }

    plan.ok = true;
    plan.text = "Add " + countText(plan.changes.size()) + " to Bank " + bankLetter(start.bank);
    if (!plan.unplaced.empty()) {
        plan.message = countText(plan.unplaced.size()) + " could not be placed";
        if (unusable != 0) {
            plan.message += " (" + std::to_string(unusable) + " with an unknown or damaged structure)";
        }
        plan.message += ".";
    }
    return plan;
}

Plan Workspace::planMove(std::vector<SlotRef> sources, SlotRef target) const {
    if (!target.valid()) {
        return refuse("The destination slot does not exist.");
    }
    std::sort(sources.begin(), sources.end());
    sources.erase(std::unique(sources.begin(), sources.end()), sources.end());
    sources.erase(std::remove_if(sources.begin(), sources.end(),
                                 [this](const SlotRef& ref) { return !ref.valid() || !occupied(ref); }),
                  sources.end());
    if (sources.empty()) {
        return refuse("Nothing to move.");
    }
    if (target.slot + static_cast<int>(sources.size()) > kSlotsPerBank) {
        return refuse(countText(sources.size()) + " do not fit from " + target.label() +
                      " to the end of Bank " + bankLetter(target.bank) + ".");
    }

    const std::set<SlotRef> vacated(sources.begin(), sources.end());
    std::vector<SlotRef> destinations;
    destinations.reserve(sources.size());
    for (std::size_t i = 0; i < sources.size(); ++i) {
        const SlotRef where{target.bank, target.slot + static_cast<int>(i)};
        if (occupied(where) && vacated.count(where) == 0) {
            return refuse("Slot " + where.label() + " is occupied. Nothing was moved or overwritten.");
        }
        destinations.push_back(where);
    }

    // Net effect per touched slot: every source empties unless it is also a
    // destination, every destination receives its preset.
    Plan plan;
    const std::set<SlotRef> destinationSet(destinations.begin(), destinations.end());
    for (const SlotRef& source : sources) {
        if (destinationSet.count(source) == 0) {
            plan.changes.push_back(SlotChange{source, at(source), nullptr});
        }
    }
    for (std::size_t i = 0; i < sources.size(); ++i) {
        plan.changes.push_back(SlotChange{destinations[i], at(destinations[i]), at(sources[i])});
    }
    pruneNoOps(plan.changes);
    if (plan.changes.empty()) {
        return refuse("The presets are already there.");
    }
    plan.ok = true;
    plan.text = "Move " + countText(sources.size());
    return plan;
}

Plan Workspace::planSwap(SlotRef a, SlotRef b) const {
    if (!a.valid() || !b.valid()) {
        return refuse("The slot does not exist.");
    }
    if (a == b || at(a) == at(b)) {
        return refuse("Nothing to swap.");
    }
    Plan plan;
    plan.changes.push_back(SlotChange{a, at(a), at(b)});
    plan.changes.push_back(SlotChange{b, at(b), at(a)});
    plan.ok = true;
    plan.text = "Swap " + a.label() + " and " + b.label();
    return plan;
}

Plan Workspace::planClear(const std::vector<SlotRef>& slots) const {
    Plan plan;
    std::set<SlotRef> seen;
    for (const SlotRef& ref : slots) {
        if (ref.valid() && occupied(ref) && seen.insert(ref).second) {
            plan.changes.push_back(SlotChange{ref, at(ref), nullptr});
        }
    }
    if (plan.changes.empty()) {
        return refuse("Nothing to clear.");
    }
    plan.ok = true;
    plan.text =
        "Clear " + std::to_string(plan.changes.size()) + (plan.changes.size() == 1 ? " slot" : " slots");
    return plan;
}

Plan Workspace::planSortByName(BankId bank) const {
    std::vector<SlotRef> positions;
    std::vector<PresetPtr> presets;
    for (int i = 0; i < kSlotsPerBank; ++i) {
        const SlotRef ref{bank, i};
        if (occupied(ref)) {
            positions.push_back(ref);
            presets.push_back(at(ref));
        }
    }
    if (presets.size() < 2) {
        return refuse("Nothing to sort.");
    }
    // Stable, so presets that share a name keep their current relative order.
    std::stable_sort(presets.begin(), presets.end(),
                     [](const PresetPtr& a, const PresetPtr& b) { return compareNames(*a, *b) < 0; });

    Plan plan;
    for (std::size_t i = 0; i < positions.size(); ++i) {
        plan.changes.push_back(SlotChange{positions[i], at(positions[i]), presets[i]});
    }
    pruneNoOps(plan.changes);
    if (plan.changes.empty()) {
        return refuse(std::string("Bank ") + bankLetter(bank) + " is already in name order.");
    }
    plan.ok = true;
    plan.text = std::string("Sort Bank ") + bankLetter(bank) + " slots by name";
    return plan;
}

Plan Workspace::planCompact(BankId bank) const {
    std::vector<PresetPtr> presets;
    for (int i = 0; i < kSlotsPerBank; ++i) {
        const SlotRef ref{bank, i};
        if (occupied(ref)) {
            presets.push_back(at(ref));
        }
    }
    Plan plan;
    for (int i = 0; i < kSlotsPerBank; ++i) {
        const SlotRef ref{bank, i};
        const PresetPtr after =
            static_cast<std::size_t>(i) < presets.size() ? presets[static_cast<std::size_t>(i)] : nullptr;
        plan.changes.push_back(SlotChange{ref, at(ref), after});
    }
    pruneNoOps(plan.changes);
    if (plan.changes.empty()) {
        return refuse(std::string("Bank ") + bankLetter(bank) + " has no gaps.");
    }
    plan.ok = true;
    plan.text = std::string("Close gaps in Bank ") + bankLetter(bank);
    return plan;
}

std::vector<SlotRef> Workspace::slotsHolding(const PresetPtr& preset) const {
    std::vector<SlotRef> slots;
    if (!preset) {
        return slots;
    }
    for (int b = 0; b < kBankCount; ++b) {
        for (int i = 0; i < kSlotsPerBank; ++i) {
            const SlotRef ref{static_cast<BankId>(b), i};
            if (at(ref) == preset) {
                slots.push_back(ref);
            }
        }
    }
    return slots;
}

void Workspace::reset(const std::vector<std::pair<SlotRef, PresetPtr>>& contents) {
    for (auto& bank : banks_) {
        bank.fill(nullptr);
    }
    for (const auto& [ref, preset] : contents) {
        if (ref.valid()) {
            slot(ref) = preset;
        }
    }
    notify();
}

bool Workspace::apply(const Plan& plan, CommandStack& stack) {
    if (!plan.ok || plan.changes.empty()) {
        return false;
    }
    // A plan describes the workspace it was made from. If that has changed in
    // the meantime, applying it would overwrite something the plan never saw.
    for (const SlotChange& change : plan.changes) {
        if (!change.where.valid() || at(change.where) != change.before) {
            return false;
        }
    }
    stack.push(std::make_unique<SlotEditCommand>(*this, plan.changes, plan.text));
    return true;
}

void Workspace::notify() const {
    if (changed_) {
        changed_();
    }
}

} // namespace k5000::library
