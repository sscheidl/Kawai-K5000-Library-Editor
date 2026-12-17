#include "k5000/fat12/Image.h"

#include <algorithm>
#include <map>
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

struct Reader {
    std::span<const std::uint8_t> bytes;
    std::span<const std::uint8_t> fat1;
    std::span<const std::uint8_t> fat2;
    Image& image;
    DiagnosticSink& sink;
    /// cluster -> index into image.files of the first file that claimed it
    std::map<std::uint16_t, std::size_t> owner;
    std::set<std::uint16_t> visitedDirectoryClusters;
    std::size_t longNameEntries = 0;

    /// Follow a chain in one FAT copy. Stops at the end marker or at the first
    /// problem, which is reported into `file`.
    std::vector<std::uint16_t> chain(std::span<const std::uint8_t> fat, std::uint16_t start, FileEntry* file,
                                     bool report) {
        std::vector<std::uint16_t> clusters;
        std::set<std::uint16_t> seen;
        std::uint16_t current = start;
        const auto problem = [&](DiagnosticCode code, std::optional<std::int64_t> actual) {
            if (report && file != nullptr) {
                const Diagnostic d = makeDiagnostic(code, ValidationState::Malformed, file->entryOffset,
                                                    std::nullopt, actual, file->path);
                file->diagnostics.push_back(d);
                file->state = worst(file->state, d.severity);
            }
        };
        while (true) {
            if (!isValidCluster(current)) {
                problem(DiagnosticCode::ImageClusterOutOfRange, current);
                break;
            }
            if (!seen.insert(current).second) {
                problem(DiagnosticCode::ImageClusterChainLoop, current);
                break;
            }
            clusters.push_back(current);
            const std::uint16_t next = fatEntry(fat, current);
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
        return clusters;
    }

    void claim(std::size_t index) {
        FileEntry& file = image.files[index];
        for (const std::uint16_t cluster : file.clusters) {
            const auto [it, fresh] = owner.emplace(cluster, index);
            if (!fresh) {
                FileEntry& other = image.files[it->second];
                const auto mark = [&](FileEntry& f, const std::string& with) {
                    const Diagnostic d = makeDiagnostic(DiagnosticCode::ImageClusterCrossLinked,
                                                        ValidationState::Malformed, clusterOffset(cluster),
                                                        std::nullopt, cluster, f.path + " and " + with);
                    f.diagnostics.push_back(d);
                    f.state = worst(f.state, d.severity);
                };
                mark(file, other.path);
                mark(other, file.path);
            }
        }
    }

    void resolveChain(std::size_t index) {
        FileEntry& file = image.files[index];
        if (file.startCluster == 0) {
            // An empty file owns no cluster. A directory must own at least one.
            if (file.directory || file.size != 0) {
                const Diagnostic d =
                    makeDiagnostic(file.directory ? DiagnosticCode::ImageDirectoryEntryInvalid
                                                  : DiagnosticCode::ImageClusterChainTooShort,
                                   ValidationState::Malformed, file.entryOffset,
                                   static_cast<std::int64_t>(file.size), 0, file.path);
                file.diagnostics.push_back(d);
                file.state = worst(file.state, d.severity);
            }
            return;
        }
        file.clusters = chain(fat1, file.startCluster, &file, true);
        if (!image.fatCopiesMatch) {
            // Two copies that disagree about this chain leave no way to tell
            // which bytes belong to the file.
            const auto other = chain(fat2, file.startCluster, nullptr, false);
            if (other != file.clusters) {
                const Diagnostic d = makeDiagnostic(DiagnosticCode::ImageFatCopiesDiffer,
                                                    ValidationState::StructurallyAmbiguous, file.entryOffset,
                                                    std::nullopt, std::nullopt, file.path);
                file.diagnostics.push_back(d);
                file.state = worst(file.state, d.severity);
            }
        }
        for (std::size_t i = 1; i < file.clusters.size(); ++i) {
            if (file.clusters[i] != file.clusters[i - 1] + 1) {
                file.fragmented = true;
                break;
            }
        }
        if (!file.directory && file.state == ValidationState::Valid) {
            const std::size_t needed =
                (static_cast<std::size_t>(file.size) + kClusterSize - 1) / kClusterSize;
            if (file.clusters.size() < needed) {
                const Diagnostic d =
                    makeDiagnostic(DiagnosticCode::ImageClusterChainTooShort, ValidationState::Truncated,
                                   file.entryOffset, static_cast<std::int64_t>(needed),
                                   static_cast<std::int64_t>(file.clusters.size()), file.path);
                file.diagnostics.push_back(d);
                file.state = worst(file.state, d.severity);
            } else if (file.clusters.size() > needed) {
                const Diagnostic d = makeDiagnostic(
                    DiagnosticCode::ImageClusterChainTooLong, ValidationState::UnsupportedVariant,
                    file.entryOffset, static_cast<std::int64_t>(needed),
                    static_cast<std::int64_t>(file.clusters.size()), file.path);
                file.diagnostics.push_back(d);
                file.state = worst(file.state, d.severity);
            }
        }
    }

    /// Read the 32-byte entries in `region` (a directory's bytes, found at
    /// `regionOffset` in the image).
    void readDirectory(std::span<const std::uint8_t> region, std::size_t regionOffset,
                       const std::string& prefix, int depth, bool root) {
        for (std::size_t at = 0; at + kDirEntrySize <= region.size(); at += kDirEntrySize) {
            const auto entry = region.subspan(at, kDirEntrySize);
            const std::uint8_t first = entry[0];
            if (first == 0x00) {
                return; // end of directory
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
            if (!nameValid) {
                const Diagnostic d =
                    makeDiagnostic(DiagnosticCode::ImageDirectoryEntryInvalid,
                                   ValidationState::UnsupportedVariant, file.entryOffset, std::nullopt,
                                   std::nullopt, file.path + ": name is not a valid 8.3 name");
                file.diagnostics.push_back(d);
                file.state = worst(file.state, d.severity);
            }
            if (le16(entry, 20) != 0) {
                const Diagnostic d = makeDiagnostic(
                    DiagnosticCode::ImageDirectoryEntryInvalid, ValidationState::Malformed, file.entryOffset,
                    0, le16(entry, 20), file.path + ": high cluster word set on a FAT12 volume");
                file.diagnostics.push_back(d);
                file.state = worst(file.state, d.severity);
            }

            const std::size_t index = image.files.size();
            image.files.push_back(std::move(file));
            resolveChain(index);
            claim(index);

            FileEntry& stored = image.files[index];
            if (stored.directory && stored.state == ValidationState::Valid && !stored.clusters.empty()) {
                if (depth >= kMaxDirectoryDepth ||
                    std::any_of(stored.clusters.begin(), stored.clusters.end(),
                                [this](std::uint16_t c) { return visitedDirectoryClusters.count(c) != 0; })) {
                    const Diagnostic d =
                        makeDiagnostic(DiagnosticCode::ImageDirectoryTooDeep, ValidationState::Malformed,
                                       stored.entryOffset, std::nullopt, std::nullopt, stored.path);
                    stored.diagnostics.push_back(d);
                    stored.state = worst(stored.state, d.severity);
                    continue;
                }
                const std::vector<std::uint16_t> clusters = stored.clusters; // `stored` may move below
                const std::string childPrefix = stored.path + "/";
                visitedDirectoryClusters.insert(clusters.begin(), clusters.end());
                for (const std::uint16_t cluster : clusters) {
                    readDirectory(bytes.subspan(clusterOffset(cluster), kClusterSize), clusterOffset(cluster),
                                  childPrefix, depth + 1, false);
                }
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
    Reader reader{bytes, fat1, fat2, image, sink, {}, {}, 0};
    reader.readDirectory(bytes.subspan(kRootOffset, kRootEntries * kDirEntrySize), kRootOffset, "", 0, true);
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
        } else if (reader.owner.count(cluster) == 0) {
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
        VerificationLevel::Experimental,
        "FAT12 reading implemented from the public FAT specification and cross-checked against mtools on "
        "synthetic images in the unit tests. Not yet run against the private corpus images.",
        VerificationLevel::Unsupported,
        "No image writer exists.",
        VerificationLevel::Unsupported,
        "Extraction is a byte-exact copy, reported under parsing."};
    return descriptor;
}

} // namespace k5000::fat12
