#pragma once

// Deterministic stand-in for a MIDI port, for tests and for exercising the
// protocol code without hardware. It delivers scripted bytes at scripted
// times on a FakeClock, records everything sent, and can fail on demand.

#include "k5000/device/Transport.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace k5000::device {

class FakeTransport final : public Transport {
public:
    explicit FakeTransport(const Clock& clock) : clock_(clock) {}

    /// Deliver `bytes` once the clock reaches `atMs`.
    void deliverAt(std::uint64_t atMs, std::vector<std::uint8_t> bytes);
    /// Deliver `bytes` in pieces of `pieceSize`, `gapMs` apart, from `atMs`.
    void deliverInPieces(std::uint64_t atMs, const std::vector<std::uint8_t>& bytes, std::size_t pieceSize,
                         std::uint32_t gapMs);

    /// Called for every successful send, with the time it happened. A test
    /// uses it to script replies to requests (`deliverAt(now + latency, ...)`).
    using Responder = std::function<void(const std::vector<std::uint8_t>& sent, std::uint64_t nowMs)>;
    void setResponder(Responder responder) { responder_ = std::move(responder); }

    /// From now on, send() returns `status` (Ok restores normal operation).
    void failSends(PortStatus status) { sendStatus_ = status; }
    /// From the clock time `fromMs` on, poll() returns `status` and delivers nothing.
    void failPollsFrom(std::uint64_t fromMs, PortStatus status) { pollFailure_ = {fromMs, status}; }

    PortStatus send(std::span<const std::uint8_t> bytes) override;
    PortStatus poll(std::vector<std::uint8_t>& into) override;

    [[nodiscard]] const std::vector<std::vector<std::uint8_t>>& sent() const noexcept { return sent_; }
    /// Scheduled bytes not yet delivered.
    [[nodiscard]] std::size_t undelivered() const noexcept;

private:
    struct Scheduled {
        std::uint64_t atMs;
        std::size_t order; ///< keeps equal times in the order they were scheduled
        std::vector<std::uint8_t> bytes;
    };

    const Clock& clock_;
    std::vector<Scheduled> queue_;
    std::size_t nextOrder_ = 0;
    std::vector<std::vector<std::uint8_t>> sent_;
    Responder responder_;
    PortStatus sendStatus_ = PortStatus::Ok;
    std::optional<std::pair<std::uint64_t, PortStatus>> pollFailure_;
};

} // namespace k5000::device
