// The transport contract, the fake transport and bounded waiting (stage E4).
// No real MIDI port is involved anywhere.

#include "k5000/device/FakeTransport.h"
#include "k5000/device/Receiver.h"

#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <memory>
#include <vector>

using namespace k5000;
using namespace k5000::device;

namespace {

sysex::Frame frame(std::vector<std::uint8_t> body) {
    sysex::Frame f{sysex::kStart};
    f.insert(f.end(), body.begin(), body.end());
    f.push_back(sysex::kEnd);
    return f;
}

/// Accept frames whose first data byte is `tag`; finish on `last`.
std::function<Verdict(const sysex::Frame&)> tagged(std::uint8_t tag, std::size_t last) {
    auto count = std::make_shared<std::size_t>(0);
    return [tag, last, count](const sysex::Frame& f) {
        if (f.size() < 3 || f[1] != tag) {
            return Verdict::Ignore;
        }
        return ++*count == last ? Verdict::Finish : Verdict::Accept;
    };
}

} // namespace

TEST_CASE("a reply that arrives in pieces is collected", "[device][transport]") {
    FakeClock clock;
    FakeTransport port(clock);
    const auto reply = frame({0x40, 0x01, 0x02, 0x03, 0x04, 0x05});
    port.deliverInPieces(100, reply, 3, 10);

    Receiver receiver(port, clock);
    const WaitResult r = receiver.collect(tagged(0x40, 1), WaitOptions{});
    REQUIRE(r.finished());
    REQUIRE(r.accepted.size() == 1);
    CHECK(r.accepted[0] == reply);
    CHECK(r.elapsedMs >= 120);
    CHECK(r.bytesReceived == reply.size());
}

TEST_CASE("unrelated messages are kept apart, not adopted", "[device][transport]") {
    FakeClock clock;
    FakeTransport port(clock);
    std::vector<std::uint8_t> burst;
    for (const auto& f :
         {frame({0x41, 0x00}), frame({0x40, 0x01}), frame({0x7E, 0x00}), frame({0x40, 0x02})}) {
        burst.insert(burst.end(), f.begin(), f.end());
    }
    port.deliverAt(0, burst);
    Receiver receiver(port, clock);
    const WaitResult r = receiver.collect(tagged(0x40, 2), WaitOptions{});
    REQUIRE(r.finished());
    CHECK(r.accepted.size() == 2);
    CHECK(r.ignored.size() == 2);
}

TEST_CASE("waiting is bounded by the overall and the idle timeout", "[device][transport]") {
    FakeClock clock;
    FakeTransport port(clock);
    Receiver receiver(port, clock);

    WaitOptions options;
    options.timeoutMs = 500;
    options.idleTimeoutMs = 10000;
    WaitResult r = receiver.collect(tagged(0x40, 1), options);
    CHECK(r.outcome == WaitOutcome::Timeout);
    CHECK(r.elapsedMs >= 500);
    CHECK(r.elapsedMs < 520);

    // A trickle of bytes keeps a wait alive until the overall limit, but a
    // pause longer than the idle timeout ends it.
    port.deliverAt(clock.nowMs() + 10, {0xF0, 0x40});
    port.deliverAt(clock.nowMs() + 400, {0x01, 0xF7});
    options.timeoutMs = 5000;
    options.idleTimeoutMs = 200;
    r = receiver.collect(tagged(0x40, 1), options);
    CHECK(r.outcome == WaitOutcome::Timeout);
    REQUIRE(r.streamProblems.size() == 1);
    CHECK(r.streamProblems[0].problem == sysex::StreamProblem::Interrupted);
}

TEST_CASE("Active Sensing does not keep an idle wait alive", "[device][transport]") {
    // Observed on a K5000S (2026-12-30): FE every 270 ms while idle.
    FakeClock clock;
    FakeTransport port(clock);
    Receiver receiver(port, clock);
    for (std::uint64_t t = 50; t < 3000; t += 270) {
        port.deliverAt(clock.nowMs() + t, {0xFE});
    }
    WaitOptions options;
    options.timeoutMs = 5000;
    options.idleTimeoutMs = 600;
    const WaitResult r = receiver.collect(tagged(0x40, 1), options);
    CHECK(r.outcome == WaitOutcome::Timeout);
    CHECK(r.elapsedMs >= 600);
    CHECK(r.elapsedMs < 700);
}

TEST_CASE("a late reply after a timeout is stale and is drained before the next request",
          "[device][transport]") {
    FakeClock clock;
    FakeTransport port(clock);
    Receiver receiver(port, clock);
    port.deliverAt(3000, frame({0x40, 0x01})); // arrives after the wait gave up
    WaitOptions options;
    options.timeoutMs = 1000;
    CHECK(receiver.collect(tagged(0x40, 1), options).outcome == WaitOutcome::Timeout);

    clock.advance(5000);
    const auto stale = receiver.drain();
    REQUIRE(stale.size() == 1);
    // The next wait does not see it.
    CHECK(receiver.collect(tagged(0x40, 1), options).outcome == WaitOutcome::Timeout);
}

TEST_CASE("cancel stops a wait at its next poll", "[device][transport]") {
    FakeClock clock;
    FakeTransport port(clock);
    Receiver receiver(port, clock);
    CancelToken cancel;
    std::size_t calls = 0;
    port.deliverAt(0, frame({0x40, 0x01}));
    port.deliverAt(50, frame({0x40, 0x02}));
    const WaitResult r = receiver.collect(tagged(0x40, 10), WaitOptions{}, &cancel, [&](const Progress& p) {
        ++calls;
        CHECK(p.bytesReceived > 0);
        cancel.cancelled = true; // takes effect at the next poll
    });
    CHECK(r.outcome == WaitOutcome::Cancelled);
    CHECK(r.accepted.size() == 1);
    CHECK(calls == 1);
}

TEST_CASE("port failures end a wait and are reported", "[device][transport]") {
    FakeClock clock;
    FakeTransport port(clock);
    Receiver receiver(port, clock);
    port.failPollsFrom(100, PortStatus::Disconnected);
    const WaitResult r = receiver.collect(tagged(0x40, 1), WaitOptions{});
    CHECK(r.outcome == WaitOutcome::PortError);
    CHECK(r.port == PortStatus::Disconnected);

    port.failSends(PortStatus::NotOpen);
    CHECK(port.send(std::vector<std::uint8_t>{0xF0, 0xF7}) == PortStatus::NotOpen);
    CHECK(port.sent().empty());
}

TEST_CASE("a flood of messages hits the frame limit", "[device][transport]") {
    FakeClock clock;
    FakeTransport port(clock);
    std::vector<std::uint8_t> flood;
    for (int i = 0; i < 50; ++i) {
        const auto f = frame({0x41});
        flood.insert(flood.end(), f.begin(), f.end());
    }
    port.deliverAt(0, flood);
    Receiver receiver(port, clock);
    WaitOptions options;
    options.maxFrames = 20;
    const WaitResult r = receiver.collect(tagged(0x40, 1), options);
    CHECK(r.outcome == WaitOutcome::TooManyFrames);
    CHECK(r.ignored.size() == 20);
}

TEST_CASE("a responder scripts replies to what was sent", "[device][transport]") {
    FakeClock clock;
    FakeTransport port(clock);
    port.setResponder([&port](const std::vector<std::uint8_t>& sent, std::uint64_t now) {
        if (sent.size() > 2 && sent[1] == 0x40) {
            port.deliverAt(now + 30, frame({0x40, 0x55}));
        }
    });
    Receiver receiver(port, clock);
    CHECK(port.send(frame({0x40, 0x00})) == PortStatus::Ok);
    const WaitResult r = receiver.collect(tagged(0x40, 1), WaitOptions{});
    REQUIRE(r.finished());
    CHECK(r.accepted[0] == frame({0x40, 0x55}));
    CHECK(port.sent().size() == 1);
    CHECK(port.undelivered() == 0);
}

TEST_CASE("a very large valid message within the limit is delivered intact", "[device][transport]") {
    FakeClock clock;
    FakeTransport port(clock);
    std::vector<std::uint8_t> body(150000, 0x15);
    body[0] = 0x40;
    const auto big = frame(body);
    port.deliverInPieces(0, big, 4096, 1);
    Receiver receiver(port, clock);
    WaitOptions options;
    options.timeoutMs = 60000;
    const WaitResult r = receiver.collect(tagged(0x40, 1), options);
    REQUIRE(r.finished());
    CHECK(r.accepted[0] == big);
}
