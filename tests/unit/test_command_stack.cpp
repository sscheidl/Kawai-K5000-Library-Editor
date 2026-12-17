// The generic undo/redo history (specification section 15).

#include "k5000/core/CommandStack.h"

#include <catch2/catch_test_macros.hpp>

using namespace k5000;

namespace {

class AddCommand final : public Command {
public:
    AddCommand(int& value, int delta) : value_(value), delta_(delta) {}
    void redo() override { value_ += delta_; }
    void undo() override { value_ -= delta_; }
    [[nodiscard]] std::string text() const override { return "Add " + std::to_string(delta_); }

private:
    int& value_;
    int delta_;
};

} // namespace

TEST_CASE("push executes, undo reverts, redo reapplies", "[undo]") {
    int value = 0;
    CommandStack stack;
    CHECK_FALSE(stack.canUndo());
    CHECK_FALSE(stack.canRedo());

    stack.push(std::make_unique<AddCommand>(value, 5));
    stack.push(std::make_unique<AddCommand>(value, 2));
    CHECK(value == 7);
    CHECK(stack.undoText() == "Add 2");

    stack.undo();
    CHECK(value == 5);
    CHECK(stack.redoText() == "Add 2");
    CHECK(stack.undoText() == "Add 5");

    stack.undo();
    CHECK(value == 0);
    CHECK_FALSE(stack.canUndo());

    stack.redo();
    stack.redo();
    CHECK(value == 7);
    CHECK_FALSE(stack.canRedo());
}

TEST_CASE("undo and redo past the ends are no-ops", "[undo]") {
    int value = 0;
    CommandStack stack;
    stack.undo();
    stack.redo();
    CHECK(value == 0);

    stack.push(std::make_unique<AddCommand>(value, 1));
    stack.redo();
    CHECK(value == 1);
    stack.undo();
    stack.undo();
    CHECK(value == 0);
}

TEST_CASE("a new command discards the redo branch", "[undo]") {
    int value = 0;
    CommandStack stack;
    stack.push(std::make_unique<AddCommand>(value, 1));
    stack.push(std::make_unique<AddCommand>(value, 10));
    stack.undo();
    stack.push(std::make_unique<AddCommand>(value, 100));

    CHECK(value == 101);
    CHECK_FALSE(stack.canRedo());
    CHECK(stack.size() == 2);

    stack.undo();
    stack.undo();
    CHECK(value == 0);
}

TEST_CASE("the change callback fires for every history change", "[undo]") {
    int value = 0;
    int notifications = 0;
    CommandStack stack;
    stack.setChangedCallback([&notifications] { ++notifications; });

    stack.push(std::make_unique<AddCommand>(value, 1));
    stack.undo();
    stack.redo();
    stack.clear();
    CHECK(notifications == 4);
    CHECK_FALSE(stack.canUndo());

    stack.undo(); // nothing to undo: no notification
    CHECK(notifications == 4);
}

TEST_CASE("the clean state follows undo and redo back to the saved point", "[undo]") {
    int value = 0;
    CommandStack stack;
    CHECK(stack.isClean());

    stack.push(std::make_unique<AddCommand>(value, 1));
    CHECK_FALSE(stack.isClean());
    stack.setClean();
    CHECK(stack.isClean());

    stack.push(std::make_unique<AddCommand>(value, 2));
    CHECK_FALSE(stack.isClean());
    stack.undo();
    CHECK(stack.isClean());
    stack.undo();
    CHECK_FALSE(stack.isClean());
    stack.redo();
    CHECK(stack.isClean());
}

TEST_CASE("a saved point on a discarded branch is never clean again", "[undo]") {
    int value = 0;
    CommandStack stack;
    stack.push(std::make_unique<AddCommand>(value, 1));
    stack.push(std::make_unique<AddCommand>(value, 2));
    stack.setClean(); // saved with both applied
    stack.undo();
    stack.push(std::make_unique<AddCommand>(value, 3)); // discards the "+2" that was saved
    CHECK_FALSE(stack.isClean());
    stack.undo();
    CHECK_FALSE(stack.isClean()); // same index as before, different history
    stack.clear();
    CHECK(stack.isClean());
}
