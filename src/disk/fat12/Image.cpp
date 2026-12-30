#include "k5000/fat12/Image.h"

#include <algorithm>
#include <set>

namespace k5000::fat12 {
namespace {

constexpr std::string_view kFormat = "IMG";

constexpr std::uint16_t kFatFree = 0x000;
constexpr std::uint16_t kFatBad = 0xFF7;
constexpr std::uint16_t kFatEndMin = 0xFF8;

constexpr std::uint8_t kAttrVolume = 0x08;
constexpr std::uint8_t kAttrDirectory = 0x10;
constexpr std::uint8_t kAttrLongName = 0x0F;

Diagnostic makeDiagnostic(DiagnosticCode code, ValidationState severity,
                          std::optional<std::size_t> offset = std::nullopt,
                          std::optional<std::int64_t> expected = std::nullopt,
                          std::optional<std::int64_t> actual = std::nullopt, std::string detail = {}) {
    Diagnostic d;
    d.code = code;
    d.severity = severity;
    d.format = kFormat;
    d.offset = offset;
    d.expected = expected;
    d.actual = actual;
    d.detail = std::move(detail);
    return d;
}

std::uint16_t le16(std::span<const std::uint8_t> b, std::size_t at) {
    return static_cast<std::uint16_t>(b[at] | (b[at + 1] << 8));
}

std::uint32_t le32(std::span<const std::uint8_t> b, std::size_t at) {
    return static_cast<std::uint32_t>(b[at]) | (static_cast<std::uint32_t>(b[at + 1]) << 8) |
           (static_cast<std::uint32_t>(b[at + 2]) << 16) | (static_cast<std::uint32_t>(b[at + 3]) << 24);
}

bool isValidCluster(std::uint16_t value) noexcept {
    return value >= kFirstCluster && value <= kLastCluster;
}

/// 8.3 name for display. Trailing spaces removed, invalid bytes shown as '?'.
std::string displayName(const std::array<std::uint8_t, 11>& raw, bool& valid) {
    valid = true;
    const auto part = [&](std::size_t from, std::size_t length) {
        std::string text;
        for (std::size_t i = from; i < from + length; ++i) {
            std::uint8_t c = raw[i];
            if (i == 0 && c == 0x05) {
                c = 0xE5; // escaped first character
            }
            const bool bad = c < 0x20 || c == '"' || c == '*' || c == '+' || c == ',' || c == '/' ||
                             c == ':' || c == ';' || c == '<' || c == '=' || c == '>' || c == '?' ||
                             c == '[' || c == '\\' || c == ']' || c == '|' || c == 0x7F ||
                             (c >= 'a' && c <= 'z');
            if (bad) {
                valid = false;
            }
            text.push_back((c >= 0x20 && c <= 0x7E && !bad) ? static_cast<char>(c) : '?');
        }
        while (!text.empty() && text.back() == ' ') {
            text.pop_back();
        }
        return text;
    };
    std::string base = part(0, 8);
    const std::string ext = part(8, 3);
    if (base.empty()) {
        valid = false;
        base = "?";
    }
    return ext.empty() ? base : base + "." + ext;
}

/// Cross-link diagnostics kept per file; beyond this, one summary line.
constexpr std::size_t kMaxCrossLinkReports = 8;

struct Reader {
    Reader(std::span<const std::uint8_t> imageBytes, std::span<const std::uint8_t> firstFat,
           std::span<const std::uint8_t> secondFat, Image& target)
        : bytes(imageBytes), fat1(firstFat), fat2(secondFat), image(target) {}

    std::span<const std::uint8_t> bytes;
    std::span<const std::uint8_t> fat1;
    std::span<const std::uint8_t> fat2;
    Image& image;

    static constexpr std::size_t kNoOwner = static_cast<std::size_t>(-1);
    /// cluster -> index into image.files of the file whose chain reached it
    /// first. Every cluster is claimed at most once, so walking all chains
    /// costs at most one step per cluster plus one per directory entry - no
    /// crafted image can make the reader do more than that.
    std::vector<std::size_t> owner = std::vector<std::size_t>(kLastCluster + 1, kNoOwner);
    std::vector<std::size_t> crossLinkReports; ///< per file, how many cross-links were reported
    std::set<std::pair<std::size_t, std::size_t>> reportedPairs;
    std::size_t longNameEntries = 0;

    void mark(std::size_t index, const Diagnostic& d) {
        FileEntry& file = image.files[index];
        file.diagnostics.push_back(d);
        file.state = worst(file.state, d.severity);
    }

    void markCrossLink(std::size_t a, std::size_t b, std::uint16_t cluster) {
        if (!reportedPairs.insert({std::min(a, b), std::max(a, b)}).second) {
            return;
        }
        for (const auto& [self, other] : {std::pair{a, b}, std::pair{b, a}}) {
            crossLinkReports.resize(image.files.size(), 0);
            std::size_t& count = crossLinkReports[self];
            ++count;
            if (count <= kMaxCrossLinkReports) {
                mark(self, makeDiagnostic(DiagnosticCode::ImageClusterCrossLinked, ValidationState::Malformed,
                                          clusterOffset(cluster), std::nullopt, cluster,
                                          image.files[self].path + " and " + image.files[other].path));
            } else if (count == kMaxCrossLinkReports + 1) {
                mark(self,
                     makeDiagnostic(DiagnosticCode::ImageClusterCrossLinked, ValidationState::Malformed,
                                    std::nullopt, std::nullopt, std::nullopt,
                                    image.files[self].path + " shares clusters with further files as well"));
            }
        }
    }

    /// Follow the file's chain in FAT 1, claiming each cluster. Stops at the
    /// end marker, at the first problem, or at a cluster another file already
    /// owns (a cross-link: both are marked, and the rest of that chain is
    /// someone else's). Clusters along the walked path are compared with FAT 2.
    void resolveChain(std::size_t index) {
        FileEntry& file = image.files[index];
        if (file.startCluster == 0) {
            // An empty file owns no cluster. A directory must own at least one.
            if (file.directory || file.size != 0) {
                mark(index, makeDiagnostic(file.directory ? DiagnosticCode::ImageDirectoryEntryInvalid
                                                          : DiagnosticCode::ImageClusterChainTooShort,
                                           ValidationState::Malformed, file.entryOffset,
                                           static_cast<std::int64_t>(file.size), 0, file.path));
            }
            return;
        }

        const auto problem = [&](DiagnosticCode code, std::uint16_t at) {
            mark(index, makeDiagnostic(code, ValidationState::Malformed, file.entryOffset, std::nullopt, at,
                                       image.files[index].path));
        };
        std::vector<std::uint16_t> clusters;
        bool copiesDiffer = false;
        std::uint16_t current = file.startCluster;
        while (true) {
            if (!isValidCluster(current)) {
                problem(DiagnosticCode::ImageClusterOutOfRange, current);
                break;
            }
            const std::size_t holder = owner[current];
            if (holder == index) {
                problem(DiagnosticCode::ImageClusterChainLoop, current);
                break;
            }
            if (holder != kNoOwner) {
                markCrossLink(index, holder, current);
                break;
            }
            owner[current] = index;
            clusters.push_back(current);
            const std::uint16_t next = fatEntry(fat1, current);
            if (next != fatEntry(fat2, current)) {
                copiesDiffer = true;
            }
            if (next >= kFatEndMin) {
                break;
            }
            if (next == kFatFree) {
                problem(DiagnosticCode::ImageFreeClusterInChain, current);
                break;
            }
            if (next == kFatBad) {
                problem(DiagnosticCode::ImageBadClusterInChain, current);
                break;
            }
            current = next;
        }

        FileEntry& stored = image.files[index];
        stored.clusters = std::move(clusters);
        if (copiesDiffer) {
            // Two copies that disagree about this chain leave no way to tell
            // which bytes belong to the file.
            mark(index,
                 makeDiagnostic(DiagnosticCode::ImageFatCopiesDiffer, ValidationState::StructurallyAmbiguous,
                                stored.entryOffset, std::nullopt, std::nullopt, stored.path));
        }
        for (std::size_t i = 1; i < stored.clusters.size(); ++i) {
            if (stored.clusters[i] != stored.clusters[i - 1] + 1) {
                stored.fragmented = true;
                break;
            }
        }
        if (!stored.directory && stored.state == ValidationState::Valid) {
            const std::size_t needed =
                (static_cast<std::size_t>(stored.size) + kClusterSize - 1) / kClusterSize;
            if (stored.clusters.size() < needed) {
                mark(index,
                     makeDiagnostic(DiagnosticCode::ImageClusterChainTooShort, ValidationState::Truncated,
                                    stored.entryOffset, static_cast<std::int64_t>(needed),
                                    static_cast<std::int64_t>(stored.clusters.size()), stored.path));
            } else if (stored.clusters.size() > needed) {
                mark(index, makeDiagnostic(DiagnosticCode::ImageClusterChainTooLong,
                                           ValidationState::UnsupportedVariant, stored.entryOffset,
                                           static_cast<std::int64_t>(needed),
                                           static_cast<std::int64_t>(stored.clusters.size()), stored.path));
            }
        }
    }

    /// Read the 32-byte entries in `region` (one directory cluster, or the
    /// whole root), found at `regionOffset` in the image. Returns true when it
    /// met the end marker: no entry follows it, in this cluster or any later
    /// cluster of the same directory.
    bool readEntries(std::span<const std::uint8_t> region, std::size_t regionOffset,
                     const std::string& prefix, int depth, bool root, std::size_t parent) {
        for (std::size_t at = 0; at + kDirEntrySize <= region.size(); at += kDirEntrySize) {
            const auto entry = region.subspan(at, kDirEntrySize);
            const std::uint8_t first = entry[0];
            if (first == 0x00) {
                return true; // end of directory
            }
            if (first == 0xE5) {
                continue; // deleted
            }
            const std::uint8_t attributes = entry[11];
            if ((attributes & 0x3F) == kAttrLongName) {
                ++longNameEntries;
                continue;
            }
            if ((attributes & kAttrVolume) != 0) {
                if (root && image.volumeLabel.empty()) {
                    std::string label;
                    for (std::size_t i = 0; i < 11; ++i) {
                        const std::uint8_t c = entry[i];
                        label.push_back((c >= 0x20 && c <= 0x7E) ? static_cast<char>(c) : '?');
                    }
                    while (!label.empty() && label.back() == ' ') {
                        label.pop_back();
                    }
                    image.volumeLabel = label;
                }
                continue;
            }

            FileEntry file;
            std::copy(entry.begin(), entry.begin() + 11, file.rawName.begin());
            if (file.rawName[0] == '.' && !root) {
                continue; // "." and ".." of a subdirectory
            }
            bool nameValid = true;
            file.name = displayName(file.rawName, nameValid);
            file.path = prefix + file.name;
            file.attributes = attributes;
            file.directory = (attributes & kAttrDirectory) != 0;
            file.rawTime = le16(entry, 22);
            file.rawDate = le16(entry, 24);
            file.startCluster = le16(entry, 26);
            file.size = le32(entry, 28);
            file.entryOffset = regionOffset + at;
            file.parent = parent;
            const std::size_t index = image.files.size();
            image.files.push_back(std::move(file));

            if (!nameValid) {
                mark(index, makeDiagnostic(DiagnosticCode::ImageDirectoryEntryInvalid,
                                           ValidationState::UnsupportedVariant,
                                           image.files[index].entryOffset, std::nullopt, std::nullopt,
                                           image.files[index].path + ": name is not a valid 8.3 name"));
            }
            if (le16(entry, 20) != 0) {
                mark(index,
                     makeDiagnostic(DiagnosticCode::ImageDirectoryEntryInvalid, ValidationState::Malformed,
                                    image.files[index].entryOffset, 0, le16(entry, 20),
                                    image.files[index].path + ": high cluster word set on a FAT12 volume"));
            }
            resolveChain(index);

            const FileEntry& stored = image.files[index];
            if (stored.directory && stored.state == ValidationState::Valid && !stored.clusters.empty()) {
                if (depth >= kMaxDirectoryDepth) {
                    mark(index,
                         makeDiagnostic(DiagnosticCode::ImageDirectoryTooDeep, ValidationState::Malformed,
                                        stored.entryOffset, kMaxDirectoryDepth, depth + 1, stored.path));
                    continue;
                }
                // A directory cluster reached again would already be owned, so
                // it is reported as a cross-link above; no loop can get here.
                const std::vector<std::uint16_t> clusters = stored.clusters; // `stored` may move below
                const std::string childPrefix = stored.path + "/";
                for (const std::uint16_t cluster : clusters) {
                    if (readEntries(bytes.subspan(clusterOffset(cluster), kClusterSize),
                                    clusterOffset(cluster), childPrefix, depth + 1, false, index)) {
                        break;
                    }
                }
            }
        }
        return false;
    }

    /// A directory found faulty - possibly only after its contents were read,
    /// when a later entry claimed one of its clusters - makes everything read
    /// from it a guess. Parents precede their children in `files`.
    void distrustChildrenOfFaultyDirectories() {
        for (std::size_t i = 0; i < image.files.size(); ++i) {
            FileEntry& file = image.files[i];
            if (file.parent == kNoParent) {
                continue;
            }
            const FileEntry& parent = image.files[file.parent];
            if (parent.state != ValidationState::Valid) {
                const Diagnostic d =
                    makeDiagnostic(DiagnosticCode::ImageDirectoryEntryInvalid,
                                   ValidationState::StructurallyAmbiguous, file.entryOffset, std::nullopt,
                                   std::nullopt, file.path + ": the directory it was read from is damaged");
                file.diagnostics.push_back(d);
                file.state = worst(file.state, d.severity);
            }
        }
    }
};

} // namespace

std::uint16_t fatEntry(std::span<const std::uint8_t> fat, std::uint16_t cluster) noexcept {
    const std::size_t at = static_cast<std::size_t>(cluster) * 3 / 2;
    if (at + 1 >= fat.size()) {
        return kFatBad; // outside the table: treat as unusable, never read past it
    }
    if ((cluster & 1) == 0) {
        return static_cast<std::uint16_t>(fat[at] | ((fat[at + 1] & 0x0F) << 8));
    }
    return static_cast<std::uint16_t>((fat[at] >> 4) | (fat[at + 1] << 4));
}

ParseResult parse(std::span<const std::uint8_t> bytes) {
    ParseResult result;
    Image& image = result.image;
    DiagnosticSink sink;

    const auto finish = [&] {
        image.validationState = sink.state();
        for (const FileEntry& file : image.files) {
            image.validationState = worst(image.validationState, file.state);
        }
        image.diagnostics = sink.entries();
        return result;
    };

    if (bytes.size() != kImageSize) {
        sink.add(makeDiagnostic(DiagnosticCode::ImageUnexpectedSize, ValidationState::Malformed, std::nullopt,
                                static_cast<std::int64_t>(kImageSize),
                                static_cast<std::int64_t>(bytes.size())));
        return finish();
    }

    // --- boot sector / BPB -------------------------------------------------
    struct Field {
        std::size_t offset;
        std::size_t width;
        std::uint32_t expected;
        const char* name;
    };
    static constexpr std::array<Field, 9> kFields{{{0x0B, 2, kSectorSize, "bytes per sector"},
                                                   {0x0D, 1, 1, "sectors per cluster"},
                                                   {0x0E, 2, kReservedSectors, "reserved sectors"},
                                                   {0x10, 1, kFatCount, "number of FATs"},
                                                   {0x11, 2, kRootEntries, "root directory entries"},
                                                   {0x13, 2, kTotalSectors, "total sectors"},
                                                   {0x16, 2, kSectorsPerFat, "sectors per FAT"},
                                                   {0x18, 2, 18, "sectors per track"},
                                                   {0x1A, 2, 2, "heads"}}};
    bool geometryOk = true;
    for (const Field& field : kFields) {
        const std::uint32_t actual = field.width == 1 ? bytes[field.offset] : le16(bytes, field.offset);
        if (actual != field.expected) {
            geometryOk = false;
            sink.add(makeDiagnostic(DiagnosticCode::ImageGeometryNotSupported,
                                    ValidationState::UnsupportedVariant, field.offset, field.expected, actual,
                                    field.name));
        }
    }
    if (!geometryOk) {
        // Not guessed: an image that describes another layout is not read.
        return finish();
    }
    if (bytes[510] != 0x55 || bytes[511] != 0xAA) {
        // Reported, not fatal: the layout fields above already identify the
        // format, and some formatters leave the signature out.
        sink.add(makeDiagnostic(DiagnosticCode::ImageBootSignatureMissing,
                                ValidationState::UnsupportedVariant, 510, 0xAA55, le16(bytes, 510)));
    }
    const std::uint8_t media = bytes[0x15];
    if (media != kMediaDescriptor) {
        sink.add(makeDiagnostic(DiagnosticCode::ImageGeometryNotSupported,
                                ValidationState::UnsupportedVariant, 0x15, kMediaDescriptor, media,
                                "media descriptor"));
    }

    // --- FATs ----------------------------------------------------------------
    const std::size_t fatBytes = kSectorsPerFat * kSectorSize;
    const auto fat1 = bytes.subspan(kReservedSectors * kSectorSize, fatBytes);
    const auto fat2 = bytes.subspan((kReservedSectors + kSectorsPerFat) * kSectorSize, fatBytes);
    if (fat1[0] != media) {
        sink.add(makeDiagnostic(DiagnosticCode::ImageMediaDescriptorMismatch,
                                ValidationState::UnsupportedVariant, kReservedSectors * kSectorSize, media,
                                fat1[0]));
    }
    // Compare the entries that describe clusters; trailing bytes of the FAT
    // sectors beyond the last cluster carry no meaning.
    for (std::uint16_t cluster = kFirstCluster; cluster <= kLastCluster; ++cluster) {
        if (fatEntry(fat1, cluster) != fatEntry(fat2, cluster)) {
            image.fatCopiesMatch = false;
            break;
        }
    }
    if (!image.fatCopiesMatch) {
        sink.add(makeDiagnostic(DiagnosticCode::ImageFatCopiesDiffer, ValidationState::UnsupportedVariant,
                                (kReservedSectors + kSectorsPerFat) * kSectorSize, std::nullopt, std::nullopt,
                                "FAT 1 is used; files whose chains differ are not offered for extraction"));
    }

    // --- directories -----------------------------------------------------------
    Reader reader(bytes, fat1, fat2, image);
    reader.readEntries(bytes.subspan(kRootOffset, kRootEntries * kDirEntrySize), kRootOffset, "", 0, true,
                       kNoParent);
    reader.distrustChildrenOfFaultyDirectories();
    result.usable = true;

    if (reader.longNameEntries != 0) {
        sink.add(makeDiagnostic(DiagnosticCode::ImageLongFileNamesIgnored, ValidationState::Valid,
                                std::nullopt, std::nullopt,
                                static_cast<std::int64_t>(reader.longNameEntries)));
    }

    // --- space -------------------------------------------------------------------
    for (std::uint16_t cluster = kFirstCluster; cluster <= kLastCluster; ++cluster) {
        const std::uint16_t value = fatEntry(fat1, cluster);
        if (value == kFatFree) {
            ++image.freeClusters;
        } else if (value == kFatBad) {
            ++image.badClusters;
        } else if (reader.owner[cluster] == Reader::kNoOwner) {
            ++image.lostClusters;
        }
    }
    if (image.lostClusters != 0) {
        // Harmless for reading - allocated space nobody uses - but worth saying.
        sink.add(makeDiagnostic(DiagnosticCode::ImageLostClusters, ValidationState::Valid, std::nullopt, 0,
                                static_cast<std::int64_t>(image.lostClusters)));
    }
    return finish();
}

std::optional<std::vector<std::uint8_t>> readFile(std::span<const std::uint8_t> bytes,
                                                  const FileEntry& file) {
    if (!file.extractable() || bytes.size() != kImageSize) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> data;
    data.reserve(file.size);
    std::size_t remaining = file.size;
    for (const std::uint16_t cluster : file.clusters) {
        if (remaining == 0) {
            break;
        }
        const std::size_t take = std::min(remaining, kClusterSize);
        const auto part = bytes.subspan(clusterOffset(cluster), take);
        data.insert(data.end(), part.begin(), part.end());
        remaining -= take;
    }
    if (data.size() != file.size) {
        return std::nullopt;
    }
    return data;
}

const FormatSupport& support() noexcept {
    static const FormatSupport descriptor{
        "IMG",
        VerificationLevel::GoldenTested,
        "FAT12 reading implemented from the public FAT specification and cross-checked against mtools on "
        "synthetic images in the unit tests. Corpus run 2026-12-18: all 15 corpus images read with the "
        "standard layout, 1061 files identical to mtools, asserted by the corpus-gated golden tests in "
        "tests/golden. Those tests skip where no corpus is configured, so public CI does not re-establish "
        "this level.",
        VerificationLevel::Experimental,
        "Images are built from a model and read back by this reader before they are written; the unit tests "
        "also check them with fsck.fat (dosfstools) and mtools. Corpus run 2026-12-18: the 6 editable corpus "
        "images rebuild without loss. Not yet tested on a Gotek with a K5000, so writing stays off until the "
        "user enables it (decision Q4).",
        VerificationLevel::Unsupported,
        "Extraction is a byte-exact copy, reported under parsing."};
    return descriptor;
}

} // namespace k5000::fat12
