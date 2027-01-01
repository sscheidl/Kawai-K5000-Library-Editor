// The K5000 dump protocol against a simulated instrument on the fake transport
// (stage E4). No real MIDI port is involved.

#include "Fixtures.h"

#include "k5000/device/FakeTransport.h"
#include "k5000/device/K5000Session.h"

#include <catch2/catch_test_macros.hpp>

#include <map>
#include <string>
#include <vector>

using namespace k5000;
using namespace k5000::device;
using sysex::SingleBank;
using test::makeSingle;

namespace {

const test::SourceSpec add{true, 0};
const test::SourceSpec pcm{false, 400};

/// A scripted K5000: answers requests from its memory after `latencyMs`,
/// in pieces of `pieceSize` bytes, on its own unit channel.
struct FakeK5000 {
    FakeClock clock;
    FakeTransport port{clock};
    std::uint8_t channel = 0;
    std::uint32_t latencyMs = 40;
    std::size_t pieceSize = 64;
    std::map<std::pair<SingleBank, int>, std::vector<std::uint8_t>> singles;
    bool repliesToWrites = false;
    std::uint8_t writeReplyCode = 0x40;
    bool me1 = true;
    std::vector<sysex::Frame> received;

    FakeK5000() {
        port.setResponder(
            [this](const std::vector<std::uint8_t>& sent, std::uint64_t now) { respond(sent, now); });
    }

    void reply(std::uint64_t now, const sysex::Frame& frame) {
        port.deliverInPieces(now + latencyMs, frame, pieceSize, 1);
    }

    void respond(const sysex::Frame& f, std::uint64_t now) {
        received.push_back(f);
        const sysex::Classified c = sysex::classify(f);
        if (sysex::parseIdentityReply(f) || (f.size() == 6 && f[1] == 0x7E)) {
            reply(now, {0xF0, 0x7E, channel, 0x06, 0x02, 0x40, 0x00, 0x00, 0x0A, 0x02, 0x01, 0x00, 0x00,
                        static_cast<std::uint8_t>(me1 ? 1 : 0), 0xF7});
            return;
        }
        if (c.channel != channel) {
            return; // another unit: the instrument stays silent
        }
        switch (c.type) {
        case sysex::MessageType::OneSingleRequest: {
            const auto bank = *sysex::singleBankFromByte(f[7]);
            const auto it = singles.find({bank, f[8]});
            if (it != singles.end()) {
                reply(now, sysex::encodeOneSingle(channel, bank, f[8], it->second).frame);
            }
            break; // an empty slot gets no reply
        }
        case sysex::MessageType::SingleBlockRequest: {
            const auto bank = *sysex::singleBankFromByte(f[7]);
            std::vector<sysex::BlockEntry> entries;
            for (const auto& [key, patch] : singles) {
                if (key.first == bank) {
                    entries.push_back({key.second, patch});
                }
            }
            if (!entries.empty()) {
                reply(now, sysex::encodeSingleBlock(channel, bank, entries).frame);
            }
            break;
        }
        case sysex::MessageType::OneSingleDump:
        case sysex::MessageType::SingleBlockDump:
            if (repliesToWrites) {
                reply(now, {0xF0, 0x40, channel, writeReplyCode, 0x00, 0x0A, 0xF7});
            }
            break;
        default:
            break;
        }
    }
};

} // namespace

TEST_CASE("a Single is requested and its reply decoded", "[device][k5000]") {
    FakeK5000 k;
    const auto patch = makeSingle("Lead", {add, pcm});
    k.singles[{SingleBank::A, 9}] = patch;
    K5000Session session(k.port, k.clock);
    const SinglesReply r = session.requestSingle(SingleBank::A, 9);
    REQUIRE(r.outcome == RequestOutcome::Received);
    REQUIRE(r.decoded.singles.size() == 1);
    CHECK(r.decoded.singles[0].slot == 9);
    CHECK(r.decoded.singles[0].single.rawPayload == patch);
    CHECK(k.received.front() == sysex::oneSingleRequest(0, SingleBank::A, 9));
}

TEST_CASE("an empty slot, another unit channel and a slow instrument all read as no reply",
          "[device][k5000]") {
    FakeK5000 k;
    k.singles[{SingleBank::A, 0}] = makeSingle("X", {pcm});
    K5000Session session(k.port, k.clock);
    CHECK(session.requestSingle(SingleBank::A, 1).outcome == RequestOutcome::NoReply);

    K5000Session otherChannel(k.port, k.clock, SessionOptions{5});
    CHECK(otherChannel.requestSingle(SingleBank::A, 0).outcome == RequestOutcome::NoReply);

    k.latencyMs = 5000; // later than the 2 s timeout
    const SinglesReply late = session.requestSingle(SingleBank::A, 0);
    CHECK(late.outcome == RequestOutcome::NoReply);
    // The late reply arrives eventually; the next request discards it as stale
    // instead of taking it for its own answer.
    k.clock.advance(10000);
    k.latencyMs = 40;
    k.singles[{SingleBank::A, 0}] = makeSingle("Y", {pcm});
    const SinglesReply next = session.requestSingle(SingleBank::A, 0);
    REQUIRE(next.outcome == RequestOutcome::Received);
    CHECK(next.staleDiscarded == 1);
    CHECK(next.decoded.singles[0].single.trimmedName() == "Y");
}

TEST_CASE("a reply for another slot or bank is not adopted", "[device][k5000]") {
    FakeK5000 k;
    K5000Session session(k.port, k.clock);
    // A dump for D010 arrives while A010 is awaited.
    k.port.setResponder([&k](const std::vector<std::uint8_t>&, std::uint64_t now) {
        k.reply(now, sysex::encodeOneSingle(0, SingleBank::D, 9, makeSingle("Wrong", {pcm})).frame);
    });
    const SinglesReply r = session.requestSingle(SingleBank::A, 9);
    CHECK(r.outcome == RequestOutcome::NoReply);
    CHECK(r.ignored == 1);
}

TEST_CASE("a large bank dump arrives in pieces, with progress, and can be cancelled", "[device][k5000]") {
    FakeK5000 k;
    std::size_t total = 0;
    for (int slot = 0; slot < 20; ++slot) {
        auto patch = makeSingle("S" + std::to_string(slot), {add, add, add, add, pcm});
        total += patch.size();
        k.singles[{SingleBank::E, slot}] = std::move(patch);
    }
    REQUIRE(total > 60000);
    k.pieceSize = 512;
    K5000Session session(k.port, k.clock);
    std::size_t progressCalls = 0;
    const SinglesReply r =
        session.requestSingleBank(SingleBank::E, nullptr, [&](const Progress&) { ++progressCalls; });
    REQUIRE(r.outcome == RequestOutcome::Received);
    CHECK(r.decoded.validationState == ValidationState::Valid);
    CHECK(r.decoded.singles.size() == 20);
    CHECK(progressCalls > 10); // reported while the bytes arrive, not once at the end

    CancelToken cancel;
    cancel.cancelled = true;
    CHECK(session.requestSingleBank(SingleBank::E, &cancel).outcome == RequestOutcome::Cancelled);
    CHECK(session.requestSingleBank(SingleBank::B).outcome == RequestOutcome::Refused);
}

TEST_CASE("a bank dump that stops half way is reported, nothing is kept", "[device][k5000]") {
    FakeK5000 k;
    K5000Session session(k.port, k.clock);
    k.port.setResponder([&k](const std::vector<std::uint8_t>&, std::uint64_t now) {
        const auto frame =
            sysex::encodeSingleBlock(0, SingleBank::A, {{0, makeSingle("Half", {add, add})}}).frame;
        k.port.deliverAt(now + 10, std::vector<std::uint8_t>(frame.begin(), frame.begin() + 500));
    });
    const SinglesReply r = session.requestSingleBank(SingleBank::A);
    CHECK(r.outcome == RequestOutcome::NoReply);
    CHECK(r.message.find("did not complete") != std::string::npos);
    CHECK(r.decoded.singles.empty());
}

TEST_CASE("sending a Single: port acceptance is not confirmation", "[device][k5000]") {
    FakeK5000 k;
    K5000Session session(k.port, k.clock);
    const auto patch = makeSingle("Send", {pcm});

    const SendResult blind = session.sendSingle(SingleBank::A, 3, patch, false);
    CHECK(blind.outcome == SendOutcome::Sent);
    CHECK(std::string(toString(blind.outcome)).find("did not confirm") != std::string::npos);

    const SendResult unanswered = session.sendSingle(SingleBank::A, 3, patch, true);
    CHECK(unanswered.outcome == SendOutcome::NoWriteReply);
    CHECK(unanswered.message == "the instrument did not answer in time");

    k.repliesToWrites = true;
    CHECK(session.sendSingle(SingleBank::A, 3, patch, true).outcome == SendOutcome::WriteComplete);
    k.writeReplyCode = 0x45;
    const SendResult noExpansion = session.sendSingle(SingleBank::E, 3, patch, true);
    CHECK(noExpansion.outcome == SendOutcome::WriteFailed);
    CHECK(noExpansion.reply == sysex::MessageType::NoExpansion);
    k.writeReplyCode = 0x44;
    CHECK(session.sendSingle(SingleBank::A, 3, patch, true).reply == sysex::MessageType::MemoryFull);
}

TEST_CASE("invalid data is refused before anything is sent", "[device][k5000]") {
    FakeK5000 k;
    K5000Session session(k.port, k.clock);
    auto bad = makeSingle("Bad", {pcm});
    bad[0] ^= 1;
    CHECK(session.sendSingle(SingleBank::A, 0, bad, false).outcome == SendOutcome::Refused);
    CHECK(session.sendSingle(SingleBank::B, 0, makeSingle("Rom", {pcm}), false).outcome ==
          SendOutcome::Refused);
    CHECK(session.sendSingleBank(SingleBank::A, {}, false).outcome == SendOutcome::Refused);
    CHECK(session.requestSingle(SingleBank::A, 128).outcome == RequestOutcome::Refused);
    K5000Session badChannel(k.port, k.clock, SessionOptions{16});
    CHECK(badChannel.requestSingle(SingleBank::A, 0).outcome == RequestOutcome::Refused);
    CHECK(badChannel.requestSingleBank(SingleBank::A).outcome == RequestOutcome::Refused);
    CHECK(badChannel.requestMultiBank().outcome == RequestOutcome::Refused);
    CHECK(badChannel.sendSingle(SingleBank::A, 0, makeSingle("C", {pcm}), false).outcome ==
          SendOutcome::Refused);
    CHECK_FALSE(badChannel.identify());
    CHECK(session.requestMulti(64).outcome == RequestOutcome::Refused);
    CHECK(k.received.empty());
}

TEST_CASE("port failures are reported as such", "[device][k5000]") {
    FakeK5000 k;
    K5000Session session(k.port, k.clock);
    k.port.failSends(PortStatus::NotOpen);
    const SinglesReply r = session.requestSingle(SingleBank::A, 0);
    CHECK(r.outcome == RequestOutcome::PortError);
    CHECK(r.port == PortStatus::NotOpen);
    CHECK(session.sendSingle(SingleBank::A, 0, makeSingle("P", {pcm}), false).outcome ==
          SendOutcome::PortError);

    FakeK5000 lost;
    lost.singles[{SingleBank::A, 0}] = makeSingle("P", {pcm});
    lost.port.failPollsFrom(10, PortStatus::Disconnected);
    K5000Session gone(lost.port, lost.clock);
    CHECK(gone.requestSingle(SingleBank::A, 0).outcome == RequestOutcome::PortError);
}

TEST_CASE("a Multi is sent only when its checksum holds", "[device][k5000]") {
    FakeClock clock;
    FakeTransport port(clock);
    K5000Session session(port, clock);
    std::vector<std::uint8_t> multi(kc1::kMultiSize, 0x01);
    multi[0] = *kc1::computeChecksum(multi);

    CHECK(session.sendMulti(3, multi, false).outcome == SendOutcome::Sent);
    REQUIRE(port.sent().size() == 1);
    CHECK(port.sent().back() == sysex::encodeOneMulti(0, 3, multi).frame);

    std::vector<std::uint8_t> bank;
    for (int i = 0; i < kc1::kMultisPerBank; ++i) {
        bank.insert(bank.end(), multi.begin(), multi.end());
    }
    CHECK(session.sendMultiBank(bank, false).outcome == SendOutcome::Sent);
    CHECK(port.sent().back() == sysex::encodeMultiBlock(0, bank).frame);
    CHECK(port.sent().back().size() == 6600);

    // Refused before anything goes out.
    const std::size_t sent = port.sent().size();
    CHECK(session.sendMulti(64, multi, false).outcome == SendOutcome::Refused);
    CHECK(session.sendMulti(-1, multi, false).outcome == SendOutcome::Refused);
    std::vector<std::uint8_t> wrong = multi;
    wrong[10] ^= 0x01;
    CHECK(session.sendMulti(3, wrong, false).outcome == SendOutcome::Refused);
    CHECK(session.sendMulti(3, std::span(multi).first(102), false).outcome == SendOutcome::Refused);
    std::vector<std::uint8_t> wrongBank = bank;
    wrongBank[7 * kc1::kMultiSize + 10] ^= 0x01;
    const SendResult refused = session.sendMultiBank(wrongBank, false);
    CHECK(refused.outcome == SendOutcome::Refused);
    CHECK(refused.message == "Multi 8 has a checksum that does not hold");
    CHECK(session.sendMultiBank(std::span(bank).first(6591), false).outcome == SendOutcome::Refused);
    CHECK(port.sent().size() == sent);
}

TEST_CASE("the identity reply tells the model and whether an ME-1 is fitted", "[device][k5000]") {
    FakeK5000 k;
    K5000Session session(k.port, k.clock);
    auto id = session.identify();
    REQUIRE(id);
    CHECK(id->model == sysex::Model::K5000S);
    CHECK(id->me1Installed);
    k.me1 = false;
    id = session.identify();
    REQUIRE(id);
    CHECK_FALSE(id->me1Installed);

    FakeClock clock;
    FakeTransport silent(clock);
    K5000Session nobody(silent, clock);
    CHECK_FALSE(nobody.identify());
    CHECK(nobody.requestIdentity().outcome == RequestOutcome::NoReply);

    // Why nobody answered is told apart.
    CancelToken stop;
    stop.cancelled = true;
    const std::size_t sentBefore = silent.sent().size();
    CHECK(nobody.requestIdentity(&stop).outcome == RequestOutcome::Cancelled);
    CHECK(silent.sent().size() == sentBefore); // nothing went out
    FakeK5000 closed;
    closed.port.failSends(PortStatus::NotOpen);
    K5000Session unsent(closed.port, closed.clock);
    const IdentityReply refused = unsent.requestIdentity();
    CHECK(refused.outcome == RequestOutcome::PortError);
    CHECK(refused.port == PortStatus::NotOpen);
    CHECK_FALSE(refused.identity);
}
