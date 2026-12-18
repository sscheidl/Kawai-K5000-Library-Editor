#pragma once

// Waiting for SysEx replies over a Transport, with limits.
//
// Every wait is bounded: by an overall timeout, by an idle timeout between
// arriving bytes, by a frame-size limit and by a frame-count limit. It can be
// cancelled, and it reports progress. Messages that are not the expected
// reply are counted and kept for the report, never silently adopted.

#include "k5000/device/Transport.h"
#include "k5000/sysex/Frames.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>

namespace k5000::device {

/// Set from any thread to stop a wait at its next poll.
struct CancelToken {
    std::atomic<bool> cancelled{false};
};

enum class Verdict {
    Ignore, ///< not part of what we are waiting for
    Accept, ///< part of it; keep waiting for more
    Finish  ///< part of it, and the last part
};

enum class WaitOutcome {
    Finished,     ///< the accepting predicate said Finish
    Timeout,      ///< the overall or the idle timeout ran out
    Cancelled,    ///< the CancelToken was set
    PortError,    ///< the transport reported a failure
    TooManyFrames ///< more messages arrived than the limit allows
};

std::string_view toString(WaitOutcome outcome) noexcept;

struct WaitOptions {
    std::uint32_t timeoutMs = 2000;     ///< overall, from the start of the wait
    std::uint32_t idleTimeoutMs = 1000; ///< since the last byte arrived
    std::uint32_t pollIntervalMs = 5;
    std::size_t maxFrameSize = 256 * 1024;
    std::size_t maxFrames = 1024; ///< accepted + ignored
};

struct WaitResult {
    WaitOutcome outcome = WaitOutcome::Timeout;
    std::vector<sysex::Frame> accepted;
    std::vector<sysex::Frame> ignored;
    std::vector<sysex::StreamReport> streamProblems;
    PortStatus port = PortStatus::Ok;
    std::size_t bytesReceived = 0;
    std::uint64_t elapsedMs = 0;

    [[nodiscard]] bool finished() const noexcept { return outcome == WaitOutcome::Finished; }
};

/// Reported whenever bytes arrive.
struct Progress {
    std::size_t acceptedFrames = 0; ///< messages accepted before this report
    std::size_t bytesReceived = 0;
};

class Receiver {
public:
    Receiver(Transport& transport, Clock& clock) : transport_(transport), clock_(clock) {}

    /// Discard everything that has already arrived, e.g. before a request, so
    /// a stale reply to an earlier request is not taken for the new one.
    /// Returns the complete messages that were discarded.
    std::vector<sysex::Frame> drain(std::size_t maxFrameSize = 256 * 1024);

    WaitResult collect(const std::function<Verdict(const sysex::Frame&)>& judge, const WaitOptions& options,
                       const CancelToken* cancel = nullptr,
                       const std::function<void(const Progress&)>& progress = {});

private:
    Transport& transport_;
    Clock& clock_;
};

} // namespace k5000::device
