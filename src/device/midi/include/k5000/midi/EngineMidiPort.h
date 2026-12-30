#pragma once

// MidiPort over a TAUREON MIDI Engine transport.
//
// The engine delivers what arrives on a thread of its own; this class only
// collects those bytes for poll(). Loss reported by the engine (a full queue,
// a driver error) is never smoothed over: the next poll() returns Error, so a
// dump with a hole in it cannot be taken for a whole one.

#include "k5000/device/MidiPort.h"

#include <taureon/transports/IMidiTransport.hpp>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace k5000::device {

class EngineMidiPort final : public MidiPort {
public:
    EngineMidiPort(std::unique_ptr<taureon::midi::IMidiTransport> transport, std::string backendName);
    ~EngineMidiPort() override;

    EngineMidiPort(const EngineMidiPort&) = delete;
    EngineMidiPort& operator=(const EngineMidiPort&) = delete;

    [[nodiscard]] std::string backendName() const override { return backendName_; }
    bool refresh() override;
    [[nodiscard]] const std::vector<std::string>& inputs() const override { return inputNames_; }
    [[nodiscard]] const std::vector<std::string>& outputs() const override { return outputNames_; }
    bool open(std::optional<std::size_t> input, std::optional<std::size_t> output) override;
    void close() override;
    [[nodiscard]] bool isOpen() const override { return open_.load(); }
    [[nodiscard]] bool canSend() const override { return open_.load() && sending_; }
    [[nodiscard]] bool canReceive() const override { return open_.load() && receiving_; }
    [[nodiscard]] std::string lastError() const override;

    PortStatus send(std::span<const std::uint8_t> bytes) override;
    PortStatus poll(std::vector<std::uint8_t>& into) override;

private:
    /// Shared with the engine's handlers, which may still run for a moment
    /// after they were replaced.
    struct Inbox {
        std::mutex mutex;
        std::vector<std::uint8_t> bytes;
        bool lost = false;
        bool gone = false;    ///< the input went away
        bool goneOut = false; ///< the output went away
        std::string detail;
    };

    void setError(std::string text);

    std::unique_ptr<taureon::midi::IMidiTransport> transport_;
    std::string backendName_;
    /// More than a full bank dump several times over; reached only when
    /// nothing reads for a long time.
    static constexpr std::size_t kInboxLimit = 1024 * 1024;
    std::shared_ptr<Inbox> inbox_ = std::make_shared<Inbox>();
    bool needsClose_ = false;
    std::vector<taureon::midi::MidiEndpointDescriptor> inputs_;
    std::vector<taureon::midi::MidiEndpointDescriptor> outputs_;
    std::vector<std::string> inputNames_;
    std::vector<std::string> outputNames_;
    std::atomic<bool> open_{false};
    bool sending_ = false;
    bool receiving_ = false;
    mutable std::mutex errorMutex_;
    std::string lastError_;
};

} // namespace k5000::device