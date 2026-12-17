#include "k5000/library/LibraryCommands.h"

#include <set>

namespace k5000::library {
namespace {

class RemoveFromLibraryCommand final : public Command {
public:
    RemoveFromLibraryCommand(Library& library, std::vector<std::uint64_t> ids, std::string text)
        : library_(library), ids_(std::move(ids)), text_(std::move(text)) {}

    void redo() override { removed_ = library_.remove(ids_); }
    void undo() override { library_.restore(removed_); }
    [[nodiscard]] std::string text() const override { return text_; }

private:
    Library& library_;
    std::vector<std::uint64_t> ids_;
    std::vector<Library::Removed> removed_;
    std::string text_;
};

} // namespace

RemovalPlan planRemoval(const Library& library, const Workspace& workspace,
                        const std::vector<PresetPtr>& presets) {
    RemovalPlan plan;
    std::set<std::uint64_t> seen;
    std::vector<std::string> inUse;
    for (const PresetPtr& preset : presets) {
        if (!preset || library.find(preset->id) != preset || !seen.insert(preset->id).second) {
            continue;
        }
        const auto slots = workspace.slotsHolding(preset);
        if (!slots.empty()) {
            std::string where;
            for (const SlotRef& ref : slots) {
                where += (where.empty() ? "" : ", ") + ref.label();
            }
            inUse.push_back(preset->single.trimmedName() + " (" + where + ")");
            continue;
        }
        plan.ids.push_back(preset->id);
    }

    if (!inUse.empty()) {
        plan.ok = false;
        plan.ids.clear();
        plan.message = "Nothing was removed: still placed in a bank - ";
        for (std::size_t i = 0; i < inUse.size() && i < 5; ++i) {
            plan.message += (i == 0 ? "" : "; ") + inUse[i];
        }
        if (inUse.size() > 5) {
            plan.message += "; and " + std::to_string(inUse.size() - 5) + " more";
        }
        plan.message += ". Clear those slots first.";
        return plan;
    }
    if (plan.ids.empty()) {
        plan.message = "Nothing to remove.";
        return plan;
    }
    plan.ok = true;
    plan.text = "Remove " + std::to_string(plan.ids.size()) +
                (plan.ids.size() == 1 ? " preset" : " presets") + " from the Library";
    return plan;
}

bool applyRemoval(Library& library, const RemovalPlan& plan, CommandStack& stack) {
    if (!plan.ok || plan.ids.empty()) {
        return false;
    }
    for (const std::uint64_t id : plan.ids) {
        if (!library.find(id)) {
            return false;
        }
    }
    stack.push(std::make_unique<RemoveFromLibraryCommand>(library, plan.ids, plan.text));
    return true;
}

} // namespace k5000::library
