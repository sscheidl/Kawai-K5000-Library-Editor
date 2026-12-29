// Golden tests for the formats added in stages E2c, E2d and E4 - the KAA bank
// builder, the KC1/KCA reader and the SysEx codecs - against the private
// reference corpus. Their rules come from third-party sources and a few
// third-party captures (docs/FORMAT_NOTES.md); these tests are where they meet
// the project's own files. Several only report; the ones that assert do so
// because a failure would mean the documented rule is wrong.
//
// The corpus is opened READ-ONLY and never committed (docs/OPEN_QUESTIONS.md
// Q2). Nothing here writes a file. Without a configured corpus every test
// skips.

#include "k5000/ka1/Parser.h"
#include "k5000/kaa/Bank.h"
#include "k5000/kaa/Writer.h"
#include "k5000/kc1/Multi.h"
#include "k5000/sysex/K5000.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace k5000;

namespace {

namespace fs = std::filesystem;

#ifndef K5000_REFERENCE_CORPUS_DIR
#define K5000_REFERENCE_CORPUS_DIR ""
#endif

struct File {
    fs::path path;
    std::vector<std::uint8_t> bytes;
};

struct Files {
    bool configured = false;
    std::string reason;
    std::map<std::string, std::vector<File>> byExtension; // ".kaa", ".kca", ".kc1", ".syx", ".ka1"
};

const Files& files() {
    static const Files loaded = [] {
        Files f;
        const std::string root = K5000_REFERENCE_CORPUS_DIR;
        if (root.empty()) {
            f.reason = "K5000_REFERENCE_CORPUS is not set. Configure with "
                       "-DK5000_REFERENCE_CORPUS=<path to an extracted corpus directory> "
                       "to enable the golden tests.";
            return f;
        }
        std::error_code ec;
        for (auto it =
                 fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
             it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec || !it->is_regular_file(ec)) {
                continue;
            }
            std::string ext = it->path().extension().string();
            for (char& c : ext) {
                c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
            }
            if (ext != ".kaa" && ext != ".kca" && ext != ".kc1" && ext != ".syx" && ext != ".ka1") {
                continue;
            }
            std::ifstream stream(it->path(), std::ios::binary);
            File file{it->path(), {}};
            file.bytes.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
            f.byExtension[ext].push_back(std::move(file));
        }
        if (f.byExtension.empty()) {
            f.reason = "No K5000 files found under " + root;
            return f;
        }
        f.configured = true;
        return f;
    }();
    return loaded;
}

const std::vector<File>& filesOf(const std::string& ext) {
    static const std::vector<File> none;
    const auto it = files().byExtension.find(ext);
    return it == files().byExtension.end() ? none : it->second;
}

#define REQUIRE_FILES(ext)                                                                                   \
    do {                                                                                                     \
        if (!files().configured) {                                                                           \
            SKIP(files().reason);                                                                            \
        }                                                                                                    \
        if (filesOf(ext).empty()) {                                                                          \
            SKIP("no " ext " files in the corpus");                                                          \
        }                                                                                                    \
    } while (false)

std::uint32_t get32(const std::vector<std::uint8_t>& b, std::size_t at) {
    return (std::uint32_t{b[at]} << 24) | (std::uint32_t{b[at + 1]} << 16) | (std::uint32_t{b[at + 2]} << 8) |
           b[at + 3];
}

} // namespace

// --- KAA -------------------------------------------------------------------

TEST_CASE("formats corpus: ADD-kit pointers belong to their source", "[golden][kaa][writer]") {
    REQUIRE_FILES(".kaa");
    // The builder sets pointer 1+i for additive source i, at that source's
    // kit. On a live slot of a real bank every additive source's pointer must
    // say the same; a PCM source's pointer may be stale but is reported.
    //
    // The one known exception is a slot whose kits lie away from its header. The
    // reader takes those kits from the pointers, so comparing the two again would
    // prove nothing. Such a preset must be Valid and exist, byte for byte, in a
    // SysEx dump - a source that knows nothing of this bank's pointers.
    std::set<std::vector<std::uint8_t>> dumped;
    for (const File& file : filesOf(".syx")) {
        for (const sysex::Frame& frame : sysex::splitFrames(file.bytes, file.bytes.size() + 2).frames) {
            for (const sysex::DumpSingle& single : sysex::decodeSingles(frame).singles) {
                dumped.insert(single.single.rawPayload);
            }
        }
    }
    std::size_t displacedSlots = 0;
    std::size_t displacedSources = 0;
    std::size_t displacedDumped = 0;
    std::size_t addSources = 0;
    std::size_t agree = 0;
    std::size_t pcmSources = 0;
    std::size_t pcmPointerSet = 0;
    for (const File& file : filesOf(".kaa")) {
        const kaa::BankResult bank = kaa::parseBank(file.bytes);
        if (!bank.usable) {
            continue;
        }
        const kaa::ExtractionResult x = kaa::extractAll(bank.bank, file.bytes);
        for (const kaa::ExtractedPatch& patch : x.patches) {
            if (!patch.single.checksumMatches()) {
                continue;
            }
            const std::size_t row = static_cast<std::size_t>(patch.slot) * kaa::kPointersPerSlot * 4;
            const std::uint32_t pointer = get32(file.bytes, row);
            int kit = 0;
            if (patch.displacedKitsOffset) {
                ++displacedSlots;
                displacedSources += static_cast<std::size_t>(patch.single.addSourceCount);
                displacedDumped += dumped.count(patch.payload());
                CHECK(patch.single.validationState == ValidationState::Valid);
            }
            for (const ka1::SourceDescriptor& source : patch.single.sources) {
                const std::uint32_t stored =
                    get32(file.bytes, row + static_cast<std::size_t>(source.index + 1) * 4);
                if (source.type == ka1::SourceType::Additive) {
                    ++addSources;
                    const auto expected =
                        pointer +
                        static_cast<std::uint32_t>(ka1::addWaveKitOffset(patch.single.sourceCount, kit++));
                    if (stored == expected) {
                        ++agree;
                    } else if (!patch.displacedKitsOffset) {
                        WARN(file.path.string()
                             << " slot " << patch.slot + 1 << " source " << source.index + 1
                             << ": kit pointer does not follow the source rule");
                    }
                } else {
                    ++pcmSources;
                    pcmPointerSet += stored != 0 ? 1 : 0;
                }
            }
        }
    }
    WARN("slots with kits away from their header: " << displacedSlots
                                                    << ", also in a SysEx dump: " << displacedDumped);
    WARN("additive sources: " << addSources << ", pointer by source agrees: " << agree << "; PCM sources: "
                              << pcmSources << ", with a (stale) pointer set: " << pcmPointerSet);
    CHECK(addSources > 0); // the corpus has thousands; none means nothing was checked
    CHECK(agree + displacedSources == addSources);
    if (filesOf(".kaa").size() == 76 && filesOf(".syx").size() == 42) {
        CHECK(displacedSlots == 4);
        CHECK(displacedSources == 6);
        CHECK(displacedDumped == 4);
    }
}

TEST_CASE("formats corpus: every clean bank rebuilds and reads back slot for slot", "[golden][kaa][writer]") {
    REQUIRE_FILES(".kaa");
    std::size_t clean = 0;
    std::size_t rebuilt = 0;
    std::size_t notClean = 0;
    std::size_t sameLayout = 0;
    std::size_t kitPointerDifferences = 0;
    std::size_t displaced = 0;
    for (const File& file : filesOf(".kaa")) {
        const kaa::BankResult bank = kaa::parseBank(file.bytes);
        if (!bank.usable) {
            ++notClean;
            continue;
        }
        const kaa::ExtractionResult x = kaa::extractAll(bank.bank, file.bytes);
        const bool allValid =
            std::all_of(x.patches.begin(), x.patches.end(), [](const kaa::ExtractedPatch& p) {
                return p.single.validationState == ValidationState::Valid;
            });
        if (!x.failedSlots.empty() || x.baseAddressSuspect || !allValid || x.patches.empty()) {
            ++notClean; // a damaged patch is never written into a bank
            continue;
        }
        ++clean;
        std::vector<kaa::BankEntry> entries;
        for (const kaa::ExtractedPatch& p : x.patches) {
            entries.push_back({p.slot, p.payload()});
        }
        const kaa::BuildResult built = kaa::buildBank(entries, bank.bank.baseAddress);
        if (!built.ok) {
            WARN(file.path.string() << ": not rebuilt - " << built.message);
            continue;
        }
        ++rebuilt;
        // Each additive source's kit pointer lies at the same distance from
        // its patch pointer as in the original bank: the builder follows the
        // instrument's rule, not just its own reader.
        for (const kaa::ExtractedPatch& p : x.patches) {
            if (p.displacedKitsOffset) {
                ++displaced; // the builder puts these kits behind their header again
                continue;
            }
            const std::size_t row = static_cast<std::size_t>(p.slot) * kaa::kPointersPerSlot * 4;
            for (const ka1::SourceDescriptor& source : p.single.sources) {
                if (source.type != ka1::SourceType::Additive) {
                    continue;
                }
                const std::size_t at = row + static_cast<std::size_t>(source.index + 1) * 4;
                const auto original = get32(file.bytes, at) - get32(file.bytes, row);
                const auto ours = get32(built.bytes, at) - get32(built.bytes, row);
                if (original != ours) {
                    ++kitPointerDifferences;
                }
            }
        }
        // Pointer table and data identical to the original? Only where the
        // original is packed in slot order without gaps; reported, not required.
        const std::size_t used = built.usedBytes;
        if (std::equal(built.bytes.begin(),
                       built.bytes.begin() + static_cast<std::ptrdiff_t>(kaa::kHeaderSize + used),
                       file.bytes.begin())) {
            ++sameLayout;
        }
    }
    WARN("banks: " << filesOf(".kaa").size() << "; clean: " << clean << "; rebuilt and verified: " << rebuilt
                   << "; identical up to the end of data: " << sameLayout
                   << "; not clean (not rebuilt): " << notClean
                   << "; kit pointers placed differently from the original: " << kitPointerDifferences);
    CHECK(clean > 0); // otherwise the builder met no real bank at all
    CHECK(rebuilt == clean);
    CHECK(kitPointerDifferences == 0);
    if (filesOf(".kaa").size() == 76) {
        CHECK(clean == 63);
        CHECK(displaced == 4);
    }
}

// --- KC1 / KCA -------------------------------------------------------------

TEST_CASE("formats corpus: every KCA reads as 64 Multis with valid checksums", "[golden][kca]") {
    REQUIRE_FILES(".kca");
    std::size_t multis = 0;
    std::size_t checksumOk = 0;
    std::size_t outOfRange = 0;
    std::map<std::size_t, std::size_t> sizes;
    std::map<std::string, std::size_t> banks;
    for (const File& file : filesOf(".kca")) {
        ++sizes[file.bytes.size()];
        const kc1::MultiBank bank = kc1::parseMultiBank(file.bytes);
        if (bank.multis.empty()) {
            WARN(file.path.string() << ": " << file.bytes.size() << " bytes, not 6592");
            continue;
        }
        for (const kc1::Multi& m : bank.multis) {
            ++multis;
            checksumOk += m.checksumStored == m.checksumCalculated ? 1 : 0;
            for (const kc1::Section& s : m.sections) {
                ++banks[std::string(kc1::toString(s.instrument.bank))];
                outOfRange += s.instrument.bank == kc1::InstrumentBank::OutOfRange ? 1 : 0;
            }
        }
    }
    std::ostringstream text;
    for (const auto& [size, count] : sizes) {
        text << ' ' << size << "x" << count;
    }
    text << "; section banks:";
    for (const auto& [bank, count] : banks) {
        text << ' ' << bank << "=" << count;
    }
    WARN("KCA files by size:" << text.str() << "; Multis: " << multis << ", checksum OK: " << checksumOk
                              << ", sections out of range: " << outOfRange);
    CHECK(multis > 0);
    CHECK(sizes.size() == 1);
    CHECK(sizes.begin()->first == kc1::kBankSize);
    CHECK(checksumOk == multis);
}

// --- SysEx -----------------------------------------------------------------

TEST_CASE("formats corpus: K5000 dumps decode and re-encode byte for byte", "[golden][sysex]") {
    REQUIRE_FILES(".syx");
    std::map<std::string, std::size_t> kinds;
    std::size_t singles = 0;
    std::size_t validSingles = 0;
    std::size_t reencoded = 0;
    std::size_t reencodable = 0;
    std::size_t layoutProblems = 0;
    std::size_t surplusDumps = 0;
    std::size_t surplusBlocks = 0;
    std::size_t surplusWrong = 0;
    // Evidence that does not come from the decoder: patches of these dumps that
    // also exist, byte for byte, as a KA1 file or in a KAA bank.
    std::set<std::vector<std::uint8_t>> elsewhere;
    std::vector<std::map<int, std::vector<std::uint8_t>>> banks; // slot -> patch
    for (const File& file : filesOf(".ka1")) {
        elsewhere.insert(ka1::parse(file.bytes).single.rawPayload);
    }
    for (const File& file : filesOf(".kaa")) {
        const kaa::BankResult bank = kaa::parseBank(file.bytes);
        if (bank.usable) {
            banks.emplace_back();
            for (const kaa::ExtractedPatch& patch : kaa::extractAll(bank.bank, file.bytes).patches) {
                elsewhere.insert(patch.payload());
                banks.back()[patch.slot] = patch.payload();
            }
        }
    }
    std::size_t unannounced = 0;
    std::size_t unannouncedKnown = 0;
    std::size_t surplusSingles = 0;
    std::size_t surplusKnown = 0;
    for (const File& file : filesOf(".syx")) {
        for (const sysex::Frame& frame : sysex::splitFrames(file.bytes, file.bytes.size() + 2).frames) {
            const sysex::Classified c = sysex::classify(frame);
            ++kinds[std::string(sysex::toString(c.type))];
            if (c.type == sysex::MessageType::OneSingleDump ||
                c.type == sysex::MessageType::SingleBlockDump) {
                const sysex::DecodedSingles d = sysex::decodeSingles(frame);
                const bool layoutOk =
                    d.unreadableSlots.empty() &&
                    std::none_of(d.diagnostics.begin(), d.diagnostics.end(), [](const Diagnostic& diag) {
                        return diag.code == DiagnosticCode::SysexTrailingBytes ||
                               diag.code == DiagnosticCode::SysexToneMapInvalid ||
                               diag.code == DiagnosticCode::TrailingBytes;
                    });
                if (!layoutOk) {
                    ++layoutProblems;
                    WARN(file.path.string()
                         << ": " << sysex::toString(c.type) << " does not follow the layout");
                }
                bool allValid = !d.singles.empty();
                std::vector<sysex::BlockEntry> entries;
                for (const sysex::DumpSingle& s : d.singles) {
                    ++singles;
                    const bool valid = s.single.validationState == ValidationState::Valid;
                    validSingles += valid ? 1 : 0;
                    allValid = allValid && valid;
                    entries.push_back({s.slot, s.single.rawPayload});
                }
                // A patch the tone map does not mark. The dump cannot say whether
                // that reading is right; a KAA bank with the same patches in the
                // same slots, and this one in a later slot, can.
                bool complete = true;
                for (const Diagnostic& diag : d.diagnostics) {
                    if (diag.code != DiagnosticCode::SysexUnannouncedPatch) {
                        continue;
                    }
                    ++unannounced;
                    complete = false;
                    std::map<int, std::vector<std::uint8_t>> marked;
                    for (const sysex::BlockEntry& e : entries) {
                        marked[e.slot] = e.patch;
                    }
                    REQUIRE(diag.offset);
                    REQUIRE(*diag.offset < frame.size());
                    const std::vector<std::uint8_t> last(
                        frame.begin() + static_cast<std::ptrdiff_t>(*diag.offset), frame.end() - 1);
                    const bool known = std::any_of(banks.begin(), banks.end(), [&](const auto& bank) {
                        return bank.size() == marked.size() + 1 && bank.rbegin()->second == last &&
                               std::equal(marked.begin(), marked.end(), bank.begin());
                    });
                    unannouncedKnown += known ? 1 : 0;
                }
                // Leftover blocks are skipped, so such a dump cannot re-encode to
                // itself. What can be required: nothing else is missing, and the
                // clean dump built from its patches reads back the same.
                std::size_t surplus = 0;
                for (const Diagnostic& diag : d.diagnostics) {
                    if (diag.code == DiagnosticCode::SysexSurplusBlocks) {
                        surplus += static_cast<std::size_t>(diag.actual.value_or(0));
                    }
                }
                if (surplus != 0) {
                    ++surplusDumps;
                    surplusBlocks += surplus;
                    std::size_t patchBytes = 0;
                    for (const sysex::BlockEntry& e : entries) {
                        patchBytes += e.patch.size();
                        ++surplusSingles;
                        surplusKnown += elsewhere.count(e.patch);
                    }
                    bool right = 8 + sysex::kToneMapSize + patchBytes + surplus * 806 + 1 == frame.size();
                    if (allValid) {
                        const auto clean = sysex::encodeSingleBlock(c.channel, d.bank, entries);
                        const auto back = sysex::decodeSingles(clean.frame);
                        right = right && clean.ok && back.validationState == ValidationState::Valid &&
                                back.singles.size() == entries.size();
                        for (std::size_t i = 0; right && i < entries.size(); ++i) {
                            right = back.singles[i].slot == entries[i].slot &&
                                    back.singles[i].single.rawPayload == entries[i].patch;
                        }
                    }
                    if (!right) {
                        ++surplusWrong;
                        WARN(file.path.string() << ": leftover blocks do not account for the dump");
                    }
                }
                if (allValid && layoutOk && complete && surplus == 0) {
                    ++reencodable;
                    const sysex::EncodeResult again =
                        c.type == sysex::MessageType::OneSingleDump
                            ? sysex::encodeOneSingle(c.channel, d.bank, d.singles[0].slot, entries[0].patch)
                            : sysex::encodeSingleBlock(c.channel, d.bank, entries);
                    if (again.ok && again.frame == frame) {
                        ++reencoded;
                    } else {
                        WARN(file.path.string() << ": re-encoding differs from the file");
                    }
                }
            } else if (c.type == sysex::MessageType::OneMultiDump ||
                       c.type == sysex::MessageType::MultiBlockDump) {
                const sysex::DecodedMultis d = sysex::decodeMultis(frame);
                if (d.multis.empty()) {
                    ++layoutProblems;
                    WARN(file.path.string()
                         << ": " << sysex::toString(c.type) << " does not have the documented size");
                }
            }
        }
    }
    std::ostringstream text;
    for (const auto& [kind, count] : kinds) {
        text << "\n  " << kind << ": " << count;
    }
    WARN("SysEx messages by kind:" << text.str() << "\nSingles decoded: " << singles
                                   << " (Valid: " << validSingles
                                   << "); dumps re-encoded byte for byte: " << reencoded << " of "
                                   << reencodable << "; dumps with leftover blocks: " << surplusDumps << " ("
                                   << surplusBlocks << " blocks, " << surplusSingles << " Singles, "
                                   << surplusKnown
                                   << " also in a KA1 or KAA file); dumps with an unannounced patch: "
                                   << unannounced << " (confirmed by a KAA bank: " << unannouncedKnown
                                   << "); dumps not following the layout: " << layoutProblems);
    // A wrong header table would classify every dump as foreign and leave the
    // checks below with nothing to check.
    CHECK(reencodable > 0);
    CHECK(surplusWrong == 0);
    // The numbers of the corpus as surveyed on 2026-08-23. A wrong split would
    // lose patches that are known from elsewhere.
    if (filesOf(".ka1").size() == 963 && filesOf(".kaa").size() == 76 && filesOf(".syx").size() == 42) {
        CHECK(singles == 1672);
        CHECK(surplusDumps == 13);
        CHECK(surplusBlocks == 31);
        CHECK(surplusSingles == 545);
        CHECK(surplusKnown == 531);
        CHECK(unannounced == 1);
    }
    CHECK(unannouncedKnown == unannounced);
    CHECK(layoutProblems == 0);
    CHECK(reencoded == reencodable);
}

// --- KA1 -------------------------------------------------------------------

TEST_CASE("formats corpus: are the KA1 files with trailing bytes text-mode copies?", "[golden][ka1][probe]") {
    REQUIRE_FILES(".ka1");
    // Hypothesis from Jens Groh's repair tool: the excess bytes of the damaged
    // KA1 files are carriage returns inserted before line feeds by a text-mode
    // transfer. Testable: removing every 0x0D that precedes a 0x0A would give
    // exactly the structural length and a Valid patch. Reported only.
    std::size_t trailing = 0;
    std::size_t explained = 0;
    for (const File& file : filesOf(".ka1")) {
        const ka1::ParseResult parsed = ka1::parse(file.bytes);
        if (!parsed.structureKnown || file.bytes.size() == parsed.single.structuralSize) {
            continue;
        }
        ++trailing;
        std::vector<std::uint8_t> repaired;
        for (std::size_t i = 0; i < file.bytes.size(); ++i) {
            if (file.bytes[i] == 0x0D && i + 1 < file.bytes.size() && file.bytes[i + 1] == 0x0A) {
                continue;
            }
            repaired.push_back(file.bytes[i]);
        }
        const ka1::ParseResult again = ka1::parse(repaired);
        explained += again.structureKnown && again.state() == ValidationState::Valid &&
                             again.single.structuralSize == repaired.size()
                         ? 1
                         : 0;
    }
    WARN("KA1 files longer than their structure: " << trailing
                                                   << "; explained by CR before LF: " << explained);
    CHECK(true);
}
