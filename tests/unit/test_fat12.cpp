// FAT12 image reading (specification section 31). Synthetic images built in
// code, plus a cross-check against mtools, an independent FAT implementation,
// where it is installed.

#include "ImageFixtures.h"
#include "TempDir.h"
#include "k5000/fat12/Image.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>

using namespace k5000;
using namespace k5000::fat12;
using k5000::test::ImageFile;
using k5000::test::makeImage;
using k5000::test::patternBytes;
using k5000::test::setFat;
using k5000::test::TempDir;

namespace {

const FileEntry* find(const Image& image, const std::string& path) {
    const auto it = std::find_if(image.files.begin(), image.files.end(),
                                 [&](const FileEntry& f) { return f.path == path; });
    return it == image.files.end() ? nullptr : &*it;
}

bool hasCode(const FileEntry& file, DiagnosticCode code) {
    return std::any_of(file.diagnostics.begin(), file.diagnostics.end(),
                       [code](const Diagnostic& d) { return d.code == code; });
}

bool hasCode(const Image& image, DiagnosticCode code) {
    return std::any_of(image.diagnostics.begin(), image.diagnostics.end(),
                       [code](const Diagnostic& d) { return d.code == code; });
}

} // namespace

TEST_CASE("the layout constants describe a 1.44 MB floppy", "[fat12]") {
    CHECK(kImageSize == 1474560);
    CHECK(kRootOffset == 0x2600);
    CHECK(kDataOffset == 0x4200);
    CHECK(kLastCluster == 2848);
    CHECK(clusterOffset(2) == kDataOffset);
}

TEST_CASE("12-bit FAT entries decode for even and odd clusters", "[fat12]") {
    std::vector<std::uint8_t> image = makeImage({}).bytes;
    setFat(image, 2, 0xABC);
    setFat(image, 3, 0x123);
    setFat(image, 4, 0xFFF);
    const auto fat = std::span<const std::uint8_t>(image).subspan(kSectorSize, kSectorsPerFat * kSectorSize);
    CHECK(fatEntry(fat, 2) == 0xABC);
    CHECK(fatEntry(fat, 3) == 0x123);
    CHECK(fatEntry(fat, 4) == 0xFFF);
    // Bytes 3..5 pack clusters 2 and 3: BC 3A 12.
    CHECK(fat[3] == 0xBC);
    CHECK(fat[4] == 0x3A);
    CHECK(fat[5] == 0x12);
}

TEST_CASE("a valid image lists its files and gives back their exact bytes", "[fat12]") {
    const auto bank = patternBytes(134660, 1); // a KAA-sized file: 264 clusters
    const auto single = patternBytes(1060, 2);
    const auto exact = patternBytes(512, 3); // exactly one cluster
    const auto built = makeImage(
        {{"BANKA.KAA", bank, {}}, {"BASS.KA1", single, {}}, {"ONE.KRA", exact, {}}, {"EMPTY.TXT", {}, {}}});
    const ParseResult parsed = parse(built.bytes);

    REQUIRE(parsed.usable);
    const Image& image = parsed.image;
    CHECK(image.validationState == ValidationState::Valid);
    CHECK(image.volumeLabel == "K5000");
    CHECK(image.fatCopiesMatch);
    REQUIRE(image.files.size() == 4);

    const FileEntry* kaa = find(image, "BANKA.KAA");
    REQUIRE(kaa != nullptr);
    CHECK(kaa->size == 134660);
    CHECK(kaa->clusters.size() == 264);
    CHECK_FALSE(kaa->fragmented);
    CHECK(kaa->extractable());
    CHECK(readFile(built.bytes, *kaa) == bank);
    CHECK(readFile(built.bytes, *find(image, "BASS.KA1")) == single);
    CHECK(readFile(built.bytes, *find(image, "ONE.KRA")) == exact);

    const FileEntry* empty = find(image, "EMPTY.TXT");
    REQUIRE(empty != nullptr);
    CHECK(empty->clusters.empty());
    CHECK(empty->extractable());
    CHECK(readFile(built.bytes, *empty) == std::vector<std::uint8_t>{});

    CHECK(image.freeClusters == 2847 - 264 - 3 - 1);
    CHECK(image.freeBytes() == image.freeClusters * 512);
    CHECK(image.lostClusters == 0);
}

TEST_CASE("a fragmented file is followed through its chain", "[fat12]") {
    const auto data = patternBytes(1500, 4); // 3 clusters
    const auto built = makeImage({{"FRAG.KA1", data, {40, 10, 300}}});
    const ParseResult parsed = parse(built.bytes);
    REQUIRE(parsed.usable);
    const FileEntry& file = parsed.image.files.front();
    CHECK(file.fragmented);
    CHECK(file.clusters == std::vector<std::uint16_t>{40, 10, 300});
    CHECK(readFile(built.bytes, file) == data);
}

TEST_CASE("an image of the wrong size is refused", "[fat12][errors]") {
    std::vector<std::uint8_t> bytes = makeImage({}).bytes;
    bytes.pop_back();
    const ParseResult parsed = parse(bytes);
    CHECK_FALSE(parsed.usable);
    CHECK(hasCode(parsed.image, DiagnosticCode::ImageUnexpectedSize));
    CHECK(parse(std::vector<std::uint8_t>{}).image.validationState == ValidationState::Malformed);
}

TEST_CASE("a boot sector describing another layout is not traversed", "[fat12][errors]") {
    for (const std::size_t offset : {0x0B, 0x0D, 0x10, 0x11, 0x13, 0x16}) {
        std::vector<std::uint8_t> bytes = makeImage({{"A.KA1", patternBytes(100, 1), {}}}).bytes;
        bytes[offset] ^= 0x01;
        const ParseResult parsed = parse(bytes);
        CHECK_FALSE(parsed.usable);
        CHECK(parsed.image.files.empty());
        CHECK(hasCode(parsed.image, DiagnosticCode::ImageGeometryNotSupported));
    }
}

TEST_CASE("a missing boot signature is reported but does not stop reading", "[fat12]") {
    std::vector<std::uint8_t> bytes = makeImage({{"A.KA1", patternBytes(100, 1), {}}}).bytes;
    bytes[510] = 0;
    bytes[511] = 0;
    const ParseResult parsed = parse(bytes);
    REQUIRE(parsed.usable);
    CHECK(hasCode(parsed.image, DiagnosticCode::ImageBootSignatureMissing));
    CHECK(parsed.image.files.front().extractable());
}

TEST_CASE("FAT copies that disagree make only the affected files ambiguous", "[fat12][errors]") {
    auto built = makeImage({{"A.KA1", patternBytes(1200, 1), {}}, {"B.KA1", patternBytes(1200, 2), {}}});
    // B's chain is 5 -> 6 -> 7 in FAT 1; in FAT 2 it ends after 5.
    setFat(built.bytes, 5, 0xFFF, 1);
    const ParseResult parsed = parse(built.bytes);
    REQUIRE(parsed.usable);
    CHECK_FALSE(parsed.image.fatCopiesMatch);
    CHECK(hasCode(parsed.image, DiagnosticCode::ImageFatCopiesDiffer));
    CHECK(find(parsed.image, "A.KA1")->extractable());
    const FileEntry* b = find(parsed.image, "B.KA1");
    CHECK(b->state == ValidationState::StructurallyAmbiguous);
    CHECK_FALSE(b->extractable());
    CHECK_FALSE(readFile(built.bytes, *b).has_value());
}

TEST_CASE("broken cluster chains are reported per file and never read", "[fat12][errors]") {
    const auto data = patternBytes(1500, 1); // clusters 2, 3, 4

    SECTION("loop") {
        auto built = makeImage({{"A.KA1", data, {}}});
        setFat(built.bytes, 3, 2);
        const ParseResult parsed = parse(built.bytes);
        const FileEntry& f = parsed.image.files.front();
        CHECK(hasCode(f, DiagnosticCode::ImageClusterChainLoop));
        CHECK_FALSE(f.extractable());
    }
    SECTION("free cluster in the chain") {
        auto built = makeImage({{"A.KA1", data, {}}});
        setFat(built.bytes, 3, 0x000);
        CHECK(hasCode(parse(built.bytes).image.files.front(), DiagnosticCode::ImageFreeClusterInChain));
    }
    SECTION("bad cluster in the chain") {
        auto built = makeImage({{"A.KA1", data, {}}});
        setFat(built.bytes, 3, 0xFF7);
        CHECK(hasCode(parse(built.bytes).image.files.front(), DiagnosticCode::ImageBadClusterInChain));
    }
    SECTION("pointer outside the data area") {
        auto built = makeImage({{"A.KA1", data, {}}});
        setFat(built.bytes, 3, 0xF00);
        CHECK(hasCode(parse(built.bytes).image.files.front(), DiagnosticCode::ImageClusterOutOfRange));
    }
    SECTION("start cluster outside the data area") {
        auto built = makeImage({{"A.KA1", data, {}}});
        built.bytes[built.entryOffsets[0] + 26] = 1;
        built.bytes[built.entryOffsets[0] + 27] = 0;
        CHECK(hasCode(parse(built.bytes).image.files.front(), DiagnosticCode::ImageClusterOutOfRange));
    }
    SECTION("chain shorter than the size") {
        auto built = makeImage({{"A.KA1", data, {}}});
        setFat(built.bytes, 3, 0xFFF);
        const ParseResult parsed = parse(built.bytes);
        const FileEntry& f = parsed.image.files.front();
        CHECK(hasCode(f, DiagnosticCode::ImageClusterChainTooShort));
        CHECK(f.state == ValidationState::Truncated);
        CHECK_FALSE(readFile(built.bytes, f).has_value());
    }
    SECTION("chain longer than the size") {
        auto built = makeImage({{"A.KA1", data, {}}});
        setFat(built.bytes, 4, 5);
        setFat(built.bytes, 5, 0xFFF);
        const ParseResult parsed = parse(built.bytes);
        const FileEntry& f = parsed.image.files.front();
        CHECK(hasCode(f, DiagnosticCode::ImageClusterChainTooLong));
        CHECK_FALSE(f.extractable());
    }
    SECTION("non-empty file without a start cluster") {
        auto built = makeImage({{"A.KA1", data, {}}});
        built.bytes[built.entryOffsets[0] + 26] = 0;
        CHECK(hasCode(parse(built.bytes).image.files.front(), DiagnosticCode::ImageClusterChainTooShort));
    }
}

TEST_CASE("cross-linked files are both refused", "[fat12][errors]") {
    auto built = makeImage({{"A.KA1", patternBytes(1000, 1), {}}, {"B.KA1", patternBytes(1000, 2), {}}});
    // A: 2 -> 3. B: 4 -> 5. Point B's start at A's second cluster.
    built.bytes[built.entryOffsets[1] + 26] = 3;
    built.bytes[built.entryOffsets[1] + 27] = 0;
    const ParseResult parsed = parse(built.bytes);
    const FileEntry* a = find(parsed.image, "A.KA1");
    const FileEntry* b = find(parsed.image, "B.KA1");
    CHECK(hasCode(*a, DiagnosticCode::ImageClusterCrossLinked));
    CHECK(hasCode(*b, DiagnosticCode::ImageClusterCrossLinked));
    CHECK_FALSE(a->extractable());
    CHECK_FALSE(b->extractable());
    CHECK(parsed.image.lostClusters == 2); // B's real clusters 4 and 5 now belong to nobody
    CHECK(hasCode(parsed.image, DiagnosticCode::ImageLostClusters));
}

TEST_CASE("deleted, long-name and volume entries are not files", "[fat12]") {
    auto built = makeImage({{"KEEP.KA1", patternBytes(10, 1), {}}, {"GONE.KA1", patternBytes(10, 2), {}}});
    built.bytes[built.entryOffsets[1]] = 0xE5; // deleted
    // A long-name entry in the next free slot.
    const std::size_t lfn = built.entryOffsets[1] + kDirEntrySize;
    built.bytes[lfn] = 0x41;
    built.bytes[lfn + 11] = 0x0F;
    built.bytes[lfn + 32] = 'X'; // and something after it, which must still be read
    std::copy_n("LATER   KA1", 11, built.bytes.begin() + static_cast<std::ptrdiff_t>(lfn + 32));
    built.bytes[lfn + 32 + 11] = 0x20;

    const ParseResult parsed = parse(built.bytes);
    REQUIRE(parsed.usable);
    std::vector<std::string> names;
    for (const FileEntry& f : parsed.image.files) {
        names.push_back(f.path);
    }
    CHECK(names == std::vector<std::string>{"KEEP.KA1", "LATER.KA1"});
    CHECK(hasCode(parsed.image, DiagnosticCode::ImageLongFileNamesIgnored));
    // The deleted file's cluster is still allocated in this synthetic image.
    CHECK(parsed.image.lostClusters == 1);
}

TEST_CASE("an invalid 8.3 name is reported and the file is not offered", "[fat12][errors]") {
    auto built = makeImage({{"OK.KA1", patternBytes(10, 1), {}}});
    built.bytes[built.entryOffsets[0] + 1] = '*';
    const ParseResult parsed = parse(built.bytes);
    const FileEntry& f = parsed.image.files.front();
    CHECK(hasCode(f, DiagnosticCode::ImageDirectoryEntryInvalid));
    CHECK(f.name == "O?.KA1");
    CHECK_FALSE(f.extractable());
}

TEST_CASE("subdirectories are read, and a directory loop is caught", "[fat12]") {
    // Root: SUB (cluster 2) and A.KA1. SUB holds ".", "..", INNER.KA1.
    auto built =
        makeImage({{"A.KA1", patternBytes(700, 1), {3, 4}}, {"INNER.KA1", patternBytes(100, 2), {5}}});
    std::vector<std::uint8_t>& b = built.bytes;
    // Turn INNER's root entry into SUB, pointing at cluster 2.
    const std::size_t subEntry = built.entryOffsets[1];
    const auto subName = k5000::test::rawName("SUB");
    std::copy(subName.begin(), subName.end(), b.begin() + static_cast<std::ptrdiff_t>(subEntry));
    b[subEntry + 11] = 0x10;
    b[subEntry + 26] = 2;
    b[subEntry + 27] = 0;
    for (int i = 0; i < 4; ++i) {
        b[subEntry + 28 + static_cast<std::size_t>(i)] = 0;
    }
    setFat(b, 2, 0xFFF);
    // Cluster 2 = the directory body.
    const std::size_t dir = clusterOffset(2);
    // "." and ".." are written literally: rawName() would split them at the dot.
    std::array<std::uint8_t, 11> dot{};
    dot.fill(' ');
    dot[0] = '.';
    std::copy(dot.begin(), dot.end(), b.begin() + static_cast<std::ptrdiff_t>(dir));
    b[dir + 11] = 0x10;
    b[dir + 26] = 2;
    std::array<std::uint8_t, 11> dotdot = dot;
    dotdot[1] = '.';
    std::copy(dotdot.begin(), dotdot.end(), b.begin() + static_cast<std::ptrdiff_t>(dir + 32));
    b[dir + 32 + 11] = 0x10;
    const auto inner = k5000::test::rawName("INNER.KA1");
    std::copy(inner.begin(), inner.end(), b.begin() + static_cast<std::ptrdiff_t>(dir + 64));
    b[dir + 64 + 11] = 0x20;
    b[dir + 64 + 26] = 5;
    b[dir + 64 + 28] = 100;

    ParseResult parsed = parse(b);
    REQUIRE(parsed.usable);
    const FileEntry* sub = find(parsed.image, "SUB");
    REQUIRE(sub != nullptr);
    CHECK(sub->directory);
    CHECK_FALSE(sub->extractable());
    const FileEntry* innerFile = find(parsed.image, "SUB/INNER.KA1");
    REQUIRE(innerFile != nullptr);
    CHECK(readFile(b, *innerFile) == patternBytes(100, 2));

    // Now let SUB contain itself under another name: the loop must stop.
    const auto self = k5000::test::rawName("SELF");
    std::copy(self.begin(), self.end(), b.begin() + static_cast<std::ptrdiff_t>(dir + 96));
    b[dir + 96 + 11] = 0x10;
    b[dir + 96 + 26] = 2;
    parsed = parse(b);
    REQUIRE(parsed.usable);
    const FileEntry* loop = find(parsed.image, "SUB/SELF");
    REQUIRE(loop != nullptr);
    CHECK(hasCode(*loop, DiagnosticCode::ImageClusterCrossLinked));
}

TEST_CASE("random damage never crashes the reader", "[fat12][fuzz]") {
    const auto base =
        makeImage({{"A.KAA", patternBytes(134660, 1), {}}, {"B.KA1", patternBytes(3000, 2), {}}}).bytes;
    std::uint32_t seed = 12345;
    const auto next = [&seed] {
        seed = seed * 1103515245u + 12345u;
        return seed >> 8;
    };
    for (int round = 0; round < 300; ++round) {
        std::vector<std::uint8_t> bytes = base;
        // Damage the system area (boot sector, FATs, root) where it matters.
        for (int i = 0; i < 20; ++i) {
            bytes[next() % kDataOffset] = static_cast<std::uint8_t>(next());
        }
        const ParseResult parsed = parse(bytes);
        for (const FileEntry& f : parsed.image.files) {
            const auto data = readFile(bytes, f);
            if (data) {
                CHECK(data->size() == f.size);
            }
        }
    }
}

TEST_CASE("an image made by mtools reads back file for file", "[fat12][mtools]") {
#if defined(_WIN32)
    SKIP("mtools is not used on Windows");
#else
    if (std::system("command -v mformat >/dev/null 2>&1 && command -v mcopy >/dev/null 2>&1") != 0) {
        SKIP("mtools is not installed - the independent cross-check did not run");
    }
    TempDir dir;
    const auto img = dir.path() / "MT.IMG";
    const std::string i = "-i '" + img.string() + "'";
    const auto write = [&dir](const std::string& name, const std::vector<std::uint8_t>& data) {
        std::ofstream(dir.path() / name, std::ios::binary)
            .write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        return (dir.path() / name).string();
    };
    const auto bank = patternBytes(134660, 9);
    const auto small = patternBytes(254, 8);
    const auto mid = patternBytes(5000, 7);
    const auto big = patternBytes(20000, 6);
    const auto run = [](const std::string& command) {
        REQUIRE(std::system((command + " >/dev/null 2>&1").c_str()) == 0);
    };

    run("mformat -C -f 1440 -v K5000 " + i + " ::");
    run("mcopy " + i + " '" + write("bank.kaa", bank) + "' ::BANKA.KAA");
    run("mcopy " + i + " '" + write("small.ka1", small) + "' ::SMALL.KA1");
    run("mcopy " + i + " '" + write("mid.ka1", mid) + "' ::MID.KA1");
    // Delete the small file and add a large one: it fills the hole first and
    // continues elsewhere, so it is fragmented the way a real disk is.
    run("mdel " + i + " ::SMALL.KA1");
    run("mcopy " + i + " '" + write("big.kra", big) + "' ::BIG.KRA");
    run("mmd " + i + " ::SUB");
    run("mcopy " + i + " '" + write("inner.ka1", small) + "' ::SUB/INNER.KA1");

    std::ifstream in(img, std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                          std::istreambuf_iterator<char>());
    const ParseResult parsed = parse(bytes);
    REQUIRE(parsed.usable);
    INFO(parsed.image.diagnostics.size());
    CHECK(parsed.image.validationState == ValidationState::Valid);
    CHECK(parsed.image.volumeLabel == "K5000");
    CHECK(find(parsed.image, "SMALL.KA1") == nullptr);
    CHECK(readFile(bytes, *find(parsed.image, "BANKA.KAA")) == bank);
    CHECK(readFile(bytes, *find(parsed.image, "MID.KA1")) == mid);
    const FileEntry* bigFile = find(parsed.image, "BIG.KRA");
    REQUIRE(bigFile != nullptr);
    CHECK(bigFile->fragmented);
    CHECK(readFile(bytes, *bigFile) == big);
    CHECK(readFile(bytes, *find(parsed.image, "SUB/INNER.KA1")) == small);

    // Free space agrees with what mtools itself reports.
    const auto report = dir.path() / "free.txt";
    // Not through run(): its trailing redirect would swallow the listing.
    REQUIRE(std::system(("mdir " + i + " :: > '" + report.string() + "' 2>/dev/null").c_str()) == 0);
    std::ifstream text(report);
    const std::string all((std::istreambuf_iterator<char>(text)), std::istreambuf_iterator<char>());
    const auto at = all.find("bytes free");
    REQUIRE(at != std::string::npos);
    std::string digits;
    for (std::size_t p = all.rfind('\n', at) + 1; p < at; ++p) {
        if (all[p] >= '0' && all[p] <= '9') {
            digits.push_back(all[p]);
        }
    }
    CHECK(std::stoull(digits) == parsed.image.freeBytes());
#endif
}

// --- opening and extracting through the library layer -----------------------

#include "k5000/library/DiskImage.h"

TEST_CASE("Extract All copies every file byte-exact and never overwrites", "[fat12][extract]") {
    using namespace k5000::library;
    TempDir dir;
    const auto bank = patternBytes(134660, 1);
    const auto single = patternBytes(1060, 2);
    auto built = makeImage(
        {{"BANKA.KAA", bank, {}}, {"BASS.KA1", single, {}}, {"BROKEN.KA1", patternBytes(900, 3), {}}});
    const auto brokenStart = static_cast<std::uint16_t>(built.bytes[built.entryOffsets[2] + 26] |
                                                        (built.bytes[built.entryOffsets[2] + 27] << 8));
    setFat(built.bytes, brokenStart, 0x000); // BROKEN runs into a free cluster
    {
        std::ofstream out(dir.path() / "DISK.IMG", std::ios::binary);
        out.write(reinterpret_cast<const char*>(built.bytes.data()),
                  static_cast<std::streamsize>(built.bytes.size()));
    }
    const auto imageBefore = k5000::test::readAll(dir.path() / "DISK.IMG");

    const OpenedImage opened = openImage(dir.path() / "DISK.IMG");
    REQUIRE(opened.usable);
    std::filesystem::create_directory(dir.path() / "out");
    const auto results = extractAllImageFiles(opened, dir.path() / "out");
    REQUIRE(results.size() == 3);
    CHECK(results[0].ok());
    CHECK(results[1].ok());
    CHECK(results[2].outcome == ExportOutcome::NotExportable);
    CHECK(results[2].message.find("free cluster") != std::string::npos);
    CHECK(k5000::test::readAll(dir.path() / "out/BANKA.KAA") == bank);
    CHECK(k5000::test::readAll(dir.path() / "out/BASS.KA1") == single);
    CHECK_FALSE(std::filesystem::exists(dir.path() / "out/BROKEN.KA1"));
    CHECK(std::distance(std::filesystem::directory_iterator(dir.path() / "out"), {}) == 2); // no temporaries

    // Again into the same folder: everything is refused, nothing changes.
    const auto again = extractAllImageFiles(opened, dir.path() / "out");
    CHECK(again[0].outcome == ExportOutcome::TargetExists);
    CHECK(again[1].outcome == ExportOutcome::TargetExists);
    CHECK(k5000::test::readAll(dir.path() / "out/BASS.KA1") == single);

    // The image itself was only read.
    CHECK(k5000::test::readAll(dir.path() / "DISK.IMG") == imageBefore);
}

TEST_CASE("opening refuses files that cannot be a floppy image", "[fat12][errors]") {
    using namespace k5000::library;
    TempDir dir;
    const auto small = dir.write("small.img", std::vector<std::uint8_t>(1000, 0));
    const auto huge = dir.write("huge.img", std::vector<std::uint8_t>(3 * kImageSize, 0));
    CHECK_FALSE(openImage(small).usable);
    CHECK_FALSE(openImage(small).message.empty());
    const OpenedImage tooBig = openImage(huge);
    CHECK_FALSE(tooBig.usable);
    CHECK(tooBig.bytes.empty()); // not even read
    CHECK_FALSE(openImage(dir.path() / "absent.img").usable);
}

// --- Regressions from the independent review of PR 6 ------------------------

namespace {

void writeEntry(std::vector<std::uint8_t>& b, std::size_t at, const std::string& name,
                std::uint8_t attributes, std::uint16_t start, std::uint32_t size) {
    const auto raw = k5000::test::rawName(name);
    std::copy(raw.begin(), raw.end(), b.begin() + static_cast<std::ptrdiff_t>(at));
    b[at + 11] = attributes;
    b[at + 26] = static_cast<std::uint8_t>(start & 0xFF);
    b[at + 27] = static_cast<std::uint8_t>(start >> 8);
    for (int i = 0; i < 4; ++i) {
        b[at + 28 + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(size >> (8 * i));
    }
}

/// An empty image with a fresh root, so entries can be placed by hand.
std::vector<std::uint8_t> emptyImage() {
    return makeImage({}, "").bytes;
}

} // namespace

TEST_CASE("a crafted image cannot make the reader do more than one step per cluster", "[fat12][review]") {
    // Review P0: one directory spanning every cluster, filled with 45,552
    // entries that all start at cluster 2. The old reader followed the full
    // chain for each and logged one diagnostic per shared cluster: hundreds of
    // millions of entries, out of memory.
    std::vector<std::uint8_t> b = emptyImage();
    writeEntry(b, kRootOffset, "D", 0x10, 2, 0);
    for (std::uint16_t c = kFirstCluster; c <= kLastCluster; ++c) {
        setFat(b, c, c == kLastCluster ? 0xFFF : static_cast<std::uint16_t>(c + 1));
        for (std::size_t e = 0; e < kClusterSize / kDirEntrySize; ++e) {
            writeEntry(b, clusterOffset(c) + e * kDirEntrySize, "F" + std::to_string(e) + ".KA1", 0x20, 2,
                       512);
        }
    }

    const ParseResult parsed = parse(b);
    REQUIRE(parsed.usable);
    const Image& image = parsed.image;
    CHECK(image.files.size() == 1 + 2847 * 16);
    std::size_t diagnostics = image.diagnostics.size();
    for (const FileEntry& f : image.files) {
        diagnostics += f.diagnostics.size();
        CHECK_FALSE(f.extractable());
    }
    // Bounded by the number of entries, not entries x chain length.
    CHECK(diagnostics < 4 * image.files.size());
    CHECK(image.files.front().diagnostics.size() <= 9); // D: capped cross-link reports
}

TEST_CASE("files read from a directory found cross-linked later are not offered", "[fat12][review]") {
    // Review P2: D's clusters turned out to be file G's data too, but D/F1 had
    // already been read and stayed extractable.
    std::vector<std::uint8_t> b = emptyImage();
    writeEntry(b, kRootOffset, "D", 0x10, 10, 0);
    writeEntry(b, kRootOffset + 32, "G.KA1", 0x20, 10, 512);
    setFat(b, 10, 0xFFF);
    writeEntry(b, clusterOffset(10), "F1.KA1", 0x20, 11, 100);
    setFat(b, 11, 0xFFF);

    const ParseResult parsed = parse(b);
    REQUIRE(parsed.usable);
    CHECK_FALSE(find(parsed.image, "D")->extractable());
    CHECK_FALSE(find(parsed.image, "G.KA1")->extractable());
    const FileEntry* f1 = find(parsed.image, "D/F1.KA1");
    REQUIRE(f1 != nullptr);
    CHECK(f1->state == ValidationState::StructurallyAmbiguous);
    CHECK_FALSE(f1->extractable());
}

TEST_CASE("the end marker ends a directory across all of its clusters", "[fat12][review]") {
    // Review P2: a 0x00 entry stopped only the current cluster of a
    // multi-cluster directory; stale entries in the next one were listed.
    std::vector<std::uint8_t> b = emptyImage();
    writeEntry(b, kRootOffset, "D", 0x10, 10, 0);
    setFat(b, 10, 11);
    setFat(b, 11, 0xFFF);
    writeEntry(b, clusterOffset(10), "LIVE.KA1", 0x20, 20, 10);
    setFat(b, 20, 0xFFF);
    b[clusterOffset(10) + 32] = 0x00; // end marker after LIVE
    writeEntry(b, clusterOffset(11), "STALE.KA1", 0x20, 21, 10);
    setFat(b, 21, 0xFFF);

    const ParseResult parsed = parse(b);
    REQUIRE(parsed.usable);
    CHECK(find(parsed.image, "D/LIVE.KA1") != nullptr);
    CHECK(find(parsed.image, "D/STALE.KA1") == nullptr);
}

TEST_CASE("directories nested deeper than the limit are reported, not followed", "[fat12][review]") {
    // Review P3: the depth limit was untested.
    std::vector<std::uint8_t> b = emptyImage();
    const int levels = kMaxDirectoryDepth + 2;
    writeEntry(b, kRootOffset, "D0", 0x10, 10, 0);
    for (int i = 0; i < levels; ++i) {
        const auto cluster = static_cast<std::uint16_t>(10 + i);
        setFat(b, cluster, 0xFFF);
        if (i + 1 < levels) {
            writeEntry(b, clusterOffset(cluster), "D" + std::to_string(i + 1), 0x10,
                       static_cast<std::uint16_t>(cluster + 1), 0);
        } else {
            writeEntry(b, clusterOffset(cluster), "DEEP.KA1", 0x20, 100, 10);
            setFat(b, 100, 0xFFF);
        }
    }

    const ParseResult parsed = parse(b);
    REQUIRE(parsed.usable);
    std::size_t tooDeep = 0;
    for (const FileEntry& f : parsed.image.files) {
        tooDeep += hasCode(f, DiagnosticCode::ImageDirectoryTooDeep) ? 1 : 0;
        CHECK(f.path.find("DEEP.KA1") == std::string::npos); // never reached
    }
    CHECK(tooDeep == 1);
}

TEST_CASE("extraction needs an existing destination and creates only the image's folders",
          "[fat12][review]") {
    // Review P3: folders were created before a write that could be refused.
    // (The clean-up after a failed write needs a failing disk to test; what
    // is tested here is that nothing is created outside a refusal's reach.)
    using namespace k5000::library;
    TempDir dir;
    std::vector<std::uint8_t> b = emptyImage();
    writeEntry(b, kRootOffset, "SUB", 0x10, 10, 0);
    setFat(b, 10, 0xFFF);
    writeEntry(b, clusterOffset(10), "A.KA1", 0x20, 11, 10);
    setFat(b, 11, 0xFFF);
    {
        std::ofstream out(dir.path() / "X.IMG", std::ios::binary);
        out.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
    }
    const OpenedImage opened = openImage(dir.path() / "X.IMG");
    REQUIRE(opened.usable);
    std::filesystem::create_directory(dir.path() / "out");
    // Make the write fail: a directory already sits where the file would go.
    std::filesystem::create_directories(dir.path() / "blocked/SUB/A.KA1");
    std::filesystem::create_directory(dir.path() / "fresh");

    const auto refused = extractAllImageFiles(opened, dir.path() / "blocked");
    CHECK_FALSE(refused.front().ok());
    const auto fine = extractAllImageFiles(opened, dir.path() / "fresh");
    CHECK(fine.front().ok());

    // Now a refusal inside a folder that this extraction had to create.
    std::filesystem::create_directory(dir.path() / "nowhere");
    const auto results =
        extractImageFiles(opened, {&opened.image.files.back()}, dir.path() / "nowhere/missing", true);
    CHECK(results.front().outcome == ExportOutcome::DirectoryMissing);
    CHECK_FALSE(std::filesystem::exists(dir.path() / "nowhere/missing/SUB"));
}
