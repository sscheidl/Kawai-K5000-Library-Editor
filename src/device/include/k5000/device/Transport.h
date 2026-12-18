#pragma once

// The transport contract between the K5000 protocol code and whatever carries
// the bytes. Stage E4 implements only a deterministic fake; a real MIDI port
// adapter waits for a separate owner decision (issue 3, E4), and nothing in
// this module enumerates, opens or writes a real port.
//
// Time is injected through Clock, so every timeout, every late or stale
// message and every cancellation can be tested deterministically.

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace k5000::device {

class Clock {
public:
    virtual ~Clock() = default;
    [[nodiscard]] virtual std::uint64_t nowMs() const = 0;
    /// Let `ms` milliseconds pass (a real clock sleeps; the fake advances).
    virtual void waitMs(std::uint32_t ms) = 0;
};

/// A clock that only moves when told to.
class FakeClock final : public Clock {
public:
    [[nodiscard]] std::uint64_t nowMs() const override { return now_; }
    void waitMs(std::uint32_t ms) override { now_ += ms; }
    void advance(std::uint64_t ms) { now_ += ms; }

private:
    std::uint64_t now_ = 0;
};

enum class PortStatus {
    Ok,
    NotOpen,      ///< no port is connected
    Disconnected, ///< the port went away
    Error         ///< any other failure reported by the port
};

std::string_view toString(PortStatus status) noexcept;

class Transport {
public:
    virtual ~Transport() = default;

    /// Hand `bytes` to the port. Ok means only that the port took them. It is
    /// not an acknowledgement from the instrument, which the K5000 protocol
    /// does not provide for most messages.
    virtual PortStatus send(std::span<const std::uint8_t> bytes) = 0;

    /// Append whatever has arrived since the last call to `into`. Never
    /// blocks.
    virtual PortStatus poll(std::vector<std::uint8_t>& into) = 0;
};

} // namespace k5000::device
