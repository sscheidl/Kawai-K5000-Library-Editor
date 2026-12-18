#include "k5000/sysex/Frames.h"

namespace k5000::sysex {
namespace {

bool isRealTime(std::uint8_t b) noexcept {
    return b >= 0xF8;
}

} // namespace

std::string_view toString(StreamProblem problem) noexcept {
    switch (problem) {
    case StreamProblem::StrayData:
        return "stray data outside a SysEx message";
    case StreamProblem::Interrupted:
        return "SysEx message interrupted";
    case StreamProblem::Overflow:
        return "SysEx message too long";
    }
    return "SysEx stream problem";
}

FrameAssembler::FrameAssembler(std::size_t maxFrameSize)
    : maxFrameSize_(maxFrameSize < 2 ? 2 : maxFrameSize) {}

void FrameAssembler::report(StreamProblem problem, std::size_t bytes) {
    reports_.push_back({problem, bytes});
}

void FrameAssembler::feed(std::span<const std::uint8_t> bytes) {
    for (const std::uint8_t b : bytes) {
        if (isRealTime(b)) {
            continue; // real-time messages may appear anywhere and are not ours
        }
        if (b == kStart) {
            if (stray_ != 0) {
                report(StreamProblem::StrayData, stray_);
                stray_ = 0;
            }
            if (state_ == State::Collecting) {
                report(StreamProblem::Interrupted, current_.size());
            } else if (state_ == State::Discarding) {
                report(StreamProblem::Overflow, discarded_);
            }
            current_.clear();
            current_.push_back(b);
            discarded_ = 0;
            state_ = State::Collecting;
            continue;
        }
        switch (state_) {
        case State::Idle:
            // Data or status bytes between messages: channel messages and the
            // like. Counted, never adopted.
            ++stray_;
            break;
        case State::Collecting:
            if (b == kEnd) {
                current_.push_back(b);
                frames_.push_back(std::move(current_));
                current_.clear();
                state_ = State::Idle;
            } else if (b >= 0x80) {
                report(StreamProblem::Interrupted, current_.size() + 1);
                current_.clear();
                state_ = State::Idle;
            } else if (current_.size() + 1 >= maxFrameSize_) {
                // +1: the 0xF7 still has to fit.
                discarded_ = current_.size() + 1;
                current_.clear();
                current_.shrink_to_fit();
                state_ = State::Discarding;
            } else {
                current_.push_back(b);
            }
            break;
        case State::Discarding:
            ++discarded_;
            if (b == kEnd) {
                report(StreamProblem::Overflow, discarded_);
                discarded_ = 0;
                state_ = State::Idle;
            } else if (b >= 0x80) {
                report(StreamProblem::Overflow, discarded_);
                discarded_ = 0;
                state_ = State::Idle;
            }
            break;
        }
    }
}

Frame FrameAssembler::takeFrame() {
    if (frames_.empty()) {
        return {};
    }
    Frame frame = std::move(frames_.front());
    frames_.pop_front();
    return frame;
}

std::vector<StreamReport> FrameAssembler::takeReports() {
    if (stray_ != 0) {
        report(StreamProblem::StrayData, stray_);
        stray_ = 0;
    }
    std::vector<StreamReport> out;
    out.swap(reports_);
    return out;
}

void FrameAssembler::reset() {
    if (state_ == State::Collecting) {
        report(StreamProblem::Interrupted, current_.size());
    } else if (state_ == State::Discarding) {
        report(StreamProblem::Overflow, discarded_);
    }
    current_.clear();
    discarded_ = 0;
    state_ = State::Idle;
}

SplitResult splitFrames(std::span<const std::uint8_t> bytes, std::size_t maxFrameSize) {
    FrameAssembler assembler(maxFrameSize);
    assembler.feed(bytes);
    SplitResult result;
    result.endsInsideFrame = assembler.inFrame();
    assembler.reset();
    while (assembler.hasFrame()) {
        result.frames.push_back(assembler.takeFrame());
    }
    result.reports = assembler.takeReports();
    return result;
}

} // namespace k5000::sysex
