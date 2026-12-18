// SysEx framing on a byte stream (stage E4): pieces, several messages per
// buffer, interleaved real-time bytes, interruptions and oversized messages.

#include "k5000/sysex/Frames.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <random>
#include <vector>

using namespace k5000::sysex;

namespace {

Frame frame(std::vector<std::uint8_t> body) {
    Frame f{kStart};
    f.insert(f.end(), body.begin(), body.end());
    f.push_back(kEnd);
    return f;
}

std::vector<Frame> drainAll(FrameAssembler& a) {
    std::vector<Frame> out;
    while (a.hasFrame()) {
        out.push_back(a.takeFrame());
    }
    return out;
}

} // namespace

TEST_CASE("frames arriving byte by byte are assembled whole", "[sysex][frames]") {
    const Frame one = frame({0x40, 0x00, 0x20, 0x00, 0x0A, 0x01, 0x02, 0x03});
    FrameAssembler a(64);
    for (const std::uint8_t b : one) {
        CHECK_FALSE(a.hasFrame());
        a.feed(std::span<const std::uint8_t>(&b, 1));
    }
    REQUIRE(a.hasFrame());
    CHECK(a.takeFrame() == one);
    CHECK_FALSE(a.inFrame());
    CHECK(a.takeReports().empty());
}

TEST_CASE("several frames in one buffer come out in order", "[sysex][frames]") {
    const Frame f1 = frame({0x01});
    const Frame f2 = frame({0x02, 0x03});
    const Frame f3 = frame({});
    std::vector<std::uint8_t> stream;
    for (const Frame* f : {&f1, &f2, &f3}) {
        stream.insert(stream.end(), f->begin(), f->end());
    }
    FrameAssembler a(64);
    a.feed(stream);
    CHECK(drainAll(a) == std::vector<Frame>{f1, f2, f3});
}

TEST_CASE("every split of a stream gives the same frames", "[sysex][frames]") {
    std::vector<std::uint8_t> stream;
    std::vector<Frame> expected;
    for (int i = 0; i < 5; ++i) {
        Frame f =
            frame(std::vector<std::uint8_t>(static_cast<std::size_t>(i * 7), static_cast<std::uint8_t>(i)));
        stream.insert(stream.end(), f.begin(), f.end());
        expected.push_back(f);
    }
    std::mt19937 rng(5000);
    for (int round = 0; round < 200; ++round) {
        FrameAssembler a(256);
        std::size_t i = 0;
        while (i < stream.size()) {
            const std::size_t n = std::uniform_int_distribution<std::size_t>(1, 9)(rng);
            const std::size_t end = std::min(stream.size(), i + n);
            a.feed(std::span<const std::uint8_t>(stream.data() + i, end - i));
            i = end;
        }
        REQUIRE(drainAll(a) == expected);
    }
}

TEST_CASE("real-time bytes inside a frame are skipped, not adopted", "[sysex][frames]") {
    FrameAssembler a(64);
    a.feed(std::vector<std::uint8_t>{0xF0, 0x40, 0xF8, 0x01, 0xFE, 0xF7});
    REQUIRE(a.hasFrame());
    CHECK(a.takeFrame() == frame({0x40, 0x01}));
    CHECK(a.takeReports().empty());
}

TEST_CASE("a frame cut short by a status byte is dropped and reported", "[sysex][frames]") {
    FrameAssembler a(64);
    a.feed(std::vector<std::uint8_t>{0xF0, 0x40, 0x01, 0x90, 0x3C, 0x7F}); // a note-on interrupts
    CHECK_FALSE(a.hasFrame());
    auto reports = a.takeReports();
    REQUIRE(reports.size() == 2);
    CHECK(reports[0].problem == StreamProblem::Interrupted);
    CHECK(reports[1].problem == StreamProblem::StrayData);

    // A new 0xF0 inside a frame also ends the old one.
    a.feed(std::vector<std::uint8_t>{0xF0, 0x01, 0xF0, 0x02, 0xF7});
    CHECK(drainAll(a) == std::vector<Frame>{frame({0x02})});
    reports = a.takeReports();
    REQUIRE(reports.size() == 1);
    CHECK(reports[0].problem == StreamProblem::Interrupted);
    CHECK(reports[0].bytes == 2);
}

TEST_CASE("an oversized frame is dropped whole, and the next one survives", "[sysex][frames]") {
    FrameAssembler a(8);
    std::vector<std::uint8_t> stream{0xF0};
    stream.insert(stream.end(), 20, 0x11);
    stream.push_back(0xF7);
    const Frame small = frame({0x22, 0x33});
    stream.insert(stream.end(), small.begin(), small.end());
    a.feed(stream);
    CHECK(drainAll(a) == std::vector<Frame>{small});
    const auto reports = a.takeReports();
    REQUIRE(reports.size() == 1);
    CHECK(reports[0].problem == StreamProblem::Overflow);
    CHECK(reports[0].bytes == 22);

    // Exactly at the limit is accepted.
    FrameAssembler exact(4);
    exact.feed(std::vector<std::uint8_t>{0xF0, 0x01, 0x02, 0xF7});
    CHECK(exact.hasFrame());
}

TEST_CASE("a file split reports an unfinished last frame", "[sysex][frames]") {
    const auto result = splitFrames(std::vector<std::uint8_t>{0xF0, 0x01, 0xF7, 0xF0, 0x02, 0x03}, 64);
    CHECK(result.frames == std::vector<Frame>{frame({0x01})});
    CHECK(result.endsInsideFrame);
    REQUIRE(result.reports.size() == 1);
    CHECK(result.reports[0].problem == StreamProblem::Interrupted);

    const auto empty = splitFrames({}, 64);
    CHECK(empty.frames.empty());
    CHECK_FALSE(empty.endsInsideFrame);
}
