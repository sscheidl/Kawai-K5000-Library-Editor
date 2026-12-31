#pragma once

// The K5000 dump protocol over an abstract Transport (stage E4).
//
// What this does and does not promise:
//   * A request is answered by a dump or by nothing. No reply within the
//     timeout means "empty slot, wrong channel, or no instrument" - the
//     protocol cannot tell these apart, and neither does this class.
//   * Sending a dump puts it in the instrument's working memory (RAM). Port
//     acceptance is never reported as success from the instrument. A write
//     reply (0x40 complete, 0x41..0x45 errors) is waited for only when asked,
//     because whether the K5000 sends one is documented by one source only.
//   * There is no flash write, backup, reset or retry here. Making RAM
//     permanent is a separate, destructive step on the instrument that this
//     version does not offer.
//   * Replies from another unit channel, for another bank or slot, and
//     messages that had already arrived before a request are ignored and
//     counted. A late reply to an earlier request for the SAME bank and slot
//     that arrives during a new wait cannot be told apart from the answer and
//     is taken as it.
//   * A unit channel above 15 is refused before anything is sent.

#include "k5000/device/Receiver.h"
#include "k5000/sysex/K5000.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace k5000::device {

struct SessionOptions {
    std::uint8_t channel = 0; ///< unit channel, 0..15 (shown as 1..16); anything else is refused
    /// A Single arrives in one piece when it is complete (WinMM): 2854 bytes
    /// took 0.92 s on a K5000S, and a Single with six ADD sources is about twice
    /// that. The limits must cover the whole dump, not a gap between bytes.
    WaitOptions oneDump{8000, 4000, 5, 16 * 1024, 64};
    /// Measured on a K5000S over WinMM (2026-12-30): the first bytes of a bank
    /// dump arrive about 8 s after the request and then in 16 KiB pieces 5.2 s
    /// apart, because the driver hands over full buffers. A full bank takes
    /// about 45 s. The idle limit must cover such a gap.
    WaitOptions bankDump{150000, 15000, 5, 256 * 1024, 64};
    WaitOptions writeReply{5000, 5000, 5, 64, 64};
};

enum class RequestOutcome {
    Received, ///< a matching dump arrived (it may still carry damaged patches)
    NoReply,  ///< nothing matching within the timeout: empty slot, wrong channel or no instrument
    Cancelled,
    PortError,
    Refused ///< the request itself was not valid (bad slot, bank B, ...)
};

std::string_view toString(RequestOutcome outcome) noexcept;

struct SinglesReply {
    RequestOutcome outcome = RequestOutcome::NoReply;
    /// The dump exactly as it arrived, 0xF0 to 0xF7; empty unless Received.
    sysex::Frame frame;
    sysex::DecodedSingles decoded;
    std::size_t staleDiscarded = 0; ///< messages already waiting before the request
    std::size_t ignored = 0;        ///< other messages that arrived during the wait
    PortStatus port = PortStatus::Ok;
    std::string message;
};

struct MultisReply {
    RequestOutcome outcome = RequestOutcome::NoReply;
    /// The dump exactly as it arrived, 0xF0 to 0xF7; empty unless Received.
    sysex::Frame frame;
    sysex::DecodedMultis decoded;
    std::size_t staleDiscarded = 0;
    std::size_t ignored = 0;
    PortStatus port = PortStatus::Ok;
    std::string message;
};

/// What became of an identity request.
struct IdentityReply {
    RequestOutcome outcome = RequestOutcome::NoReply;
    PortStatus port = PortStatus::Ok;
    std::optional<sysex::Identity> identity; ///< set exactly when Received
};

enum class SendOutcome {
    Sent,          ///< the port took it; nothing is known about the instrument
    WriteComplete, ///< the instrument replied 0x40
    WriteFailed,   ///< the instrument replied with an error code (see `reply`)
    NoWriteReply,  ///< a reply was waited for and none came: whether the instrument took the data is unknown
    PortError,
    Refused ///< nothing was sent: the data or the address is not valid
};

std::string_view toString(SendOutcome outcome) noexcept;

struct SendResult {
    SendOutcome outcome = SendOutcome::Refused;
    sysex::MessageType reply = sysex::MessageType::NotK5000;
    PortStatus port = PortStatus::Ok;
    std::string message;
};

class K5000Session {
public:
    K5000Session(Transport& transport, Clock& clock, SessionOptions options = {})
        : transport_(transport), clock_(clock), options_(options) {}

    [[nodiscard]] const SessionOptions& options() const noexcept { return options_; }

    SinglesReply requestSingle(sysex::SingleBank bank, int slot, const CancelToken* cancel = nullptr);
    SinglesReply requestSingleBank(sysex::SingleBank bank, const CancelToken* cancel = nullptr,
                                   const std::function<void(const Progress&)>& progress = {});
    MultisReply requestMulti(int number, const CancelToken* cancel = nullptr);
    MultisReply requestMultiBank(const CancelToken* cancel = nullptr);

    /// Send one Single to RAM. `waitForReply` waits for a write reply.
    SendResult sendSingle(sysex::SingleBank bank, int slot, std::span<const std::uint8_t> patch,
                          bool waitForReply, const CancelToken* cancel = nullptr);
    /// Send a whole Single bank to RAM.
    SendResult sendSingleBank(sysex::SingleBank bank, std::vector<sysex::BlockEntry> entries,
                              bool waitForReply, const CancelToken* cancel = nullptr);

    /// Send one Multi (exactly 103 bytes) to RAM, to Multi number 0..63.
    SendResult sendMulti(int number, std::span<const std::uint8_t> multi, bool waitForReply,
                         const CancelToken* cancel = nullptr);
    /// Send all 64 Multis (64 x 103 bytes, in order) to RAM.
    SendResult sendMultiBank(std::span<const std::uint8_t> multis, bool waitForReply,
                             const CancelToken* cancel = nullptr);

    /// Universal identity request; nullopt when nothing answered.
    /// Asks who is there and says why not, when nobody answered.
    IdentityReply requestIdentity(const CancelToken* cancel = nullptr);
    /// The identity alone; empty for every kind of failure.
    std::optional<sysex::Identity> identify(const CancelToken* cancel = nullptr);

private:
    SendResult sendFrame(const sysex::Frame& frame, bool waitForReply, const CancelToken* cancel);

    Transport& transport_;
    Clock& clock_;
    SessionOptions options_;
};

} // namespace k5000::device
