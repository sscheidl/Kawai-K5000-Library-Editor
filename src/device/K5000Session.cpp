#include "k5000/device/K5000Session.h"

namespace k5000::device {
namespace {

using sysex::Frame;
using sysex::MessageType;

RequestOutcome fromWait(WaitOutcome outcome) {
    switch (outcome) {
    case WaitOutcome::Finished:
        return RequestOutcome::Received;
    case WaitOutcome::Cancelled:
        return RequestOutcome::Cancelled;
    case WaitOutcome::PortError:
        return RequestOutcome::PortError;
    case WaitOutcome::Timeout:
    case WaitOutcome::TooManyFrames:
        break;
    }
    return RequestOutcome::NoReply;
}

bool isWriteReply(MessageType type) {
    return type == MessageType::WriteComplete || type == MessageType::WriteError ||
           type == MessageType::WriteProtected || type == MessageType::MemoryFull ||
           type == MessageType::NoExpansion;
}

} // namespace

std::string_view toString(RequestOutcome outcome) noexcept {
    switch (outcome) {
    case RequestOutcome::Received:
        return "received";
    case RequestOutcome::NoReply:
        return "no reply (empty slot, wrong unit channel, or no instrument)";
    case RequestOutcome::Cancelled:
        return "cancelled";
    case RequestOutcome::PortError:
        return "port error";
    case RequestOutcome::Refused:
        return "refused";
    }
    return "no reply";
}

std::string_view toString(SendOutcome outcome) noexcept {
    switch (outcome) {
    case SendOutcome::Sent:
        return "sent; the instrument did not confirm it";
    case SendOutcome::WriteComplete:
        return "the instrument reported the write complete";
    case SendOutcome::WriteFailed:
        return "the instrument reported a write error";
    case SendOutcome::NoWriteReply:
        return "sent; no write reply came";
    case SendOutcome::PortError:
        return "port error";
    case SendOutcome::Refused:
        return "refused; nothing was sent";
    }
    return "refused";
}

SinglesReply K5000Session::requestSingle(sysex::SingleBank bank, int slot, const CancelToken* cancel) {
    SinglesReply reply;
    if (options_.channel > 15) {
        reply.outcome = RequestOutcome::Refused;
        reply.message = "the unit channel must be 1 to 16";
        return reply;
    }
    if (slot < 0 || slot >= sysex::kSinglesPerBank) {
        reply.outcome = RequestOutcome::Refused;
        reply.message = "the slot must be 1 to 128";
        return reply;
    }
    Receiver receiver(transport_, clock_);
    reply.staleDiscarded = receiver.drain(options_.oneDump.maxFrameSize).size();
    if (cancel != nullptr && cancel->cancelled.load()) {
        reply.outcome = RequestOutcome::Cancelled;
        return reply;
    }
    const PortStatus sent = transport_.send(sysex::oneSingleRequest(options_.channel, bank, slot));
    if (sent != PortStatus::Ok) {
        reply.outcome = RequestOutcome::PortError;
        reply.port = sent;
        return reply;
    }
    const std::uint8_t channel = options_.channel;
    const WaitResult wait = receiver.collect(
        [channel, bank, slot](const Frame& f) {
            const sysex::Classified c = sysex::classify(f);
            const bool match = c.type == MessageType::OneSingleDump && c.channel == channel && f.size() > 9 &&
                               f[7] == static_cast<std::uint8_t>(bank) && f[8] == slot;
            return match ? Verdict::Finish : Verdict::Ignore;
        },
        options_.oneDump, cancel);
    reply.outcome = fromWait(wait.outcome);
    reply.port = wait.port;
    reply.ignored = wait.ignored.size();
    if (reply.outcome == RequestOutcome::Received) {
        reply.frame = wait.accepted.front();
        reply.decoded = sysex::decodeSingles(reply.frame);
    }
    return reply;
}

SinglesReply K5000Session::requestSingleBank(sysex::SingleBank bank, const CancelToken* cancel,
                                             const std::function<void(const Progress&)>& progress) {
    SinglesReply reply;
    if (options_.channel > 15) {
        reply.outcome = RequestOutcome::Refused;
        reply.message = "the unit channel must be 1 to 16";
        return reply;
    }
    if (bank == sysex::SingleBank::B) {
        reply.outcome = RequestOutcome::Refused;
        reply.message = "bank B (K5000W ROM) dumps are not read by this version";
        return reply;
    }
    Receiver receiver(transport_, clock_);
    reply.staleDiscarded = receiver.drain(options_.bankDump.maxFrameSize).size();
    if (cancel != nullptr && cancel->cancelled.load()) {
        reply.outcome = RequestOutcome::Cancelled;
        return reply;
    }
    const PortStatus sent = transport_.send(sysex::singleBlockRequest(options_.channel, bank));
    if (sent != PortStatus::Ok) {
        reply.outcome = RequestOutcome::PortError;
        reply.port = sent;
        return reply;
    }
    const std::uint8_t channel = options_.channel;
    const WaitResult wait = receiver.collect(
        [channel, bank](const Frame& f) {
            const sysex::Classified c = sysex::classify(f);
            const bool match = c.type == MessageType::SingleBlockDump && c.channel == channel &&
                               f.size() > 8 && f[7] == static_cast<std::uint8_t>(bank);
            return match ? Verdict::Finish : Verdict::Ignore;
        },
        options_.bankDump, cancel, progress);
    reply.outcome = fromWait(wait.outcome);
    reply.port = wait.port;
    reply.ignored = wait.ignored.size();
    if (reply.outcome == RequestOutcome::Received) {
        reply.frame = wait.accepted.front();
        reply.decoded = sysex::decodeSingles(reply.frame);
    } else if (wait.bytesReceived > 0 && reply.outcome == RequestOutcome::NoReply) {
        reply.message = "part of a dump arrived (" + std::to_string(wait.bytesReceived) +
                        " bytes) but it did not complete; nothing was kept";
    }
    return reply;
}

MultisReply K5000Session::requestMulti(int number, const CancelToken* cancel) {
    MultisReply reply;
    if (options_.channel > 15) {
        reply.outcome = RequestOutcome::Refused;
        reply.message = "the unit channel must be 1 to 16";
        return reply;
    }
    if (number < 0 || number >= sysex::kMultisPerBank) {
        reply.outcome = RequestOutcome::Refused;
        reply.message = "the Multi number must be 1 to 64";
        return reply;
    }
    Receiver receiver(transport_, clock_);
    reply.staleDiscarded = receiver.drain(options_.oneDump.maxFrameSize).size();
    const PortStatus sent = transport_.send(sysex::oneMultiRequest(options_.channel, number));
    if (sent != PortStatus::Ok) {
        reply.outcome = RequestOutcome::PortError;
        reply.port = sent;
        return reply;
    }
    const std::uint8_t channel = options_.channel;
    const WaitResult wait = receiver.collect(
        [channel, number](const Frame& f) {
            const sysex::Classified c = sysex::classify(f);
            return c.type == MessageType::OneMultiDump && c.channel == channel && f.size() > 8 &&
                           f[7] == number
                       ? Verdict::Finish
                       : Verdict::Ignore;
        },
        options_.oneDump, cancel);
    reply.outcome = fromWait(wait.outcome);
    reply.port = wait.port;
    reply.ignored = wait.ignored.size();
    if (reply.outcome == RequestOutcome::Received) {
        reply.frame = wait.accepted.front();
        reply.decoded = sysex::decodeMultis(reply.frame);
    }
    return reply;
}

MultisReply K5000Session::requestMultiBank(const CancelToken* cancel) {
    MultisReply reply;
    if (options_.channel > 15) {
        reply.outcome = RequestOutcome::Refused;
        reply.message = "the unit channel must be 1 to 16";
        return reply;
    }
    Receiver receiver(transport_, clock_);
    reply.staleDiscarded = receiver.drain(options_.bankDump.maxFrameSize).size();
    if (cancel != nullptr && cancel->cancelled.load()) {
        reply.outcome = RequestOutcome::Cancelled;
        return reply;
    }
    const PortStatus sent = transport_.send(sysex::multiBlockRequest(options_.channel));
    if (sent != PortStatus::Ok) {
        reply.outcome = RequestOutcome::PortError;
        reply.port = sent;
        return reply;
    }
    const std::uint8_t channel = options_.channel;
    const WaitResult wait = receiver.collect(
        [channel](const Frame& f) {
            const sysex::Classified c = sysex::classify(f);
            return c.type == MessageType::MultiBlockDump && c.channel == channel ? Verdict::Finish
                                                                                 : Verdict::Ignore;
        },
        options_.bankDump, cancel);
    reply.outcome = fromWait(wait.outcome);
    reply.port = wait.port;
    reply.ignored = wait.ignored.size();
    if (reply.outcome == RequestOutcome::Received) {
        reply.frame = wait.accepted.front();
        reply.decoded = sysex::decodeMultis(reply.frame);
    }
    return reply;
}

SendResult K5000Session::sendFrame(const Frame& frame, bool waitForReply, const CancelToken* cancel) {
    SendResult result;
    Receiver receiver(transport_, clock_);
    (void)receiver.drain(options_.writeReply.maxFrameSize);
    if (cancel != nullptr && cancel->cancelled.load()) {
        // Cancelled before the first byte: the instrument keeps what it has.
        result.outcome = SendOutcome::Refused;
        result.message = "cancelled before anything was sent";
        return result;
    }
    const PortStatus sent = transport_.send(frame);
    if (sent != PortStatus::Ok) {
        result.outcome = SendOutcome::PortError;
        result.port = sent;
        return result;
    }
    if (!waitForReply) {
        result.outcome = SendOutcome::Sent;
        return result;
    }
    const std::uint8_t channel = options_.channel;
    const WaitResult wait = receiver.collect(
        [channel](const Frame& f) {
            const sysex::Classified c = sysex::classify(f);
            return isWriteReply(c.type) && c.channel == channel ? Verdict::Finish : Verdict::Ignore;
        },
        options_.writeReply, cancel);
    switch (wait.outcome) {
    case WaitOutcome::Finished:
        result.reply = sysex::classify(wait.accepted.front()).type;
        result.outcome = result.reply == MessageType::WriteComplete ? SendOutcome::WriteComplete
                                                                    : SendOutcome::WriteFailed;
        result.message = std::string(sysex::toString(result.reply));
        break;
    case WaitOutcome::PortError:
        result.outcome = SendOutcome::PortError;
        result.port = wait.port;
        break;
    case WaitOutcome::Cancelled:
        result.outcome = SendOutcome::NoWriteReply;
        result.message = "the wait was cancelled";
        break;
    case WaitOutcome::Timeout:
    case WaitOutcome::TooManyFrames:
        result.outcome = SendOutcome::NoWriteReply;
        result.message = "the instrument did not answer in time";
        break;
    }
    return result;
}

SendResult K5000Session::sendSingle(sysex::SingleBank bank, int slot, std::span<const std::uint8_t> patch,
                                    bool waitForReply, const CancelToken* cancel) {
    if (bank == sysex::SingleBank::B) {
        return {SendOutcome::Refused, MessageType::NotK5000, PortStatus::Ok, "bank B is ROM"};
    }
    const sysex::EncodeResult encoded = sysex::encodeOneSingle(options_.channel, bank, slot, patch);
    if (!encoded.ok) {
        return {SendOutcome::Refused, MessageType::NotK5000, PortStatus::Ok, encoded.message};
    }
    return sendFrame(encoded.frame, waitForReply, cancel);
}

SendResult K5000Session::sendSingleBank(sysex::SingleBank bank, std::vector<sysex::BlockEntry> entries,
                                        bool waitForReply, const CancelToken* cancel) {
    const sysex::EncodeResult encoded = sysex::encodeSingleBlock(options_.channel, bank, std::move(entries));
    if (!encoded.ok) {
        return {SendOutcome::Refused, MessageType::NotK5000, PortStatus::Ok, encoded.message};
    }
    return sendFrame(encoded.frame, waitForReply, cancel);
}

SendResult K5000Session::sendMulti(int number, std::span<const std::uint8_t> multi, bool waitForReply,
                                   const CancelToken* cancel) {
    // A Multi whose own checksum does not hold is not sent: the instrument
    // would be handed data this version cannot vouch for.
    const auto checksum = kc1::computeChecksum(multi);
    if (!checksum || *checksum != multi.front()) {
        return {SendOutcome::Refused, MessageType::NotK5000, PortStatus::Ok,
                "the Multi is not 103 bytes with a checksum that holds"};
    }
    const sysex::EncodeResult encoded = sysex::encodeOneMulti(options_.channel, number, multi);
    if (!encoded.ok) {
        return {SendOutcome::Refused, MessageType::NotK5000, PortStatus::Ok, encoded.message};
    }
    return sendFrame(encoded.frame, waitForReply, cancel);
}

SendResult K5000Session::sendMultiBank(std::span<const std::uint8_t> multis, bool waitForReply,
                                       const CancelToken* cancel) {
    if (multis.size() != kc1::kBankSize) {
        return {SendOutcome::Refused, MessageType::NotK5000, PortStatus::Ok,
                "a Multi bank is exactly 64 Multis of 103 bytes"};
    }
    for (std::size_t i = 0; i < multis.size(); i += kc1::kMultiSize) {
        const auto one = multis.subspan(i, kc1::kMultiSize);
        const auto checksum = kc1::computeChecksum(one);
        if (!checksum || *checksum != one.front()) {
            return {SendOutcome::Refused, MessageType::NotK5000, PortStatus::Ok,
                    "Multi " + std::to_string(i / kc1::kMultiSize + 1) +
                        " has a checksum that does not hold"};
        }
    }
    const sysex::EncodeResult encoded = sysex::encodeMultiBlock(options_.channel, multis);
    if (!encoded.ok) {
        return {SendOutcome::Refused, MessageType::NotK5000, PortStatus::Ok, encoded.message};
    }
    return sendFrame(encoded.frame, waitForReply, cancel);
}

std::optional<sysex::Identity> K5000Session::identify(const CancelToken* cancel) {
    return requestIdentity(cancel).identity;
}

IdentityReply K5000Session::requestIdentity(const CancelToken* cancel) {
    IdentityReply reply;
    if (options_.channel > 15) {
        reply.outcome = RequestOutcome::Refused;
        return reply;
    }
    Receiver receiver(transport_, clock_);
    (void)receiver.drain(options_.oneDump.maxFrameSize);
    if (cancel != nullptr && cancel->cancelled.load()) {
        reply.outcome = RequestOutcome::Cancelled;
        return reply;
    }
    const PortStatus sent = transport_.send(sysex::identityRequest(options_.channel));
    if (sent != PortStatus::Ok) {
        reply.outcome = RequestOutcome::PortError;
        reply.port = sent;
        return reply;
    }
    const WaitResult wait = receiver.collect(
        [](const Frame& f) { return sysex::parseIdentityReply(f) ? Verdict::Finish : Verdict::Ignore; },
        options_.oneDump, cancel);
    reply.outcome = fromWait(wait.outcome);
    reply.port = wait.port;
    if (reply.outcome == RequestOutcome::Received) {
        reply.identity = sysex::parseIdentityReply(wait.accepted.front());
    }
    return reply;
}

} // namespace k5000::device
