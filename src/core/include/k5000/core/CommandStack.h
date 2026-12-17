#pragma once

// Transactional command history (specification section 15).
//
// Every workspace mutation is a Command pushed onto one CommandStack. Keyboard,
// menu, toolbar and drag-and-drop all go through the same push(), which is what
// makes Undo/Redo behave identically however an action was triggered. The stack
// knows nothing about banks or presets and has no Qt dependency.

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace k5000 {

class Command {
public:
    virtual ~Command() = default;

    /// Apply the change. Called once by push() and again by every redo().
    virtual void redo() = 0;
    /// Revert exactly what redo() did.
    virtual void undo() = 0;
    /// Short description for the Edit menu ("Move 3 presets").
    [[nodiscard]] virtual std::string text() const = 0;
};

class CommandStack {
public:
    /// Executes the command and makes it the newest undoable step. Anything
    /// that had been undone is discarded: history is linear.
    void push(std::unique_ptr<Command> command);

    [[nodiscard]] bool canUndo() const noexcept { return index_ > 0; }
    [[nodiscard]] bool canRedo() const noexcept { return index_ < commands_.size(); }

    /// No-ops when there is nothing to undo or redo.
    void undo();
    void redo();

    [[nodiscard]] std::string undoText() const;
    [[nodiscard]] std::string redoText() const;

    [[nodiscard]] std::size_t size() const noexcept { return commands_.size(); }
    [[nodiscard]] std::size_t index() const noexcept { return index_; }

    /// Marks the current point in the history as saved. isClean() is true
    /// exactly when undo and redo have brought the history back to it. Once
    /// the commands leading to that point are discarded by a new push, it can
    /// never be reached again.
    void setClean() noexcept { cleanIndex_ = index_; }
    [[nodiscard]] bool isClean() const noexcept { return cleanIndex_ == index_; }

    /// Removes every command. The empty history counts as clean.
    void clear();

    /// Called after every push, undo, redo and clear.
    void setChangedCallback(std::function<void()> callback) { changed_ = std::move(callback); }

private:
    void notify() const;

    std::vector<std::unique_ptr<Command>> commands_;
    std::size_t index_ = 0; // number of commands currently applied
    static constexpr std::size_t kUnreachable = static_cast<std::size_t>(-1);
    std::size_t cleanIndex_ = 0;
    std::function<void()> changed_;
};

} // namespace k5000
