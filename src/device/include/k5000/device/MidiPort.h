#pragma once

// A real MIDI port as the K5000 protocol code sees it: a Transport that can
// also list the system's ports and be opened on two of them.
//
// Who may call what: refresh(), open() and close() belong to one owner, who
// does not call them while a K5000Session is using the port on another thread.
// send() and poll() are for that session. Nothing here knows about the K5000.

#include "k5000/device/Transport.h"

#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace k5000::device {

class MidiPort : public Transport {
public:
    /// What carries the bytes, for display: "TAUREON MIDI Engine (WinMM)".
    [[nodiscard]] virtual std::string backendName() const = 0;

    /// Read the system's port list again. False, with lastError(), when the
    /// system would not give one; the previous list is then kept.
    virtual bool refresh() = 0;
    /// Names for display, in the system's order. An index into these lists is
    /// only meaningful until the next refresh().
    [[nodiscard]] virtual const std::vector<std::string>& inputs() const = 0;
    [[nodiscard]] virtual const std::vector<std::string>& outputs() const = 0;

    /// Open an input, an output or both. An open port is closed first. False,
    /// with lastError(), when the system refused; nothing is open then.
    virtual bool open(std::optional<std::size_t> input, std::optional<std::size_t> output) = 0;
    virtual void close() = 0;
    [[nodiscard]] virtual bool isOpen() const = 0;
    [[nodiscard]] virtual bool canSend() const = 0;
    [[nodiscard]] virtual bool canReceive() const = 0;

    /// Why the last refresh(), open(), send() or poll() failed.
    [[nodiscard]] virtual std::string lastError() const = 0;
};

/// The system's MIDI port, or null in a build without a MIDI backend.
[[nodiscard]] std::unique_ptr<MidiPort> makeSystemMidiPort();

/// The clock for a real port: it sleeps.
class SteadyClock final : public Clock {
public:
    [[nodiscard]] std::uint64_t nowMs() const override {
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start_)
                .count());
    }
    void waitMs(std::uint32_t ms) override { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

private:
    std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
};

} // namespace k5000::device