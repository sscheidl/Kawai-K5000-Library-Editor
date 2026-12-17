#include "k5000/core/CommandStack.h"

namespace k5000 {

void CommandStack::push(std::unique_ptr<Command> command) {
    if (!command) {
        return;
    }
    if (cleanIndex_ > index_) {
        cleanIndex_ = kUnreachable; // the saved state lay on the branch being discarded
    }
    commands_.resize(index_);
    command->redo();
    commands_.push_back(std::move(command));
    index_ = commands_.size();
    notify();
}

void CommandStack::undo() {
    if (!canUndo()) {
        return;
    }
    --index_;
    commands_[index_]->undo();
    notify();
}

void CommandStack::redo() {
    if (!canRedo()) {
        return;
    }
    commands_[index_]->redo();
    ++index_;
    notify();
}

std::string CommandStack::undoText() const {
    return canUndo() ? commands_[index_ - 1]->text() : std::string();
}

std::string CommandStack::redoText() const {
    return canRedo() ? commands_[index_]->text() : std::string();
}

void CommandStack::clear() {
    commands_.clear();
    index_ = 0;
    cleanIndex_ = 0;
    notify();
}

void CommandStack::notify() const {
    if (changed_) {
        changed_();
    }
}

} // namespace k5000
