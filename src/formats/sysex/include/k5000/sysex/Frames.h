#pragma once

// MIDI System Exclusive framing, independent of any instrument.
//
// A SysEx message is 0xF0, any number of 7-bit data bytes, 0xF7. On a live
// MIDI stream it can arrive in pieces, several messages can arrive in one
// buffer, real-time bytes (0xF8..0xFF) may be interleaved anywhere, and a
// message can be cut short by another status byte. FrameAssembler turns such a
// stream into whole messages and reports everything it had to drop - it never
// repairs or guesses a missing byte.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <string_view>
#include <vector>

namespace k5000::sysex {

inline constexpr std::uint8_t kStart = 0xF0;
inline constexpr std::uint8_t kEnd = 0xF7;

/// One complete message, 0xF0 ... 0xF7 inclusive.
using Frame = std::vector<std::uint8_t>;

enum class StreamProblem {
    StrayData,   ///< data bytes outside any SysEx message (ignored)
    Interrupted, ///< a status byte (or a new 0xF0) cut a message short; it was dropped
    Overflow     ///< a message grew past the size limit; it was dropped up to its 0xF7
};

std::string_view toString(StreamProblem problem) noexcept;

struct StreamReport {
    StreamProblem problem;
    std::size_t bytes = 0; ///< how many bytes were dropped
};

class FrameAssembler {
public:
    /// `maxFrameSize` bounds memory: a message longer than this is dropped
    /// whole, never truncated into something that looks complete.
    explicit FrameAssembler(std::size_t maxFrameSize);

    /// Feed the next piece of the stream. Any size, including empty.
    void feed(std::span<const std::uint8_t> bytes);

    /// Completed messages in arrival order.
    [[nodiscard]] bool hasFrame() const noexcept { return !frames_.empty(); }
    [[nodiscard]] Frame takeFrame();

    /// Problems seen since the last call, in order.
    [[nodiscard]] std::vector<StreamReport> takeReports();

    /// True while a message has started but not ended.
    [[nodiscard]] bool inFrame() const noexcept { return state_ != State::Idle; }
    /// Bytes held for the unfinished message.
    [[nodiscard]] std::size_t pending() const noexcept { return current_.size(); }

    /// Drop any unfinished message (reported as Interrupted) and start fresh.
    void reset();

private:
    enum class State { Idle, Collecting, Discarding };

    void report(StreamProblem problem, std::size_t bytes);

    std::size_t maxFrameSize_;
    State state_ = State::Idle;
    Frame current_;
    std::size_t discarded_ = 0;
    std::size_t stray_ = 0;
    std::deque<Frame> frames_;
    std::vector<StreamReport> reports_;
};

struct SplitResult {
    std::vector<Frame> frames;
    std::vector<StreamReport> reports;
    bool endsInsideFrame = false; ///< the input stopped before a final 0xF7
};

/// Split a whole buffer, e.g. a .syx file, into messages.
[[nodiscard]] SplitResult splitFrames(std::span<const std::uint8_t> bytes, std::size_t maxFrameSize);

} // namespace k5000::sysex
