// Golden tests of the FAT12 disk-image reader and builder (stages E3a, E3b)
// against the private reference corpus.
//
// Until now the reader and the builder had met only synthetic images and
// images made by mtools / mkfs.fat in the unit tests. The corpus holds real
// floppy images from K5000 users (FORMAT_NOTES.md: 15 files, all 1,474,560
// bytes). These tests read every one of them, check what is inside against
// the K5000 parsers and against an independent FAT implementation where one
// is installed, and rebuild every editable image to show that nothing is lost.
//
// The corpus is opened READ-ONLY and never committed (docs/OPEN_QUESTIONS.md
// Q2). Everything written goes to a TempDir. Without a configured corpus, or
// without any image in it, every test skips with an explanation.
//
// What is asserted is what must hold for any image the reader accepts. What
// is merely observed - how many images are clean, editable, fragmented, which
// formats they hold - is printed (run with -s, or see the ctest log) so that
// the numbers can be written into FORMAT_NOTES.md.

#include "TempDir.h"
#include "k5000/core/Sha256.h"
#include "k5000/fat12/Image.h"
#include "k5000/fat12/Writer.h"
#include "k5000/ka1/Parser.h"
#include "k5000/kaa/Bank.h"
#include "k5000/library/DiskImage.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace k5000;
using namespace k5000::library;
using k5000::test::readAll;
using k5000::test::TempDir;

namespace {

namespace fs = std::filesystem;

#ifndef K5000_REFERENCE_CORPUS_DIR
#define K5000_REFERENCE_CORPUS_DIR ""
#endif

std::string lowerExtension(const fs::path& path) {
    const auto utf8 = path.extension().u8string();
    std::string ext(utf8.begin(), utf8.end());
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return ext;
}

struct Corpus {
    fs::path root;
    std::string reason; ///< why the tests skip; empty when they run
    std::vector<fs::path> images;
    /// SHA-256 of every loose .KA1 / .KAA file, to recognise copies inside images.
    std::set<std::string> looseHashes;
};

const Corpus& corpus() {
    static const Corpus loaded = [] {
        Corpus c;
        c.root = K5000_REFERENCE_CORPUS_DIR;
        if (c.root.empty()) {
            c.reason = "K5000_REFERENCE_CORPUS is not set. Configure with "
                       "-DK5000_REFERENCE_CORPUS=<path to an extracted corpus directory> "
                       "to enable the golden tests.";
            return c;
        }
        std::error_code ec;
        if (!fs::is_directory(c.root, ec)) {
            c.reason = "K5000_REFERENCE_CORPUS does not point at a directory: " + c.root.string();
            return c;
        }
        for (auto it =
                 fs::recursive_directory_iterator(c.root, fs::directory_options::skip_permission_denied, ec);
             it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec || !it->is_regular_file(ec)) {
                continue;
            }
            const std::string ext = lowerExtension(it->path());
            if (ext == ".img" || ext == ".ima") {
                c.images.push_back(it->path());
            } else if (ext == ".ka1" || ext == ".kaa") {
                const auto bytes = readAll(it->path());
                c.looseHashes.insert(toHex(sha256(bytes)));
            }
        }
        std::sort(c.images.begin(), c.images.end());
        if (c.images.empty()) {
            c.reason = "No .IMG files found under " + c.root.string() + ".";
        }
        return c;
    }();
    return loaded;
}

struct Stamp {
    std::uintmax_t size = 0;
    fs::file_time_type time{};
    friend bool operator==(const Stamp&, const Stamp&) = default;
};

Stamp stamp(const fs::path& path) {
    return {fs::file_size(path), fs::last_write_time(path)};
}

bool haveTool(const char* tool) {
#if defined(_WIN32)
    (void)tool;
    return false;
#else
    return std::system((std::string("command -v ") + tool + " >/dev/null 2>&1").c_str()) == 0;
#endif
}

std::string quoted(const fs::path& path) {
    return "'" + path.string() + "'";
}

} // namespace

TEST_CASE("image corpus: every image is read with the standard layout, never past its bytes",
          "[golden][image]") {
    const Corpus& c = corpus();
    if (!c.reason.empty()) {
        SKIP(c.reason);
    }
    std::map<std::string, int> states;
    std::size_t files = 0;
    std::size_t fragmented = 0;
    std::size_t subdirectories = 0;
    std::ostringstream report;
    for (const fs::path& path : c.images) {
        INFO(path.filename().string());
        const OpenedImage opened = openImage(path);
        CHECK(opened.bytes.size() == fat12::kImageSize);
        CHECK(opened.usable);
        if (!opened.usable) {
            report << "  NOT READ " << path.filename().string() << ": " << opened.message << '\n';
            continue;
        }
        const fat12::Image& image = opened.image;
        ++states[std::string(toString(image.validationState))];
        report << "  " << path.filename().string() << ": " << toString(image.validationState) << ", "
               << image.files.size() << " entries, " << image.freeBytes() << " bytes free, label \""
               << image.volumeLabel << "\"" << (image.fatCopiesMatch ? "" : ", FAT copies differ") << '\n';
        for (const Diagnostic& d : image.diagnostics) {
            report << "      " << d.message() << '\n';
        }
        for (const fat12::FileEntry& file : image.files) {
            ++files;
            fragmented += file.fragmented ? 1 : 0;
            subdirectories += file.directory ? 1 : 0;
            for (const Diagnostic& d : file.diagnostics) {
                report << "      " << file.path << ": " << d.message() << '\n';
            }
            // What the reader promises for every file it calls extractable.
            if (file.extractable()) {
                const auto data = fat12::readFile(opened.bytes, file);
                REQUIRE(data.has_value());
                CHECK(data->size() == file.size);
                CHECK(file.clusters.size() == (file.size + fat12::kClusterSize - 1) / fat12::kClusterSize);
            }
        }
    }
    std::ostringstream summary;
    summary << c.images.size() << " images, " << files << " entries (" << subdirectories << " directories, "
            << fragmented << " fragmented files). States:";
    for (const auto& [state, count] : states) {
        summary << ' ' << state << '=' << count;
    }
    WARN(summary.str() + "\n" + report.str());
}

TEST_CASE("image corpus: K5000 files inside images parse like loose ones", "[golden][image]") {
    const Corpus& c = corpus();
    if (!c.reason.empty()) {
        SKIP(c.reason);
    }
    std::map<std::string, int> byType;
    std::size_t knownCopies = 0;
    std::size_t banks = 0;
    std::size_t bankSlotsChecked = 0;
    std::ostringstream problems;
    for (const fs::path& path : c.images) {
        const OpenedImage opened = openImage(path);
        if (!opened.usable) {
            continue;
        }
        for (const fat12::FileEntry& file : opened.image.files) {
            if (!file.extractable()) {
                continue;
            }
            const auto data = *fat12::readFile(opened.bytes, file);
            const std::string ext = lowerExtension(file.name);
            ++byType[ext.empty() ? "(none)" : ext];
            if (c.looseHashes.count(toHex(sha256(data))) != 0) {
                ++knownCopies;
            }
            INFO(path.filename().string() + " / " + file.path);
            if (ext == ".kaa") {
                // A bank inside an image is the same 134,660-byte format.
                CHECK(data.size() == kaa::kFileSize);
                const kaa::BankResult bank = kaa::parseBank(data);
                CHECK(bank.usable);
                if (!bank.usable) {
                    problems << "  " << path.filename().string() << " / " << file.path
                             << ": bank not readable\n";
                    continue;
                }
                ++banks;
                const kaa::ExtractionResult slots = kaa::extractAll(bank.bank, data);
                CHECK(slots.failedSlots.empty());
                CHECK_FALSE(slots.baseAddressSuspect);
                bankSlotsChecked += slots.patches.size();
            } else if (ext == ".ka1") {
                const ka1::ParseResult single = ka1::parse(data);
                if (!single.structureKnown || single.state() != ValidationState::Valid) {
                    problems << "  " << path.filename().string() << " / " << file.path << ": "
                             << toString(single.state()) << '\n';
                }
            }
        }
    }
    std::ostringstream summary;
    summary << "Files by type inside images:";
    for (const auto& [ext, count] : byType) {
        summary << ' ' << ext << '=' << count;
    }
    summary << ". " << knownCopies << " are byte-identical to a loose corpus file. " << banks << " banks, "
            << bankSlotsChecked << " occupied slots extracted.";
    WARN(summary.str() + (problems.str().empty() ? "" : "\nNot clean:\n" + problems.str()));
}

TEST_CASE("image corpus: an independent FAT implementation reads the same bytes", "[golden][image]") {
    const Corpus& c = corpus();
    if (!c.reason.empty()) {
        SKIP(c.reason);
    }
    if (!haveTool("mcopy") || !haveTool("mdir")) {
        SKIP("mtools is not installed - the independent cross-check did not run");
    }
    TempDir dir;
    std::size_t compared = 0;
    for (const fs::path& path : c.images) {
        const OpenedImage opened = openImage(path);
        if (!opened.usable) {
            continue;
        }
        INFO(path.filename().string());
        // mtools reads a copy, so not even an access time on the original can change.
        const fs::path copy = dir.path() / "copy.img";
        fs::remove(copy);
        fs::copy_file(path, copy);
        for (const fat12::FileEntry& file : opened.image.files) {
            if (!file.extractable()) {
                continue;
            }
            const fs::path out = dir.path() / "out.bin";
            fs::remove(out);
            const std::string command =
                "mcopy -n -i " + quoted(copy) + " '::" + file.path + "' " + quoted(out) + " >/dev/null 2>&1";
            INFO(file.path);
            REQUIRE(std::system(command.c_str()) == 0);
            CHECK(readAll(out) == *fat12::readFile(opened.bytes, file));
            ++compared;
        }
        // Free space as mtools counts it.
        const fs::path listing = dir.path() / "mdir.txt";
        REQUIRE(std::system(("mdir " + std::string("-i ") + quoted(copy) + " :: > " + quoted(listing) +
                             " 2>/dev/null")
                                .c_str()) == 0);
        std::ifstream in(listing);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const auto at = text.find("bytes free");
        if (at != std::string::npos) {
            std::string digits;
            for (std::size_t p = text.rfind('\n', at) + 1; p < at; ++p) {
                if (text[p] >= '0' && text[p] <= '9') {
                    digits.push_back(text[p]);
                }
            }
            CHECK(std::stoull(digits) == opened.image.freeBytes());
        }
    }
    WARN(std::to_string(compared) + " files compared byte for byte with mtools.");
}

TEST_CASE("image corpus: every editable image rebuilds without losing anything", "[golden][image][writer]") {
    const Corpus& c = corpus();
    if (!c.reason.empty()) {
        SKIP(c.reason);
    }
    const bool fsck = haveTool("fsck.fat");
    TempDir dir;
    std::size_t editable = 0;
    std::ostringstream notEditable;
    for (const fs::path& path : c.images) {
        const OpenedImage opened = openImage(path);
        if (!opened.usable) {
            continue;
        }
        INFO(path.filename().string());
        const EditStart start = startEditing(opened);
        if (!start.ok) {
            notEditable << "  " << path.filename().string() << ": " << start.message << '\n';
            continue;
        }
        ++editable;
        const std::vector<std::uint8_t>& rebuilt = start.edit.bytes;
        // The boot sector is kept verbatim.
        CHECK(std::equal(rebuilt.begin(), rebuilt.begin() + fat12::kSectorSize, opened.bytes.begin()));
        const fat12::ParseResult again = fat12::parse(rebuilt);
        REQUIRE(again.usable);
        CHECK(again.image.validationState == ValidationState::Valid);
        CHECK(again.image.volumeLabel == opened.image.volumeLabel);
        REQUIRE(again.image.files.size() == opened.image.files.size());
        for (std::size_t i = 0; i < opened.image.files.size(); ++i) {
            const fat12::FileEntry& before = opened.image.files[i];
            const fat12::FileEntry& after = again.image.files[i];
            INFO(before.path);
            CHECK(after.rawName == before.rawName);
            CHECK(after.attributes == before.attributes);
            CHECK(after.rawTime == before.rawTime);
            CHECK(after.rawDate == before.rawDate);
            CHECK(after.size == before.size);
            CHECK(fat12::readFile(rebuilt, after) == fat12::readFile(opened.bytes, before));
            // Entry bytes 12..19: case flags, creation and access times.
            CHECK(std::equal(rebuilt.begin() + static_cast<std::ptrdiff_t>(after.entryOffset + 12),
                             rebuilt.begin() + static_cast<std::ptrdiff_t>(after.entryOffset + 20),
                             opened.bytes.begin() + static_cast<std::ptrdiff_t>(before.entryOffset + 12)));
        }
        CHECK(again.image.freeBytes() == opened.image.freeBytes());
        if (fsck) {
            const fs::path out = dir.path() / "rebuilt.img";
            fs::remove(out);
            std::ofstream(out, std::ios::binary)
                .write(reinterpret_cast<const char*>(rebuilt.data()),
                       static_cast<std::streamsize>(rebuilt.size()));
            CHECK(std::system(("fsck.fat -n " + quoted(out) + " >/dev/null 2>&1").c_str()) == 0);
        }
    }
    WARN(std::to_string(editable) + " of " + std::to_string(c.images.size()) + " images are editable" +
         (fsck ? " (each rebuild checked by fsck.fat)" : " (fsck.fat not installed)") +
         (notEditable.str().empty() ? "" : ". Not editable:\n" + notEditable.str()));
}

TEST_CASE("image corpus: save as and extract all leave every source image untouched",
          "[golden][image][safety]") {
    const Corpus& c = corpus();
    if (!c.reason.empty()) {
        SKIP(c.reason);
    }
    std::map<fs::path, Stamp> before;
    for (const fs::path& path : c.images) {
        before[path] = stamp(path);
    }
    TempDir dir;
    std::size_t saved = 0;
    std::size_t index = 0;
    for (const fs::path& path : c.images) {
        const OpenedImage opened = openImage(path);
        if (!opened.usable) {
            continue;
        }
        INFO(path.filename().string());
        const fs::path folder = dir.path() / std::to_string(index++);
        fs::create_directory(folder);
        for (const ExportResult& result : extractAllImageFiles(opened, folder)) {
            if (result.ok()) {
                CHECK(fs::exists(result.target));
            }
        }
        const EditStart start = startEditing(opened);
        if (!start.ok) {
            continue;
        }
        const fs::path target = folder / "SAVED.IMG";
        const ExportResult result = saveImageAs(start.edit, target);
        REQUIRE(result.ok());
        ++saved;
        const OpenedImage reopened = openImage(target);
        REQUIRE(reopened.usable);
        CHECK(reopened.image.validationState == ValidationState::Valid);
        REQUIRE(reopened.image.files.size() == opened.image.files.size());
        for (std::size_t i = 0; i < opened.image.files.size(); ++i) {
            CHECK(fat12::readFile(reopened.bytes, reopened.image.files[i]) ==
                  fat12::readFile(opened.bytes, opened.image.files[i]));
        }
        // Saving onto the source itself is refused.
        CHECK(saveImageAs(start.edit, path).outcome == ExportOutcome::TargetExists);
    }
    for (const fs::path& path : c.images) {
        INFO(path.filename().string());
        CHECK(stamp(path) == before[path]);
    }
    WARN(std::to_string(saved) +
         " editable images saved as new files and reopened; no source image changed.");
}
