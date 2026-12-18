// Building FAT12 images (specification sections 16, 19, 31). Every built image
// is checked by this project's reader and, where installed, by two
// independent FAT implementations: dosfstools (fsck.fat) and mtools.

#include "ImageFixtures.h"
#include "TempDir.h"
#include "k5000/fat12/Image.h"
#include "k5000/fat12/Writer.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <fstream>

using namespace k5000;
using namespace k5000::fat12;
using k5000::test::patternBytes;
using k5000::test::TempDir;

namespace {

ShortName name(const std::string& text) {
    std::string why;
    const auto raw = makeShortName(text, why);
    REQUIRE(raw.has_value());
    return *raw;
}

ModelFile file(const std::string& text, std::vector<std::uint8_t> data) {
    ModelFile f;
    f.name = name(text);
    f.data = std::move(data);
    return f;
}

bool haveTool(const char* tool) {
#if defined(_WIN32)
    (void)tool;
    return false;
#else
    return std::system((std::string("command -v ") + tool + " >/dev/null 2>&1").c_str()) == 0;
#endif
}

std::filesystem::path writeImage(const TempDir& dir, const std::string& fileName,
                                 const std::vector<std::uint8_t>& b) {
    return dir.write(fileName, b);
}

} // namespace

TEST_CASE("8.3 names are upper-cased, checked and never silently changed", "[fat12][writer]") {
    std::string why;
    CHECK(displayShortName(*makeShortName("bank_a.kaa", why)) == "BANK_A.KAA");
    CHECK(displayShortName(*makeShortName("NOEXT", why)) == "NOEXT");
    CHECK(displayShortName(*makeShortName("A-1.KA1", why)) == "A-1.KA1");
    for (const char* bad : {"Bank A.kaa", "toolongname.ka1", "a.kaaa", ".kaa", "a+b.ka1", "a.b.c", "con.ka1",
                            "NUL", "", "ümlaut.ka1", "a,b.ka1"}) {
        why.clear();
        CHECK_FALSE(makeShortName(bad, why).has_value());
        CHECK_FALSE(why.empty());
    }
}

TEST_CASE("a built image reads back file for file and is deterministic", "[fat12][writer]") {
    ImageModel model;
    model.volumeLabel = name("K5000");
    model.files.push_back(file("BANKA.KAA", patternBytes(134660, 1)));
    model.files.push_back(file("BANKD.KAA", patternBytes(134660, 2)));
    model.files.push_back(file("MULTI.KCA", patternBytes(6592, 3)));
    model.files.push_back(file("EMPTY.KRA", {}));
    model.files.push_back(file("ONE.KA1", patternBytes(512, 4)));

    const BuildResult built = build(model);
    REQUIRE(built.ok);
    REQUIRE(built.bytes.size() == kImageSize);
    CHECK(build(model).bytes == built.bytes); // same model, same bytes

    const ParseResult parsed = parse(built.bytes);
    REQUIRE(parsed.usable);
    CHECK(parsed.image.validationState == ValidationState::Valid);
    CHECK(parsed.image.volumeLabel == "K5000");
    REQUIRE(parsed.image.files.size() == 5);
    for (std::size_t i = 0; i < 5; ++i) {
        CHECK(parsed.image.files[i].rawName == model.files[i].name);
        CHECK(readFile(built.bytes, parsed.image.files[i]) == model.files[i].data);
        CHECK_FALSE(parsed.image.files[i].fragmented);
    }
    CHECK(parsed.image.freeClusters == kDataClusters - model.clustersNeeded());
    CHECK(built.bytes[510] == 0x55);
    CHECK(built.bytes[511] == 0xAA);
}

TEST_CASE("models that cannot be built are refused with a reason", "[fat12][writer]") {
    SECTION("duplicate names") {
        ImageModel model;
        model.files = {file("A.KA1", {1}), file("a.ka1", {2})};
        CHECK(checkModel(model).find("two files") != std::string::npos);
        CHECK_FALSE(build(model).ok);
        CHECK(build(model).bytes.empty());
    }
    SECTION("disk full") {
        ImageModel model;
        for (int i = 0; i < 11; ++i) {
            model.files.push_back(file("B" + std::to_string(i) + ".KAA", patternBytes(134660, 1)));
        }
        CHECK(model.clustersNeeded() > kDataClusters);
        CHECK(checkModel(model).find("disk holds") != std::string::npos);
    }
    SECTION("exactly full is fine") {
        ImageModel model;
        model.files.push_back(file("ALL.BIN", patternBytes(kDataClusters * kClusterSize, 5)));
        const BuildResult built = build(model);
        REQUIRE(built.ok);
        CHECK(parse(built.bytes).image.freeClusters == 0);
    }
    SECTION("root directory full") {
        ImageModel model;
        model.volumeLabel = name("K5000");
        for (std::size_t i = 0; i < kRootEntries; ++i) {
            model.files.push_back(file("F" + std::to_string(i), {}));
        }
        CHECK(checkModel(model).find("too many files") != std::string::npos);
        model.files.pop_back(); // 223 files + label = 224 entries
        CHECK(build(model).ok);
    }
    SECTION("invalid name in the model") {
        ImageModel model;
        ModelFile bad;
        bad.name.fill(' ');
        bad.name[0] = 'a'; // lower case is not a valid stored name
        model.files.push_back(bad);
        CHECK(checkModel(model).find("not a valid 8.3 name") != std::string::npos);
    }
    SECTION("foreign boot sector") {
        ImageModel model;
        std::array<std::uint8_t, kSectorSize> boot{};
        model.bootSector = boot;
        CHECK(checkModel(model).find("boot sector") != std::string::npos);
    }
}

TEST_CASE("an image edits as a model and keeps what was not edited", "[fat12][writer]") {
    // Built by the test fixture with a fragmented file and a volume label.
    auto original = k5000::test::makeImage({{"BANKA.KAA", patternBytes(134660, 1), {}},
                                            {"FRAG.KA1", patternBytes(1500, 2), {400, 300, 500}},
                                            {"KEEP.KRA", patternBytes(700, 3), {}}});
    original.bytes[original.entryOffsets[2] + 22] = 0x34; // a time on KEEP.KRA
    original.bytes[original.entryOffsets[2] + 24] = 0x99; // and a date
    const ParseResult parsed = parse(original.bytes);
    REQUIRE(parsed.image.validationState == ValidationState::Valid);

    ModelResult edit = modelFromImage(original.bytes, parsed);
    REQUIRE(edit.ok);
    REQUIRE(edit.model.files.size() == 3);
    edit.model.files.erase(edit.model.files.begin() + 1);              // remove FRAG.KA1
    edit.model.files.push_back(file("NEW.KA1", patternBytes(254, 9))); // add
    edit.model.files[0].data = patternBytes(134660, 7);                // replace BANKA.KAA
    edit.model.files[1].name = name("RENAMED.KRA");                    // rename KEEP.KRA

    const BuildResult rebuilt = build(edit.model);
    REQUIRE(rebuilt.ok);
    // Boot sector kept verbatim.
    CHECK(std::equal(rebuilt.bytes.begin(), rebuilt.bytes.begin() + kSectorSize, original.bytes.begin()));
    const ParseResult again = parse(rebuilt.bytes);
    REQUIRE(again.image.validationState == ValidationState::Valid);
    CHECK(again.image.volumeLabel == "K5000");
    REQUIRE(again.image.files.size() == 3);
    CHECK(again.image.files[0].name == "BANKA.KAA");
    CHECK(readFile(rebuilt.bytes, again.image.files[0]) == patternBytes(134660, 7));
    CHECK(again.image.files[1].name == "RENAMED.KRA");
    CHECK(readFile(rebuilt.bytes, again.image.files[1]) == patternBytes(700, 3)); // bytes untouched
    CHECK(again.image.files[1].rawTime == 0x0034);
    CHECK(again.image.files[1].rawDate == 0x0099);
    CHECK(again.image.files[2].name == "NEW.KA1");
    CHECK(readFile(rebuilt.bytes, again.image.files[2]) == patternBytes(254, 9));

    // Round trip: a model taken from the rebuilt image builds the same bytes.
    const ModelResult second = modelFromImage(rebuilt.bytes, again);
    REQUIRE(second.ok);
    CHECK(build(second.model).bytes == rebuilt.bytes);
}

TEST_CASE("images that cannot be rebuilt without loss are not editable", "[fat12][writer]") {
    SECTION("damaged chain") {
        auto built = k5000::test::makeImage({{"A.KA1", patternBytes(1500, 1), {}}});
        k5000::test::setFat(built.bytes, 3, 0x000);
        const ModelResult result = modelFromImage(built.bytes, parse(built.bytes));
        CHECK_FALSE(result.ok);
        CHECK(result.message.find("not edited") != std::string::npos);
    }
    SECTION("missing boot signature") {
        auto built = k5000::test::makeImage({{"A.KA1", patternBytes(10, 1), {}}});
        built.bytes[510] = 0;
        CHECK_FALSE(modelFromImage(built.bytes, parse(built.bytes)).ok);
    }
    SECTION("long file names") {
        auto built = k5000::test::makeImage({{"A.KA1", patternBytes(10, 1), {}}});
        const std::size_t lfn = built.entryOffsets[0] + kDirEntrySize;
        built.bytes[lfn] = 0x41;
        built.bytes[lfn + 11] = 0x0F;
        const ModelResult result = modelFromImage(built.bytes, parse(built.bytes));
        CHECK_FALSE(result.ok);
        CHECK(result.message.find("long file names") != std::string::npos);
    }
}

TEST_CASE("built images pass fsck.fat and read back through mtools", "[fat12][writer][independent]") {
    const bool fsck = haveTool("fsck.fat");
    const bool mtools = haveTool("mcopy") && haveTool("mdir");
    if (!fsck && !mtools) {
        SKIP("neither dosfstools nor mtools is installed - the independent checks did not run");
    }
    TempDir dir;
    ImageModel model;
    model.volumeLabel = name("K5000");
    model.files.push_back(file("BANKA.KAA", patternBytes(134660, 1)));
    model.files.push_back(file("BASS.KA1", patternBytes(1060, 2)));
    model.files.push_back(file("EMPTY.KRA", {}));
    const BuildResult fresh = build(model);
    REQUIRE(fresh.ok);

    // Also an edit of an image that mtools made itself.
    std::vector<std::uint8_t> edited;
    if (mtools && haveTool("mformat")) {
        const auto source = dir.path() / "MT.IMG";
        const std::string i = "-i '" + source.string() + "'";
        REQUIRE(std::system(("mformat -C -f 1440 -v K5000 " + i + " :: >/dev/null 2>&1").c_str()) == 0);
        const auto payload = dir.write("p.ka1", patternBytes(3000, 4));
        REQUIRE(std::system(("mcopy " + i + " '" + payload.string() + "' ::P.KA1 >/dev/null 2>&1").c_str()) ==
                0);
        std::ifstream in(source, std::ios::binary);
        const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                              std::istreambuf_iterator<char>());
        ModelResult edit = modelFromImage(bytes, parse(bytes));
        REQUIRE(edit.ok);
        edit.model.files.push_back(file("ADDED.KAA", patternBytes(134660, 5)));
        const BuildResult rebuilt = build(edit.model);
        REQUIRE(rebuilt.ok);
        edited = rebuilt.bytes;
    }

    for (const auto& [label, bytes] :
         {std::pair<std::string, std::vector<std::uint8_t>>{"fresh", fresh.bytes},
          std::pair<std::string, std::vector<std::uint8_t>>{"edited", edited}}) {
        if (bytes.empty()) {
            continue;
        }
        INFO(label);
        const auto img = writeImage(dir, label + ".img", bytes);
        if (fsck) {
            const std::string command = "fsck.fat -n '" + img.string() + "' >/dev/null 2>&1";
            CHECK(std::system(command.c_str()) == 0);
        }
        if (mtools) {
            const ParseResult parsed = parse(bytes);
            for (const FileEntry& f : parsed.image.files) {
                const auto out = dir.path() / (label + "_" + f.name);
                const std::string command = "mcopy -n -i '" + img.string() + "' ::" + f.name + " '" +
                                            out.string() + "' >/dev/null 2>&1";
                REQUIRE(std::system(command.c_str()) == 0);
                CHECK(k5000::test::readAll(out) == *readFile(bytes, f));
            }
        }
    }
}

// --- editing through the library layer ----------------------------------------

#include "k5000/library/DiskImage.h"

TEST_CASE("an image round-trips: open, edit, save as, reopen, extract", "[fat12][writer][edit]") {
    // Specification section 19: inserted files extract byte-identically.
    using namespace k5000::library;
    TempDir dir;
    const auto bankBytes = patternBytes(134660, 1);
    auto original =
        k5000::test::makeImage({{"BANKA.KAA", bankBytes, {}}, {"OLD.KA1", patternBytes(900, 2), {}}});
    const auto source = dir.write("SOURCE.IMG", original.bytes);

    const OpenedImage opened = openImage(source);
    REQUIRE(opened.usable);
    fat12::ModelResult model = editableModel(opened);
    REQUIRE(model.ok);
    ImageEdit edit{model.model, opened.bytes};

    const auto bankD = patternBytes(134660, 3);
    REQUIRE(addFile(edit, name("BANKD.KAA"), bankD, 0, 0x0021).ok);
    REQUIRE(renameFile(edit, 1, name("NEW.KA1")).ok);
    REQUIRE(replaceFile(edit, 1, patternBytes(254, 4), 0, 0x0021).ok);
    REQUIRE(removeFiles(edit, {0}).ok);
    REQUIRE(edit.model.files.size() == 2);

    const auto target = dir.path() / "EDITED.IMG";
    REQUIRE(saveImageAs(edit, target).ok());
    CHECK(k5000::test::readAll(source) == original.bytes); // the opened image is untouched

    const OpenedImage reopened = openImage(target);
    REQUIRE(reopened.usable);
    CHECK(reopened.image.validationState == ValidationState::Valid);
    std::filesystem::create_directory(dir.path() / "out");
    const auto extracted = extractAllImageFiles(reopened, dir.path() / "out");
    REQUIRE(extracted.size() == 2);
    CHECK(k5000::test::readAll(dir.path() / "out/NEW.KA1") == patternBytes(254, 4));
    CHECK(k5000::test::readAll(dir.path() / "out/BANKD.KAA") == bankD);
}

TEST_CASE("a refused edit leaves the image as it was", "[fat12][writer][edit]") {
    using namespace k5000::library;
    ImageEdit edit;
    fat12::ImageModel empty;
    edit.model = empty;
    edit.bytes = build(empty).bytes;
    REQUIRE(addFile(edit, name("A.KA1"), {1, 2, 3}, 0, 0x0021).ok);
    const auto before = edit.bytes;

    const EditResult duplicate = addFile(edit, name("a.ka1"), {9}, 0, 0x0021);
    CHECK_FALSE(duplicate.ok);
    CHECK(duplicate.message.find("already has a file") != std::string::npos);
    CHECK(edit.bytes == before);

    for (int i = 0; i < 10; ++i) {
        (void)addFile(edit, name("B" + std::to_string(i) + ".KAA"), patternBytes(134660, 1), 0, 0x0021);
    }
    const auto full = edit.bytes;
    const EditResult tooMuch = addFile(edit, name("OVER.KAA"), patternBytes(134660, 1), 0, 0x0021);
    CHECK_FALSE(tooMuch.ok);
    CHECK(tooMuch.message.find("disk holds") != std::string::npos);
    CHECK(edit.bytes == full);

    CHECK_FALSE(renameFile(edit, 0, name("B0.KAA")).ok); // taken
    CHECK_FALSE(renameFile(edit, 99, name("X")).ok);
    CHECK_FALSE(removeFiles(edit, {99}).ok);
    CHECK(edit.bytes == full);
}

TEST_CASE("an image is saved only as a new .img file", "[fat12][writer][edit][safety]") {
    using namespace k5000::library;
    TempDir dir;
    ImageEdit edit;
    edit.bytes = build(edit.model).bytes;
    REQUIRE(addFile(edit, name("A.KA1"), {1, 2, 3}, 0, 0x0021).ok);

    const auto existing = dir.write("THERE.IMG", {'k', 'e', 'e', 'p'});
    CHECK(saveImageAs(edit, existing).outcome == ExportOutcome::TargetExists);
    CHECK(k5000::test::readAll(existing) == std::vector<std::uint8_t>{'k', 'e', 'e', 'p'});
    CHECK(saveImageAs(edit, dir.path() / "bank.KAA").outcome == ExportOutcome::NotExportable);
    CHECK_FALSE(std::filesystem::exists(dir.path() / "bank.KAA"));

    // State on screen that does not match the model is never written.
    ImageEdit tampered = edit;
    tampered.bytes[kDataOffset] ^= 0xFF;
    CHECK(saveImageAs(tampered, dir.path() / "T.IMG").outcome == ExportOutcome::VerificationFailed);
    CHECK_FALSE(std::filesystem::exists(dir.path() / "T.IMG"));

    CHECK(saveImageAs(edit, dir.path() / "new.ima").ok());
}

TEST_CASE("files too large for a disk are refused before they are read", "[fat12][writer][edit]") {
    using namespace k5000::library;
    TempDir dir;
    const auto big = dir.write("BIG.BIN", std::vector<std::uint8_t>(kMaxImageFileSize + 1, 0));
    std::vector<std::uint8_t> data;
    CHECK_FALSE(readFileForImage(big, data).ok);
    CHECK(data.empty());
    CHECK_FALSE(readFileForImage(dir.path(), data).ok);
    const auto fine = dir.write("OK.KA1", patternBytes(100, 1));
    CHECK(readFileForImage(fine, data).ok);
    CHECK(data == patternBytes(100, 1));
}

TEST_CASE("DOS dates and times are packed as FAT expects", "[fat12][writer]") {
    const auto [date, time] = k5000::library::dosDateTime(2026, 12, 18, 9, 30, 44);
    CHECK(date == ((46 << 9) | (12 << 5) | 18));
    CHECK(time == ((9 << 11) | (30 << 5) | 22));
    CHECK(k5000::library::dosDateTime(1970, 1, 1, 0, 0, 0).first == 0x0021);
}
