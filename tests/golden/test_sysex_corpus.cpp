// Golden probes and tests for SysEx files (stage E4) against the private
// reference corpus. The corpus has .SYX files of unknown origin; these tests
// first report what they contain - message counts, sizes and header bytes -
// so the codec's rules are checked against real files rather than only
// against the documentation they were taken from.
//
// The corpus is opened READ-ONLY and never committed (docs/OPEN_QUESTIONS.md
// Q2). Without a configured corpus every test skips.

#include "k5000/sysex/Frames.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace k5000;

namespace {

namespace fs = std::filesystem;

#ifndef K5000_REFERENCE_CORPUS_DIR
#define K5000_REFERENCE_CORPUS_DIR ""
#endif

struct SyxFile {
    fs::path path;
    std::vector<std::uint8_t> bytes;
};

struct SyxCorpus {
    bool configured = false;
    std::string reason;
    std::vector<SyxFile> files;
    std::vector<std::string> unreadable;
};

const SyxCorpus& syxCorpus() {
    static const SyxCorpus loaded = [] {
        SyxCorpus c;
        const std::string root = K5000_REFERENCE_CORPUS_DIR;
        if (root.empty()) {
            c.reason = "K5000_REFERENCE_CORPUS is not set. Configure with "
                       "-DK5000_REFERENCE_CORPUS=<path to an extracted corpus directory> "
                       "to enable the golden tests.";
            return c;
        }
        std::error_code ec;
        for (auto it =
                 fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
             it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec || !it->is_regular_file(ec)) {
                continue;
            }
            std::string ext = it->path().extension().string();
            for (char& ch : ext) {
                ch = static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch - 'A' + 'a' : ch);
            }
            if (ext != ".syx") {
                continue;
            }
            std::ifstream stream(it->path(), std::ios::binary);
            if (!stream) {
                c.unreadable.push_back(it->path().string());
                continue;
            }
            SyxFile file{it->path(), {}};
            file.bytes.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
            c.files.push_back(std::move(file));
        }
        if (c.files.empty()) {
            c.reason = "No .SYX files found under " + root;
            return c;
        }
        c.configured = true;
        return c;
    }();
    return loaded;
}

#define REQUIRE_SYX_CORPUS()                                                                                 \
    do {                                                                                                     \
        if (!syxCorpus().configured) {                                                                       \
            SKIP(syxCorpus().reason);                                                                        \
        }                                                                                                    \
    } while (false)

std::string hex(std::span<const std::uint8_t> bytes) {
    std::string out;
    char buffer[4];
    for (const std::uint8_t b : bytes) {
        std::snprintf(buffer, sizeof buffer, "%02X ", b);
        out += buffer;
    }
    if (!out.empty()) {
        out.pop_back();
    }
    return out;
}

} // namespace

TEST_CASE("sysex corpus: every file splits into whole messages", "[golden][sysex]") {
    REQUIRE_SYX_CORPUS();
    std::size_t messages = 0;
    std::size_t problems = 0;
    for (const SyxFile& file : syxCorpus().files) {
        const auto split = sysex::splitFrames(file.bytes, file.bytes.size() + 2);
        messages += split.frames.size();
        if (!split.reports.empty() || split.endsInsideFrame || split.frames.empty()) {
            ++problems;
            WARN(file.path.string() << ": " << split.frames.size() << " message(s), " << split.reports.size()
                                    << " stream problem(s)"
                                    << (split.endsInsideFrame ? ", ends inside a message" : ""));
        }
    }
    for (const std::string& path : syxCorpus().unreadable) {
        WARN("could not open " << path);
    }
    WARN("SYX files: " << syxCorpus().files.size() << "; messages: " << messages
                       << "; files with stream problems: " << problems);
    CHECK(syxCorpus().unreadable.empty());
}

TEST_CASE("sysex corpus: message headers and sizes", "[golden][sysex][probe]") {
    REQUIRE_SYX_CORPUS();
    // Reported, not asserted: the header patterns (first 8 bytes, with the
    // channel byte shown as is) and the size range seen for each. This is the
    // evidence the codec's header table is compared with in FORMAT_NOTES.
    struct Seen {
        std::size_t count = 0;
        std::size_t minSize = SIZE_MAX;
        std::size_t maxSize = 0;
    };
    std::map<std::string, Seen> patterns;
    for (const SyxFile& file : syxCorpus().files) {
        for (const auto& frame : sysex::splitFrames(file.bytes, file.bytes.size() + 2).frames) {
            const std::size_t n = frame.size() < 8 ? frame.size() : 8;
            Seen& seen = patterns[hex(std::span<const std::uint8_t>(frame.data(), n))];
            ++seen.count;
            seen.minSize = std::min(seen.minSize, frame.size());
            seen.maxSize = std::max(seen.maxSize, frame.size());
        }
    }
    std::ostringstream table;
    for (const auto& [header, seen] : patterns) {
        table << "\n  " << header << "  x" << seen.count << "  " << seen.minSize << ".." << seen.maxSize
              << " bytes";
    }
    WARN("header patterns (first 8 bytes), count, size range:" << table.str());
    CHECK_FALSE(patterns.empty());
}
