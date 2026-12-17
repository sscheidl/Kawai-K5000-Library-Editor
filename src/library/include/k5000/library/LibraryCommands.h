#pragma once

// Removing presets from the Library, as one undoable command on the same
// history as every workspace change.
//
// Removal takes presets out of the list only. No file is touched, ever. A
// preset that still sits in a bank slot is not removed: the whole request is
// refused and the slots are named, so nothing disappears from a bank as a side
// effect.

#include "k5000/core/CommandStack.h"
#include "k5000/library/Library.h"
#include "k5000/library/Workspace.h"

#include <string>
#include <vector>

namespace k5000::library {

struct RemovalPlan {
    bool ok = false;
    std::string text;    ///< undo text
    std::string message; ///< refusal reason
    std::vector<std::uint64_t> ids;
};

[[nodiscard]] RemovalPlan planRemoval(const Library& library, const Workspace& workspace,
                                      const std::vector<PresetPtr>& presets);

/// Push the removal as one undoable command. False, changing nothing, when the
/// plan was refused or no longer matches the library.
bool applyRemoval(Library& library, const RemovalPlan& plan, CommandStack& stack);

} // namespace k5000::library
