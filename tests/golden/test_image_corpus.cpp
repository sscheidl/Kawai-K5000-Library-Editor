// Golden tests of the FAT12 disk-image reader and builder (stages E3a, E3b)
// against the private reference corpus.
//
// The unit tests use synthetic images and images made by mtools / mkfs.fat.
// The corpus holds real
// floppy images from K5000 users (FORMAT_NOTES.md: 15 files, all 1,474,560
// bytes). These tests read every one of them, check the contents against the
// K5000 parsers and against independent FAT implementations (mtools,
// dosfstools' fsck.fat), and rebuild every editable image to show that
// nothing is lost.
//
// Safety: the corpus is opened READ-ONLY and never committed (Q2). No writer
// is ever pointed at a corpus path - even the "saving onto a source is
// refused" check runs on a copy - and external tools only ever see copies in
// a TempDir. The whole corpus directory (every file's path, size and SHA-256)
// is compared before and after.
//
// Independent tools: on the machine with the corpus, set
// K5000_REQUIRE_FAT_TOOLS=1 so that missing mtools or fsck.fat FAIL the run
// instead of quietly skipping the checks that need them. Several reader
// defects are caught only by those checks.
//
// What is asserted holds for any image the reader accepts. What is merely
// observed is printed as warnings (run with -s) for FORMAT_NOTES.md.

#include "TempDir.h"
#include "k5000/core/Sha256.h"
#include "k5000/fat12/Image.h"
#include "k5000/fat12/Writer.h"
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

std::string hashOf(const std::vector<std::uint8_t>& bytes) {
    return toHex(sha256(bytes));
}

std::string hashOf(const std::optional<std::vector<std::uint8_t>>& bytes) {
    return bytes ? hashOf(*bytes) : std::string("(not readable)");
}

/// path -> "size:sha256" for every file under the corpus root.
std::map<fs::path, std::string> fingerprint(const fs::path& root) {
    std::map<fs::path, std::string> files;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
         it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!ec && it->is_regular_file(ec)) {
            const auto bytes = readAll(it->path());
            files[it->path()] = std::to_string(bytes.size()) + ":" + hashOf(bytes);
        }
    }
    return files;
}

struct Corpus {
    fs::path root;
    std::string reason; ///< why the tests skip; empty when they run
    std::vector<fs::path> images;
    std::set<std::string> looseHashes; ///< SHA-256 of every loose .KA1 / .KAA
    std::map<fs::path, std::string> before;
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
        c.before = fingerprint(c.root);
        for (const auto& [path, print] : c.before) {
            const std::string ext = lowerExtension(path);
            if (ext == ".img" || ext == ".ima") {
                c.images.push_back(path);
            } else if (ext == ".ka1" || ext == ".kaa") {
                c.looseHashes.insert(print.substr(print.find(':') + 1));
            }
        }
        if (c.images.empty()) {
            c.reason = "No .IMG files found under " + c.root.string() + ".";
        }
        return c;
    }();
    return loaded;
}

// --- independent tools ------------------------------------------------------

bool requireTools() {
    const char* value = std::getenv("K5000_REQUIRE_FAT_TOOLS");
    return value != nullptr && std::string(value) == "1";
}

bool haveTool(const char* tool) {
#if defined(_WIN32)
    (void)tool;
    return false;
#else
    return std::system((std::string("command -v ") + tool + " >/dev/null 2>&1").c_str()) == 0;
#endif
}

/// Skip (or, with K5000_REQUIRE_FAT_TOOLS=1, fail) when a tool is missing.
/// Returns true when the tool can be used.
bool toolAvailable(const char* tool) {
    if (haveTool(tool)) {
        return true;
    }
#if defined(_WIN32)
    const std::string why = std::string(tool) + " is not used on Windows";
#else
    const std::string why = std::string(tool) + " is not installed";
#endif
    if (requireTools()) {
        FAIL(why + ", and K5000_REQUIRE_FAT_TOOLS=1 asks for it");
    }
    WARN(why + " - the checks that need it did not run");
    return false;
}

/// A shell word that the shell takes literally, whatever the text holds.
std::string shellQuote(const std::string& text) {
    std::string quoted = "'";
    for (const char c : text) {
        if (c == '\'') {
            quoted += "'\\''";
        } else {
            quoted.push_back(c);
        }
    }
    return quoted + "'";
}

/// Can this 8.3 path be named to mtools unambiguously? '?' stands for a byte
/// the reader could not display (and is an mtools wildcard).
bool nameableToMtools(const std::string& path) {
    return path.find('?') == std::string::npos && path.find('*') == std::string::npos &&
           path.find('[') == std::string::npos;
}

void writeFile(const fs::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream(path, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

struct FsckVerdict {
    int status = 0;
    std::string text;
};

/// What fsck.fat says about an image, always under the same file name so that
/// two verdicts can be compared as text.
FsckVerdict fsckVerdict(const std::vector<std::uint8_t>& image, const fs::path& dir) {
    const fs::path file = dir / "fsck.img";
    const fs::path log = dir / "fsck.txt";
    fs::remove(file);
    writeFile(file, image);
    FsckVerdict v;
    v.status = std::system(
        ("fsck.fat -n " + shellQuote(file.string()) + " > " + shellQuote(log.string()) + " 2>&1").c_str());
    const std::vector<std::uint8_t> text = readAll(log);
    v.text.assign(text.begin(), text.end());
    return v;
}

/// Compare every extractable, unambiguously named file of `image` (whose
/// bytes are in the file `copy`) with what mtools extracts. Returns the number
/// of files compared; mismatches are CHECK failures.
std::size_t compareWithMtools(const fs::path& copy, const fat12::Image& image,
                              const std::vector<std::uint8_t>& bytes, const fs::path& scratch,
                              std::size_t& skipped) {
    std::map<std::string, int> seen;
    for (const fat12::FileEntry& file : image.files) {
        ++seen[file.path];
    }
    std::size_t compared = 0;
    for (const fat12::FileEntry& file : image.files) {
        if (!file.extractable()) {
            continue;
        }
        if (!nameableToMtools(file.path) || seen[file.path] > 1) {
            ++skipped; // ambiguous to name; reported, not guessed
            continue;
        }
        const fs::path out = scratch / "mtools.out";
        fs::remove(out);
        const std::string command = "mcopy -n -i " + shellQuote(copy.string()) + " " +
                                    shellQuote("::" + file.path) + " " + shellQuote(out.string()) +
                                    " >/dev/null 2>&1";
        INFO(file.path);
        CHECK(std::system(command.c_str()) == 0);
        CHECK(hashOf(readAll(out)) == hashOf(fat12::readFile(bytes, file)));
        ++compared;
    }
    return compared;
}

/// The reasons modelFromImage gives for an image that is fine to leave
/// read-only. Anything else - in particular a build that does not read back -
/// is a defect.
bool documentedRefusal(const std::string& message) {
    for (const char* reason : {"has problems", "long file names", "subdirectories", "belongs to no file",
                               "marked bad", "valid 8.3 name", "boot sector", "cannot be read exactly"}) {
        if (message.find(reason) != std::string::npos) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("image corpus: every image is read with the standard layout", "[golden][image]") {
    const Corpus& c = corpus();
    if (!c.reason.empty()) {
        SKIP(c.reason);
    }
    std::map<std::string, int> states;
    std::size_t files = 0;
    std::size_t extractable = 0;
    std::size_t fragmented = 0;
    std::size_t directories = 0;
    std::size_t valid = 0;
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
        valid += image.validationState == ValidationState::Valid ? 1 : 0;
        report << "  " << path.filename().string() << ": " << toString(image.validationState) << ", "
               << image.files.size() << " entries, " << image.freeBytes() << " bytes free, label \""
               << image.volumeLabel << "\"" << (image.fatCopiesMatch ? "" : ", FAT copies differ") << '\n';
        for (const Diagnostic& d : image.diagnostics) {
            report << "      " << d.message() << '\n';
        }
        for (const fat12::FileEntry& file : image.files) {
            ++files;
            fragmented += file.fragmented ? 1 : 0;
            directories += file.directory ? 1 : 0;
            extractable += file.extractable() ? 1 : 0;
            for (const Diagnostic& d : file.diagnostics) {
                report << "      " << file.path << ": " << d.message() << '\n';
            }
            // An image the reader calls Valid has nothing it cannot read.
            if (image.validationState == ValidationState::Valid && !file.directory) {
                INFO(file.path);
                CHECK(file.extractable());
            }
        }
    }
    // A reader that refuses everything must not pass.
    CHECK(valid >= 1);
    CHECK(extractable >= 1);
    std::ostringstream summary;
    summary << c.images.size() << " images (" << valid << " Valid), " << files << " entries (" << directories
            << " directories, " << extractable << " extractable files, " << fragmented
            << " fragmented). States:";
    for (const auto& [state, count] : states) {
        summary << ' ' << state << '=' << count;
    }
    WARN(summary.str() + "\n" + report.str());
}

TEST_CASE("image corpus: K5000 banks inside images extract like loose ones", "[golden][image]") {
    const Corpus& c = corpus();
    if (!c.reason.empty()) {
        SKIP(c.reason);
    }
    std::map<std::string, int> byType;
    std::size_t knownCopies = 0;
    std::size_t banks = 0;
    std::size_t slots = 0;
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
            knownCopies += c.looseHashes.count(hashOf(data));
            if (ext != ".kaa") {
                continue;
            }
            INFO(path.filename().string() + " / " + file.path);
            // A bank inside an image is the same 134,660-byte format, and every
            // occupied slot checksums - which a misread cluster would break.
            CHECK(data.size() == kaa::kFileSize);
            const kaa::BankResult bank = kaa::parseBank(data);
            CHECK(bank.usable);
            if (!bank.usable) {
                continue;
            }
            ++banks;
            const kaa::ExtractionResult extracted = kaa::extractAll(bank.bank, data);
            CHECK(extracted.failedSlots.empty());
            CHECK_FALSE(extracted.baseAddressSuspect);
            slots += extracted.patches.size();
        }
    }
    std::ostringstream summary;
    summary << "Files by type inside images:";
    for (const auto& [ext, count] : byType) {
        summary << ' ' << ext << '=' << count;
    }
    summary << ". " << knownCopies << " are byte-identical to a loose corpus file. " << banks << " banks, "
            << slots << " occupied slots extracted.";
    WARN(summary.str());
}

TEST_CASE("image corpus: mtools and fsck.fat agree with the reader", "[golden][image]") {
    const Corpus& c = corpus();
    if (!c.reason.empty()) {
        SKIP(c.reason);
    }
    const bool mtools = toolAvailable("mcopy") && toolAvailable("mdir");
    const bool fsck = toolAvailable("fsck.fat");
    if (!mtools && !fsck) {
        SKIP("no independent FAT tool available");
    }
    TempDir dir;
    std::size_t compared = 0;
    std::size_t skipped = 0;
    std::size_t fsckClean = 0;
    for (const fs::path& path : c.images) {
        const OpenedImage opened = openImage(path);
        if (!opened.usable) {
            continue;
        }
        INFO(path.filename().string());
        // Tools only ever see a copy.
        const fs::path copy = dir.path() / "copy.img";
        fs::remove(copy);
        fs::copy_file(path, copy);
        if (mtools) {
            compared += compareWithMtools(copy, opened.image, opened.bytes, dir.path(), skipped);
            const fs::path listing = dir.path() / "mdir.txt";
            CHECK(std::system(("mdir -i " + shellQuote(copy.string()) + " :: > " +
                               shellQuote(listing.string()) + " 2>/dev/null")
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
            // The label as mtools sees it.
            const auto label = text.find("Volume in drive : is ");
            if (label != std::string::npos) {
                const auto start = label + std::string("Volume in drive : is ").size();
                std::string seen = text.substr(start, text.find('\n', start) - start);
                while (!seen.empty() && (seen.back() == ' ' || seen.back() == '\r')) {
                    seen.pop_back();
                }
                CHECK(seen == opened.image.volumeLabel);
            } else if (text.find("has no label") != std::string::npos) {
                CHECK(opened.image.volumeLabel.empty());
            }
        }
        if (fsck &&
            std::system(("fsck.fat -n " + shellQuote(copy.string()) + " >/dev/null 2>&1").c_str()) == 0) {
            // What dosfstools calls clean, the reader must be able to read whole.
            ++fsckClean;
            for (const fat12::FileEntry& file : opened.image.files) {
                if (!file.directory) {
                    INFO(file.path);
                    CHECK(file.extractable());
                }
            }
        }
    }
    WARN(std::to_string(compared) + " files compared byte for byte with mtools (" + std::to_string(skipped) +
         " not nameable to it); " + std::to_string(fsckClean) + " images clean by fsck.fat.");
}

TEST_CASE("image corpus: every editable image rebuilds without losing anything", "[golden][image][writer]") {
    const Corpus& c = corpus();
    if (!c.reason.empty()) {
        SKIP(c.reason);
    }
    const bool fsck = toolAvailable("fsck.fat");
    const bool mtools = toolAvailable("mcopy");
    TempDir dir;
    std::size_t editable = 0;
    std::size_t valid = 0;
    std::size_t fsckClean = 0;
    std::size_t fsckInherited = 0;
    std::ostringstream notEditable;
    for (const fs::path& path : c.images) {
        const OpenedImage opened = openImage(path);
        if (!opened.usable) {
            continue;
        }
        valid += opened.image.validationState == ValidationState::Valid ? 1 : 0;
        INFO(path.filename().string());
        const EditStart start = startEditing(opened);
        if (!start.ok) {
            // Only the documented reasons; a build that fails to read back is a defect.
            INFO(start.message);
            CHECK(documentedRefusal(start.message));
            notEditable << "  " << path.filename().string() << ": " << start.message << '\n';
            continue;
        }
        ++editable;
        const std::vector<std::uint8_t>& rebuilt = start.edit.bytes;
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
            CHECK(hashOf(fat12::readFile(rebuilt, after)) == hashOf(fat12::readFile(opened.bytes, before)));
            CHECK(std::equal(rebuilt.begin() + static_cast<std::ptrdiff_t>(after.entryOffset + 12),
                             rebuilt.begin() + static_cast<std::ptrdiff_t>(after.entryOffset + 20),
                             opened.bytes.begin() + static_cast<std::ptrdiff_t>(before.entryOffset + 12)));
        }
        CHECK(again.image.freeBytes() == opened.image.freeBytes());

        // The rebuild, checked by tools that share no code with the builder.
        const fs::path out = dir.path() / "rebuilt.img";
        fs::remove(out);
        writeFile(out, rebuilt);
        if (fsck) {
            // Not "the rebuild is clean": the boot sector is kept verbatim, so
            // a defect the original has there stays. The rebuild must get
            // exactly the verdict of the original - nothing new, nothing hidden.
            const FsckVerdict original = fsckVerdict(opened.bytes, dir.path());
            const FsckVerdict ours = fsckVerdict(rebuilt, dir.path());
            CHECK(!original.text.empty());
            CHECK(ours.status == original.status);
            CHECK(ours.text == original.text);
            ++(original.status == 0 ? fsckClean : fsckInherited);
            // The one inherited defect known is the boot sector's copy of the
            // label. With that set right, nothing may be left to complain about.
            std::vector<std::uint8_t> labelled = rebuilt;
            const std::string noName = "NO NAME    ";
            std::copy(noName.begin(), noName.end(), labelled.begin() + 0x2B);
            if (start.edit.model.volumeLabel) {
                std::copy(start.edit.model.volumeLabel->begin(), start.edit.model.volumeLabel->end(),
                          labelled.begin() + 0x2B);
            }
            CHECK(fsckVerdict(labelled, dir.path()).status == 0);
        }
        if (mtools) {
            std::size_t skipped = 0;
            compareWithMtools(out, opened.image, opened.bytes, dir.path(), skipped);
        }
    }
    // Clean, flat images are the common case; if none is editable, the
    // builder or modelFromImage refuses what it should accept.
    if (valid > 0) {
        CHECK(editable >= 1);
    }
    WARN(std::to_string(editable) + " of " + std::to_string(c.images.size()) + " images are editable" +
         (notEditable.str().empty() ? "" : ". Not editable:\n" + notEditable.str()));
    if (fsck) {
        WARN("fsck.fat says the same of rebuild and original: " + std::to_string(fsckClean) + " clean, " +
             std::to_string(fsckInherited) + " with a complaint the original already has");
    }
}

TEST_CASE("image corpus: extract all and save as work, and the corpus stays untouched",
          "[golden][image][safety]") {
    const Corpus& c = corpus();
    if (!c.reason.empty()) {
        SKIP(c.reason);
    }
    TempDir dir;
    std::size_t saved = 0;
    std::size_t extracted = 0;
    std::size_t index = 0;
    for (const fs::path& path : c.images) {
        const OpenedImage opened = openImage(path);
        if (!opened.usable) {
            continue;
        }
        INFO(path.filename().string());
        const fs::path folder = dir.path() / std::to_string(index++);
        fs::create_directory(folder);

        // Extract All: every extractable file is written, with its exact bytes.
        std::map<std::string, int> names;
        for (const fat12::FileEntry& file : opened.image.files) {
            ++names[file.path];
        }
        const auto results = extractAllImageFiles(opened, folder);
        std::size_t r = 0;
        for (const fat12::FileEntry& file : opened.image.files) {
            if (file.directory) {
                continue;
            }
            const ExportResult& result = results[r++];
            if (!file.extractable() || names[file.path] > 1) {
                continue; // refused, or a duplicate name that cannot land twice
            }
            INFO(file.path);
            CHECK(result.ok());
            if (result.ok()) {
                CHECK(hashOf(readAll(result.target)) == hashOf(fat12::readFile(opened.bytes, file)));
                ++extracted;
            }
        }

        const EditStart start = startEditing(opened);
        if (!start.ok) {
            continue;
        }
        const ExportResult result = saveImageAs(start.edit, folder / "SAVED.IMG");
        REQUIRE(result.ok());
        ++saved;
        const OpenedImage reopened = openImage(folder / "SAVED.IMG");
        REQUIRE(reopened.usable);
        CHECK(reopened.image.validationState == ValidationState::Valid);
        REQUIRE(reopened.image.files.size() == opened.image.files.size());
        for (std::size_t i = 0; i < opened.image.files.size(); ++i) {
            CHECK(hashOf(fat12::readFile(reopened.bytes, reopened.image.files[i])) ==
                  hashOf(fat12::readFile(opened.bytes, opened.image.files[i])));
        }
        // "Saving onto the source is refused" - checked on a COPY of the
        // source, so that a regression in that guard can never reach the corpus.
        const fs::path copy = folder / "SOURCE.IMG";
        fs::copy_file(path, copy);
        CHECK(saveImageAs(start.edit, copy).outcome == ExportOutcome::TargetExists);
        // Compared by hash: printing two 1.4 MB vectors under -s runs into an
        // out-of-bounds read in Catch2 3.7.1's text wrapping, and would put
        // corpus bytes into the log.
        CHECK(hashOf(readAll(copy)) == hashOf(opened.bytes));
    }
    // Nothing under the corpus root changed, appeared or disappeared.
    CHECK(fingerprint(c.root) == c.before);
    WARN(std::to_string(extracted) + " files extracted byte-exact; " + std::to_string(saved) +
         " editable images saved as new files and reopened; the corpus directory is unchanged.");
}
