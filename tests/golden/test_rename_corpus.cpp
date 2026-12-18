// Golden tests of the KA1 name-only writer (stage E2b) against the private
// reference corpus.
//
// The unit tests prove the writer on synthetic patches built from the same
// layout constants it uses. Only real files can show that the constants, the
// checksum scope and the "only the name and the checksum change" rule hold for
// what a K5000 actually wrote. Every Valid preset of the corpus - loose KA1
// files and every slot of every KAA bank - is renamed, checked byte for byte,
// renamed back, and written through the file exporter.
//
// The corpus is opened READ-ONLY and never committed (docs/OPEN_QUESTIONS.md
// Q2). Everything this file writes goes to a TempDir, which is checked to lie
// outside the corpus. Without a configured corpus every test skips.

#include "TempDir.h"
#include "k5000/ka1/Parser.h"
#include "k5000/ka1/Writer.h"
#include "k5000/library/Exporter.h"
#include "k5000/library/Importer.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <map>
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

/// The name every preset is renamed to. Printable, mixed case, with an inner
/// space and punctuation, and different from every stored name in practice.
constexpr std::string_view kProbeName = "e2b Ok-9";

struct Loaded {
    bool configured = false;
    std::string reason;
    fs::path root;
    ImportResult result;
};

const Loaded& loaded() {
    static const Loaded once = [] {
        Loaded l;
        const std::string root = K5000_REFERENCE_CORPUS_DIR;
        if (root.empty()) {
            l.reason = "K5000_REFERENCE_CORPUS is not set. Configure with "
                       "-DK5000_REFERENCE_CORPUS=<path to an extracted corpus directory> "
                       "to enable the golden tests.";
            return l;
        }
        std::error_code ec;
        if (!fs::is_directory(root, ec)) {
            l.reason = "K5000_REFERENCE_CORPUS does not point at a directory: " + root;
            return l;
        }
        l.root = fs::weakly_canonical(fs::path(root), ec);
        l.result = importPaths({l.root});
        if (l.result.presets.empty()) {
            l.reason = "No .KA1 or .KAA presets found under " + root;
            return l;
        }
        l.configured = true;
        return l;
    }();
    return once;
}

#define REQUIRE_CORPUS()                                                                                     \
    do {                                                                                                     \
        if (!loaded().configured) {                                                                          \
            SKIP(loaded().reason);                                                                           \
        }                                                                                                    \
    } while (false)

std::string where(const Preset& preset) {
    std::string text = preset.sourceFile.string();
    if (preset.sourceSlot) {
        text += " slot " + std::to_string(*preset.sourceSlot + 1);
    }
    return text;
}

bool printableName(const ka1::RawName& raw) {
    bool anyNonSpace = false;
    for (const std::uint8_t b : raw) {
        if (b < 0x20 || b > 0x7E) {
            return false;
        }
        anyNonSpace = anyNonSpace || b != 0x20;
    }
    return anyNonSpace;
}

/// The checksum after a rename, by a route independent of computeChecksum:
/// the stored checksum adjusted by the difference of the name bytes.
std::uint8_t checksumByDelta(std::uint8_t stored, const ka1::RawName& from, const ka1::RawName& to) {
    int delta = 0;
    for (std::size_t i = 0; i < ka1::kNameLength; ++i) {
        delta += static_cast<int>(to[i]) - static_cast<int>(from[i]);
    }
    return static_cast<std::uint8_t>(((static_cast<int>(stored) + delta) % 128 + 128) % 128);
}

std::vector<const Preset*> validPresets() {
    std::vector<const Preset*> result;
    for (const Preset& preset : loaded().result.presets) {
        if (preset.usable() && preset.single.validationState == ValidationState::Valid) {
            result.push_back(&preset);
        }
    }
    return result;
}

} // namespace

TEST_CASE("rename corpus: stored names are 7-bit text", "[golden][ka1][rename]") {
    REQUIRE_CORPUS();

    // docs/FORMAT_NOTES.md: the name is ASCII, space-padded, with 0x7F as a
    // K5000 display glyph. Measured over every structurally known preset.
    std::map<int, std::size_t> unusual; // byte value -> occurrences, outside [A-Za-z0-9 ]
    std::size_t names = 0;
    std::size_t outside = 0;
    std::size_t notWritable = 0;
    for (const Preset& preset : loaded().result.presets) {
        if (!preset.structureKnown) {
            continue;
        }
        ++names;
        for (const std::uint8_t b : preset.single.rawName) {
            const bool alnum = (b >= '0' && b <= '9') || (b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z');
            if (!alnum && b != ' ') {
                ++unusual[b];
            }
            if (b < 0x20 || b > 0x7F) {
                ++outside;
                WARN(where(preset) << ": name byte 0x" << std::hex << int{b} << " outside 0x20..0x7F");
            }
        }
        notWritable += printableName(preset.single.rawName) ? 0 : 1;
    }
    std::ostringstream histogram;
    for (const auto& [value, count] : unusual) {
        char hex[8];
        std::snprintf(hex, sizeof hex, "0x%02X", value);
        histogram << ' ' << hex << "x" << count;
    }
    WARN("names inspected: " << names << "; names the writer could not reproduce (0x7F glyph, blank or "
                             << "non-printable): " << notWritable
                             << "; bytes outside [A-Za-z0-9 ]:" << histogram.str());
    CHECK(outside == 0);
}

TEST_CASE("rename corpus: every Valid preset renames, changes only name and checksum, and renames back",
          "[golden][ka1][rename]") {
    REQUIRE_CORPUS();
    const auto presets = validPresets();
    REQUIRE_FALSE(presets.empty());

    const ka1::RawName probe = ka1::encodeName(kProbeName).value();
    std::size_t renamed = 0;
    std::size_t identity = 0;
    std::size_t restored = 0;
    std::size_t notRestorable = 0;
    std::size_t failures = 0;
    for (const Preset* preset : presets) {
        const std::vector<std::uint8_t>& original = preset->single.rawPayload;
        const ka1::RawName oldName = preset->single.rawName;

        const ka1::RenameResult result = ka1::rename(original, probe);
        if (!result.ok()) {
            ++failures;
            WARN(where(*preset) << ": " << toString(result.outcome) << " - " << result.message);
            continue;
        }
        ++renamed;
        const std::vector<std::uint8_t>& out = result.payload;

        // Same length; every byte outside the name and the checksum identical.
        bool onlyNameAndChecksum = out.size() == original.size();
        for (std::size_t i = 1; onlyNameAndChecksum && i < out.size(); ++i) {
            const bool inName = i >= ka1::kNameOffset && i < ka1::kNameOffset + ka1::kNameLength;
            onlyNameAndChecksum = inName || out[i] == original[i];
        }
        const bool nameStored = std::equal(probe.begin(), probe.end(), out.begin() + ka1::kNameOffset);
        const bool checksumAgrees = out[0] == checksumByDelta(original[0], oldName, probe);
        const ka1::ParseResult reparsed = ka1::parse(out);
        const bool readsBack = reparsed.state() == ValidationState::Valid &&
                               reparsed.single.structuralSize == original.size() &&
                               reparsed.single.sourceCount == preset->single.sourceCount &&
                               reparsed.single.addSourceCount == preset->single.addSourceCount;
        if (!onlyNameAndChecksum || !nameStored || !checksumAgrees || !readsBack) {
            ++failures;
            WARN(where(*preset) << ": renamed patch wrong (only name+checksum " << onlyNameAndChecksum
                                << ", name " << nameStored << ", checksum " << checksumAgrees << ", reparse "
                                << readsBack << ")");
            continue;
        }

        if (!printableName(oldName)) {
            ++notRestorable; // 0x7F glyph or blank: the writer does not write those bytes
            continue;
        }
        // Renaming to the stored name is the identity...
        const ka1::RenameResult same = ka1::rename(original, oldName);
        if (same.ok() && same.payload == original) {
            ++identity;
        } else {
            ++failures;
            WARN(where(*preset) << ": renaming to its own name did not give back the same bytes");
        }
        // So is renaming to the name as a user would type it: the trimmed
        // text, padded again by encodeName. This checks the padding rule
        // against what the K5000 stored, not against our own fixtures.
        const std::string typed = preset->single.trimmedName();
        const ka1::RenameResult retyped = ka1::rename(original, typed);
        if (!retyped.ok() || retyped.payload != original) {
            ++failures;
            WARN(where(*preset) << ": renaming to its own name as text did not give back the same bytes");
        }
        // ...and renaming back restores the original exactly.
        const ka1::RenameResult back = ka1::rename(out, oldName);
        if (back.ok() && back.payload == original) {
            ++restored;
        } else {
            ++failures;
            WARN(where(*preset) << ": renaming back did not restore the original bytes");
        }
    }
    WARN("Valid presets: " << presets.size() << "; renamed: " << renamed << "; identity: " << identity
                           << "; restored: " << restored << "; names not writable, not restored: "
                           << notRestorable << "; failures: " << failures);
    CHECK(failures == 0);
    CHECK(renamed == presets.size());
    CHECK(identity == restored);
    CHECK(restored + notRestorable == presets.size());
}

TEST_CASE("rename corpus: a damaged preset is refused, never re-checksummed", "[golden][ka1][rename]") {
    REQUIRE_CORPUS();
    std::size_t damaged = 0;
    std::size_t refused = 0;
    std::size_t checksumDamaged = 0;
    std::size_t checksumRefused = 0;
    for (const Preset& preset : loaded().result.presets) {
        if (!preset.structureKnown || preset.single.validationState == ValidationState::Valid) {
            continue;
        }
        ++damaged;
        // What the application offers: a renamed copy of any preset that is
        // not Valid is refused, and nothing is written.
        TempDir dir;
        const ExportResult written = exportRenamedKa1(preset, kProbeName, dir.path() / "X.KA1");
        if (written.outcome == ExportOutcome::NotExportable && !fs::exists(dir.path() / "X.KA1")) {
            ++refused;
        } else {
            WARN(where(preset) << ": a renamed copy of a " << toString(preset.single.validationState)
                               << " preset was not refused: " << toString(written.outcome));
        }
        // The writer itself sees only the structural extent. For a wrong
        // checksum that extent is damaged, and the writer must refuse it; for
        // trailing bytes or an ambiguous length the extent can be healthy, and
        // the refusal above is the one that counts.
        if (preset.single.validationState == ValidationState::ChecksumMismatch) {
            ++checksumDamaged;
            const ka1::RenameResult result = ka1::rename(preset.single.rawPayload, kProbeName);
            if (result.outcome == ka1::RenameOutcome::NotRenamable && result.payload.empty()) {
                ++checksumRefused;
            } else {
                WARN(where(preset) << ": the writer re-checksummed a damaged patch");
            }
        }
    }
    WARN("structurally known presets that are not Valid: "
         << damaged << " (refused: " << refused << "); with a wrong checksum: " << checksumDamaged
         << " (refused by the writer: " << checksumRefused << ")");
    CHECK(refused == damaged);
    CHECK(checksumRefused == checksumDamaged);
}

TEST_CASE("rename corpus: renamed copies are written as new files and import as Valid, sources untouched",
          "[golden][ka1][rename][export]") {
    REQUIRE_CORPUS();
    const auto presets = validPresets();
    REQUIRE_FALSE(presets.empty());

    TempDir out;
    // The writer must never be pointed into the corpus.
    const fs::path outRoot = fs::weakly_canonical(out.path());
    const auto relative = outRoot.lexically_relative(loaded().root);
    REQUIRE((relative.empty() || *relative.begin() == ".."));

    std::map<fs::path, std::pair<std::uintmax_t, fs::file_time_type>> before;
    for (const Preset* preset : presets) {
        std::error_code ec;
        before.emplace(preset->sourceFile, std::make_pair(fs::file_size(preset->sourceFile, ec),
                                                          fs::last_write_time(preset->sourceFile, ec)));
    }

    std::size_t written = 0;
    std::size_t failures = 0;
    for (std::size_t i = 0; i < presets.size(); ++i) {
        char file[32];
        std::snprintf(file, sizeof file, "%05zu.KA1", i);
        const fs::path target = out.path() / file;
        const ExportResult result = exportRenamedKa1(*presets[i], kProbeName, target);
        if (!result.ok()) {
            ++failures;
            WARN(where(*presets[i]) << ": " << toString(result.outcome) << " - " << result.message);
            continue;
        }
        const auto bytes = readAll(target);
        const auto expected = ka1::rename(presets[i]->single.rawPayload, kProbeName);
        if (!expected.ok() || bytes != expected.payload) {
            ++failures;
            WARN(where(*presets[i]) << ": the written file is not the renamed patch");
            continue;
        }
        ++written;
    }

    // Read the copies back through the importer, the way the application does.
    const ImportResult again = importPaths({out.path()});
    std::size_t validCopies = 0;
    for (const Preset& copy : again.presets) {
        validCopies += copy.single.validationState == ValidationState::Valid &&
                               copy.single.trimmedName() == std::string(kProbeName)
                           ? 1
                           : 0;
    }

    std::size_t changedSources = 0;
    for (const auto& [path, stamp] : before) {
        std::error_code ec;
        if (fs::file_size(path, ec) != stamp.first || fs::last_write_time(path, ec) != stamp.second) {
            ++changedSources;
            WARN("source file changed: " << path.string());
        }
    }

    WARN("renamed copies written: " << written << " of " << presets.size() << "; imported back as Valid: "
                                    << validCopies << "; failures: " << failures);
    CHECK(failures == 0);
    CHECK(written == presets.size());
    CHECK(validCopies == presets.size());
    CHECK(changedSources == 0);
}

TEST_CASE("rename corpus: presets the corpus itself holds under several names",
          "[golden][ka1][rename][probe]") {
    REQUIRE_CORPUS();

    // Evidence from the instrument's side, not from our writer: presets whose
    // bytes are identical once the checksum and the name are masked, but which
    // carry different names. Each such group is a rename made by a K5000 or
    // its editors in which nothing but the name and the checksum changed. A
    // patch in which renaming also changed some other byte would never land in
    // the same group as its namesake, so this cannot prove the absence of such
    // a byte; it reports how often the corpus shows the simple case.
    std::map<std::vector<std::uint8_t>, std::map<ka1::RawName, std::size_t>> groups;
    for (const Preset* preset : validPresets()) {
        std::vector<std::uint8_t> masked = preset->single.rawPayload;
        masked[ka1::kChecksumOffset] = 0;
        std::fill(masked.begin() + ka1::kNameOffset, masked.begin() + ka1::kNameOffset + ka1::kNameLength, 0);
        ++groups[masked][preset->single.rawName];
    }
    std::size_t renamedGroups = 0;
    std::size_t namesInThem = 0;
    std::size_t checksumByDeltaAgrees = 0;
    for (const auto& [masked, names] : groups) {
        if (names.size() < 2) {
            continue;
        }
        ++renamedGroups;
        namesInThem += names.size();
    }
    // Within such a group, the stored checksums must differ exactly as the
    // delta rule predicts - the same rule the writer relies on.
    std::map<std::vector<std::uint8_t>, std::pair<ka1::RawName, std::uint8_t>> first;
    std::size_t pairs = 0;
    for (const Preset* preset : validPresets()) {
        std::vector<std::uint8_t> masked = preset->single.rawPayload;
        masked[ka1::kChecksumOffset] = 0;
        std::fill(masked.begin() + ka1::kNameOffset, masked.begin() + ka1::kNameOffset + ka1::kNameLength, 0);
        if (groups[masked].size() < 2) {
            continue;
        }
        const auto [it, inserted] =
            first.emplace(masked, std::make_pair(preset->single.rawName, preset->single.rawPayload[0]));
        if (inserted || it->second.first == preset->single.rawName) {
            continue;
        }
        ++pairs;
        checksumByDeltaAgrees += checksumByDelta(it->second.second, it->second.first,
                                                 preset->single.rawName) == preset->single.rawPayload[0]
                                     ? 1
                                     : 0;
    }
    WARN("groups of presets identical except name and checksum: "
         << renamedGroups << " (" << namesInThem << " distinct names); renamed pairs: " << pairs
         << ", checksum delta agrees: " << checksumByDeltaAgrees);
    CHECK(checksumByDeltaAgrees == pairs);
}
