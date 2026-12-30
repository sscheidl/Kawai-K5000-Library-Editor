#include "k5000/device/FakeTransport.h"
#include "k5000/device/Receiver.h"

#include <algorithm>

namespace k5000::device {

std::string_view toString(PortStatus status) noexcept {
    switch (status) {
    case PortStatus::Ok:
        return "ok";
    case PortStatus::NotOpen:
        return "no port open";
    case PortStatus::Disconnected:
        return "port disconnected";
    case PortStatus::Error:
        return "port error";
    }
    return "port error";
}

std::string_view toString(WaitOutcome outcome) noexcept {
    switch (outcome) {
    case WaitOutcome::Finished:
        return "finished";
    case WaitOutcome::Timeout:
        return "timed out";
    case WaitOutcome::Cancelled:
        return "cancelled";
    case WaitOutcome::PortError:
        return "port error";
    case WaitOutcome::TooManyFrames:
        return "too many messages";
    }
    return "timed out";
}

// --- FakeTransport ------------------------------------------------------------

void FakeTransport::deliverAt(std::uint64_t atMs, std::vector<std::uint8_t> bytes) {
    queue_.push_back({atMs, nextOrder_++, std::move(bytes)});
}

void FakeTransport::deliverInPieces(std::uint64_t atMs, const std::vector<std::uint8_t>& bytes,
                                    std::size_t pieceSize, std::uint32_t gapMs) {
    pieceSize = std::max<std::size_t>(pieceSize, 1);
    std::uint64_t at = atMs;
    for (std::size_t i = 0; i < bytes.size(); i += pieceSize) {
        const std::size_t end = std::min(bytes.size(), i + pieceSize);
        deliverAt(at, std::vector<std::uint8_t>(bytes.begin() + static_cast<std::ptrdiff_t>(i),
                                                bytes.begin() + static_cast<std::ptrdiff_t>(end)));
        at += gapMs;
    }
}

PortStatus FakeTransport::send(std::span<const std::uint8_t> bytes) {
    if (sendStatus_ != PortStatus::Ok) {
        return sendStatus_;
    }
    sent_.emplace_back(bytes.begin(), bytes.end());
    if (responder_) {
        responder_(sent_.back(), clock_.nowMs());
    }
    return PortStatus::Ok;
}

PortStatus FakeTransport::poll(std::vector<std::uint8_t>& into) {
    const std::uint64_t now = clock_.nowMs();
    if (pollFailure_ && now >= pollFailure_->first) {
        return pollFailure_->second;
    }
    std::stable_sort(queue_.begin(), queue_.end(), [](const Scheduled& a, const Scheduled& b) {
        return a.atMs != b.atMs ? a.atMs < b.atMs : a.order < b.order;
    });
    std::size_t delivered = 0;
    for (const Scheduled& item : queue_) {
        if (item.atMs > now) {
            break;
        }
        into.insert(into.end(), item.bytes.begin(), item.bytes.end());
        ++delivered;
    }
    queue_.erase(queue_.begin(), queue_.begin() + static_cast<std::ptrdiff_t>(delivered));
    return PortStatus::Ok;
}

std::size_t FakeTransport::undelivered() const noexcept {
    std::size_t total = 0;
    for (const Scheduled& item : queue_) {
        total += item.bytes.size();
    }
    return total;
}

// --- Receiver -------------------------------------------------------------------

std::vector<sysex::Frame> Receiver::drain(std::size_t maxFrameSize) {
    std::vector<std::uint8_t> bytes;
    (void)transport_.poll(bytes);
    sysex::SplitResult split = sysex::splitFrames(bytes, maxFrameSize);
    return std::move(split.frames);
}

WaitResult Receiver::collect(const std::function<Verdict(const sysex::Frame&)>& judge,
                             const WaitOptions& options, const CancelToken* cancel,
                             const std::function<void(const Progress&)>& progress) {
    WaitResult result;
    sysex::FrameAssembler assembler(options.maxFrameSize);
    const std::uint64_t start = clock_.nowMs();
    std::uint64_t lastByte = start;
    std::vector<std::uint8_t> buffer;

    const auto finish = [&](WaitOutcome outcome) {
        result.outcome = outcome;
        result.elapsedMs = clock_.nowMs() - start;
        assembler.reset();
        for (auto& report : assembler.takeReports()) {
            result.streamProblems.push_back(report);
        }
        return result;
    };

    for (;;) {
        if (cancel != nullptr && cancel->cancelled.load()) {
            return finish(WaitOutcome::Cancelled);
        }
        buffer.clear();
        const PortStatus status = transport_.poll(buffer);
        if (status != PortStatus::Ok) {
            result.port = status;
            return finish(WaitOutcome::PortError);
        }
        if (!buffer.empty()) {
            // Real-time bytes (F8..FF) do not count as activity: a K5000 sends
            // Active Sensing (FE) every 270 ms while idle, which would otherwise
            // keep the idle limit from ever being reached.
            const bool data =
                std::any_of(buffer.begin(), buffer.end(), [](std::uint8_t b) { return b < 0xF8; });
            if (data) {
                lastByte = clock_.nowMs();
            }
            result.bytesReceived += buffer.size();
            assembler.feed(buffer);
            for (auto& report : assembler.takeReports()) {
                result.streamProblems.push_back(report);
            }
            // Progress follows the bytes, so a large single-message dump
            // reports while it arrives, not only once it is complete.
            if (progress) {
                progress(Progress{result.accepted.size(), result.bytesReceived});
            }
        }
        while (assembler.hasFrame()) {
            sysex::Frame frame = assembler.takeFrame();
            if (result.accepted.size() + result.ignored.size() >= options.maxFrames) {
                return finish(WaitOutcome::TooManyFrames);
            }
            const Verdict verdict = judge(frame);
            if (verdict == Verdict::Ignore) {
                result.ignored.push_back(std::move(frame));
                continue;
            }
            result.accepted.push_back(std::move(frame));
            if (verdict == Verdict::Finish) {
                return finish(WaitOutcome::Finished);
            }
        }
        const std::uint64_t now = clock_.nowMs();
        if (now - start >= options.timeoutMs || now - lastByte >= options.idleTimeoutMs) {
            return finish(WaitOutcome::Timeout);
        }
        clock_.waitMs(options.pollIntervalMs);
    }
}

} // namespace k5000::device
