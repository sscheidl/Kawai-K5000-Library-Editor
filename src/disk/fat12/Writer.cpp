#include "k5000/fat12/Writer.h"

#include <algorithm>
#include <set>

namespace k5000::fat12 {
namespace {

void put16(std::vector<std::uint8_t>& b, std::size_t at, std::uint16_t v) {
    b[at] = static_cast<std::uint8_t>(v & 0xFF);
    b[at + 1] = static_cast<std::uint8_t>(v >> 8);
}

void put32(std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v) {
    for (std::size_t i = 0; i < 4; ++i) {
        b[at + i] = static_cast<std::uint8_t>(v >> (8 * i));
    }
}

std::uint16_t get16(std::span<const std::uint8_t> b, std::size_t at) {
    return static_cast<std::uint16_t>(b[at] | (b[at + 1] << 8));
}

void setFatEntry(std::vector<std::uint8_t>& b, std::size_t fatOffset, std::uint16_t cluster,
                 std::uint16_t value) {
    const std::size_t at = fatOffset + static_cast<std::size_t>(cluster) * 3 / 2;
    if ((cluster & 1) == 0) {
        b[at] = static_cast<std::uint8_t>(value & 0xFF);
        b[at + 1] = static_cast<std::uint8_t>((b[at + 1] & 0xF0) | ((value >> 8) & 0x0F));
    } else {
        b[at] = static_cast<std::uint8_t>((b[at] & 0x0F) | ((value << 4) & 0xF0));
        b[at + 1] = static_cast<std::uint8_t>(value >> 4);
    }
}

/// A boot sector like the one mkfs.fat writes for a 1.44 MB disk: standard
/// BPB, extended boot signature, "NO NAME" / "FAT12", a boot stub that just
/// halts, and the 0x55AA signature.
std::array<std::uint8_t, kSectorSize> freshBootSector(const std::optional<ShortName>& volumeLabel) {
    std::vector<std::uint8_t> b(kSectorSize, 0);
    b[0] = 0xEB;
    b[1] = 0x3C;
    b[2] = 0x90;
    const char oem[] = "K5000LIB";
    std::copy(oem, oem + 8, b.begin() + 3);
    put16(b, 0x0B, static_cast<std::uint16_t>(kSectorSize));
    b[0x0D] = 1;
    put16(b, 0x0E, static_cast<std::uint16_t>(kReservedSectors));
    b[0x10] = static_cast<std::uint8_t>(kFatCount);
    put16(b, 0x11, static_cast<std::uint16_t>(kRootEntries));
    put16(b, 0x13, static_cast<std::uint16_t>(kTotalSectors));
    b[0x15] = kMediaDescriptor;
    put16(b, 0x16, static_cast<std::uint16_t>(kSectorsPerFat));
    put16(b, 0x18, 18);
    put16(b, 0x1A, 2);
    b[0x24] = 0x00;             // drive number (floppy)
    b[0x26] = 0x29;             // extended boot signature
    put32(b, 0x27, 0x4B350000); // volume id: fixed, so building is deterministic
    // The boot sector's copy of the label must agree with the root's
    // (fsck.fat checks it).
    const char noName[] = "NO NAME    ";
    if (volumeLabel) {
        std::copy(volumeLabel->begin(), volumeLabel->end(), b.begin() + 0x2B);
    } else {
        std::copy(noName, noName + 11, b.begin() + 0x2B);
    }
    const char type[] = "FAT12   ";
    std::copy(type, type + 8, b.begin() + 0x36);
    // Boot code at 0x3E: cli; hlt; jmp back - not bootable, never executes data.
    b[0x3E] = 0xFA;
    b[0x3F] = 0xF4;
    b[0x40] = 0xEB;
    b[0x41] = 0xFD;
    b[510] = 0x55;
    b[511] = 0xAA;
    std::array<std::uint8_t, kSectorSize> sector{};
    std::copy(b.begin(), b.end(), sector.begin());
    return sector;
}

bool allowedInShortName(char c) {
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
        return true;
    }
    static const std::string specials = "!#$%&'()-@^_`{}~";
    return specials.find(c) != std::string::npos;
}

/// Mirrors the geometry check in the reader, field by field.
bool standardBootSector(const std::array<std::uint8_t, kSectorSize>& b) {
    const std::span<const std::uint8_t> s(b);
    return get16(s, 0x0B) == kSectorSize && b[0x0D] == 1 && get16(s, 0x0E) == kReservedSectors &&
           b[0x10] == kFatCount && get16(s, 0x11) == kRootEntries && get16(s, 0x13) == kTotalSectors &&
           get16(s, 0x16) == kSectorsPerFat && get16(s, 0x18) == 18 && get16(s, 0x1A) == 2 &&
           b[0x15] == kMediaDescriptor;
}

} // namespace

std::optional<ShortName> makeShortName(std::string_view name, std::string& why) {
    std::string upper(name);
    for (char& c : upper) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    const auto dot = upper.rfind('.');
    const std::string base = dot == std::string::npos ? upper : upper.substr(0, dot);
    const std::string ext = dot == std::string::npos ? std::string() : upper.substr(dot + 1);
    if (base.empty()) {
        why = "the name before the dot is empty";
        return std::nullopt;
    }
    if (dot != std::string::npos && ext.empty()) {
        why = "the name ends with a dot";
        return std::nullopt;
    }
    if (base.size() > 8) {
        why = "more than 8 characters before the dot";
        return std::nullopt;
    }
    if (ext.size() > 3) {
        why = "more than 3 characters after the dot";
        return std::nullopt;
    }
    for (const char c : base + ext) {
        if (!allowedInShortName(c)) {
            why = std::string("the character '") + (c == ' ' ? std::string("space") : std::string(1, c)) +
                  "' is not allowed in a DOS 8.3 name";
            return std::nullopt;
        }
    }
    static const std::set<std::string> reserved{
        "CON",  "PRN",  "AUX",  "NUL",  "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7",  "COM8",
        "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9", "CLOCK$"};
    if (reserved.count(base) != 0) {
        why = "\"" + base + "\" is a reserved DOS device name";
        return std::nullopt;
    }
    ShortName raw{};
    raw.fill(' ');
    std::copy(base.begin(), base.end(), raw.begin());
    std::copy(ext.begin(), ext.end(), raw.begin() + 8);
    if (raw[0] == 0xE5) {
        raw[0] = 0x05; // cannot happen with the allowed characters; kept for completeness
    }
    return raw;
}

std::string displayShortName(const ShortName& name) {
    std::string base(name.begin(), name.begin() + 8);
    std::string ext(name.begin() + 8, name.end());
    while (!base.empty() && base.back() == ' ') {
        base.pop_back();
    }
    while (!ext.empty() && ext.back() == ' ') {
        ext.pop_back();
    }
    return ext.empty() ? base : base + "." + ext;
}

std::size_t ImageModel::clustersNeeded() const noexcept {
    std::size_t total = 0;
    for (const ModelFile& file : files) {
        total += (file.data.size() + kClusterSize - 1) / kClusterSize;
    }
    return total;
}

std::size_t ImageModel::entriesNeeded() const noexcept {
    return files.size() + (volumeLabel ? 1 : 0);
}

std::size_t rootCapacity(const ImageModel& model) noexcept {
    return kRootEntries - (model.volumeLabel ? 1 : 0);
}

std::string checkModel(const ImageModel& model) {
    if (model.bootSector && !standardBootSector(*model.bootSector)) {
        return "the boot sector does not describe a standard 1.44 MB FAT12 disk";
    }
    if (model.files.size() > rootCapacity(model)) {
        return "too many files: the root directory holds " + std::to_string(rootCapacity(model)) +
               ", the image would have " + std::to_string(model.files.size());
    }
    const std::size_t clusters = model.clustersNeeded();
    if (clusters > kDataClusters) {
        return "the files need " + std::to_string(clusters * kClusterSize) + " bytes; the disk holds " +
               std::to_string(kDataClusters * kClusterSize);
    }
    std::set<ShortName> names;
    for (const ModelFile& file : model.files) {
        std::string why;
        const std::string shown = displayShortName(file.name);
        if (!makeShortName(shown, why) || *makeShortName(shown, why) != file.name) {
            return "\"" + shown + "\" is not a valid 8.3 name";
        }
        if (!names.insert(file.name).second) {
            return "two files are named \"" + shown + "\"";
        }
        if (file.data.size() > 0xFFFFFFFFull) {
            return "\"" + shown + "\" is too large";
        }
    }
    return {};
}

BuildResult build(const ImageModel& model) {
    BuildResult result;
    result.message = checkModel(model);
    if (!result.message.empty()) {
        return result;
    }

    std::vector<std::uint8_t>& b = result.bytes;
    b.assign(kImageSize, 0x00);
    const auto boot = model.bootSector ? *model.bootSector : freshBootSector(model.volumeLabel);
    std::copy(boot.begin(), boot.end(), b.begin());

    const std::size_t fat1 = kReservedSectors * kSectorSize;
    const std::size_t fat2 = fat1 + kSectorsPerFat * kSectorSize;
    for (const std::size_t fat : {fat1, fat2}) {
        setFatEntry(b, fat, 0, static_cast<std::uint16_t>(0xF00 | kMediaDescriptor));
        setFatEntry(b, fat, 1, 0xFFF);
    }

    std::size_t entry = kRootOffset;
    const auto writeLabel = [&] {
        if (!model.volumeLabel) {
            return;
        }
        if (model.labelEntry) {
            std::copy(model.labelEntry->begin(), model.labelEntry->end(),
                      b.begin() + static_cast<std::ptrdiff_t>(entry));
        } else {
            std::copy(model.volumeLabel->begin(), model.volumeLabel->end(),
                      b.begin() + static_cast<std::ptrdiff_t>(entry));
            b[entry + 11] = 0x08;
        }
        entry += kDirEntrySize;
    };
    const std::size_t labelAt = std::min(model.labelPosition, model.files.size());

    std::uint16_t next = kFirstCluster;
    for (std::size_t position = 0; position < model.files.size(); ++position) {
        if (position == labelAt) {
            writeLabel();
        }
        const ModelFile& file = model.files[position];
        const std::size_t count = (file.data.size() + kClusterSize - 1) / kClusterSize;
        const std::uint16_t start = count == 0 ? 0 : next;
        for (std::size_t i = 0; i < count; ++i) {
            const auto cluster = static_cast<std::uint16_t>(next + i);
            const std::uint16_t value = i + 1 < count ? static_cast<std::uint16_t>(cluster + 1) : 0xFFF;
            setFatEntry(b, fat1, cluster, value);
            setFatEntry(b, fat2, cluster, value);
            const std::size_t from = i * kClusterSize;
            const std::size_t take = std::min(kClusterSize, file.data.size() - from);
            std::copy(file.data.begin() + static_cast<std::ptrdiff_t>(from),
                      file.data.begin() + static_cast<std::ptrdiff_t>(from + take),
                      b.begin() + static_cast<std::ptrdiff_t>(clusterOffset(cluster)));
        }
        next = static_cast<std::uint16_t>(next + count);

        std::copy(file.name.begin(), file.name.end(), b.begin() + static_cast<std::ptrdiff_t>(entry));
        b[entry + 11] =
            static_cast<std::uint8_t>(file.attributes & ~0x18); // all but the directory and volume bits
        std::copy(file.extra.begin(), file.extra.end(), b.begin() + static_cast<std::ptrdiff_t>(entry + 12));
        put16(b, entry + 22, file.time);
        put16(b, entry + 24, file.date);
        put16(b, entry + 26, start);
        put32(b, entry + 28, static_cast<std::uint32_t>(file.data.size()));
        entry += kDirEntrySize;
    }

    if (labelAt == model.files.size()) {
        writeLabel();
    }

    // Read it back with the reader, which knows nothing about how it was
    // built, and compare everything that matters.
    const ParseResult parsed = parse(b);
    if (!parsed.usable || parsed.image.validationState != ValidationState::Valid) {
        result.message = "the built image does not read back as a valid image - nothing was produced";
        result.bytes.clear();
        return result;
    }
    if (parsed.image.files.size() != model.files.size()) {
        result.message = "the built image lists a different number of files - nothing was produced";
        result.bytes.clear();
        return result;
    }
    for (std::size_t i = 0; i < model.files.size(); ++i) {
        const FileEntry& read = parsed.image.files[i];
        const auto data = readFile(b, read);
        if (read.rawName != model.files[i].name || !data || *data != model.files[i].data) {
            result.message = "\"" + displayShortName(model.files[i].name) +
                             "\" does not read back byte for byte - nothing was produced";
            result.bytes.clear();
            return result;
        }
    }
    result.ok = true;
    result.message = std::to_string(model.files.size()) + " files, " +
                     std::to_string((kDataClusters - model.clustersNeeded()) * kClusterSize) + " bytes free";
    return result;
}

ModelResult modelFromImage(std::span<const std::uint8_t> bytes, const ParseResult& parsed) {
    ModelResult result;
    if (!parsed.usable) {
        result.message = "the image could not be read";
        return result;
    }
    const Image& image = parsed.image;
    if (image.validationState != ValidationState::Valid) {
        result.message = "the image has problems (" + std::string(k5000::toString(image.validationState)) +
                         "); it can be read and extracted, but not edited";
        return result;
    }
    for (const Diagnostic& d : image.diagnostics) {
        if (d.code == DiagnosticCode::ImageLongFileNamesIgnored) {
            result.message =
                "the image has long file names, which this version would drop; it can be read and "
                "extracted, but not edited";
            return result;
        }
    }
    std::array<std::uint8_t, kSectorSize> boot{};
    std::copy(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(kSectorSize), boot.begin());
    if (!standardBootSector(boot)) {
        result.message = "the boot sector does not describe a standard 1.44 MB FAT12 disk";
        return result;
    }
    result.model.bootSector = boot;

    // A rebuild would drop data in lost clusters and the marks of bad ones;
    // neither may disappear without the user's say, so such images stay
    // read-only.
    if (image.lostClusters != 0) {
        result.message =
            std::to_string(image.lostClusters) +
            " cluster(s) hold data that belongs to no file, which a rebuild would drop; the image can "
            "be read and extracted, but not edited";
        return result;
    }
    if (image.badClusters != 0) {
        result.message =
            std::to_string(image.badClusters) +
            " cluster(s) are marked bad, which a rebuild would not keep; the image can be read and "
            "extracted, but not edited";
        return result;
    }

    // The label is taken raw from the root, entry and position included.
    std::size_t labelOffset = 0;
    for (std::size_t at = kRootOffset; at < kDataOffset; at += kDirEntrySize) {
        if (bytes[at] == 0x00) {
            break;
        }
        if (bytes[at] == 0xE5) {
            ++result.deletedEntries;
            continue;
        }
        if ((bytes[at + 11] & 0x3F) != 0x0F && (bytes[at + 11] & 0x08) != 0 && !result.model.volumeLabel) {
            ShortName label{};
            std::copy(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                      bytes.begin() + static_cast<std::ptrdiff_t>(at + 11), label.begin());
            std::array<std::uint8_t, kDirEntrySize> raw{};
            std::copy(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                      bytes.begin() + static_cast<std::ptrdiff_t>(at + kDirEntrySize), raw.begin());
            result.model.volumeLabel = label;
            result.model.labelEntry = raw;
            labelOffset = at;
        }
    }
    if (result.model.volumeLabel) {
        result.model.labelPosition = static_cast<std::size_t>(
            std::count_if(image.files.begin(), image.files.end(),
                          [labelOffset](const FileEntry& f) { return f.entryOffset < labelOffset; }));
    }

    for (const FileEntry& file : image.files) {
        if (file.directory) {
            result.message = "the image has subdirectories; this version edits root-directory images only";
            return result;
        }
        const auto data = readFile(bytes, file);
        std::string why;
        if (!data) {
            result.message = "\"" + file.path + "\" cannot be read exactly";
            return result;
        }
        if (!makeShortName(file.name, why) || *makeShortName(file.name, why) != file.rawName) {
            result.message = "\"" + file.path + "\" does not have a valid 8.3 name: " + why;
            return result;
        }
        ModelFile entry;
        entry.name = file.rawName;
        entry.data = *data;
        entry.attributes = file.attributes;
        entry.time = file.rawTime;
        entry.date = file.rawDate;
        std::copy(bytes.begin() + static_cast<std::ptrdiff_t>(file.entryOffset + 12),
                  bytes.begin() + static_cast<std::ptrdiff_t>(file.entryOffset + 20), entry.extra.begin());
        result.model.files.push_back(std::move(entry));
    }
    result.ok = true;
    return result;
}

} // namespace k5000::fat12
