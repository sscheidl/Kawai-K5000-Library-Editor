#include "ImageFixtures.h"

#include <algorithm>
#include <stdexcept>

namespace k5000::test {

using namespace k5000::fat12;

namespace {

void put16(std::vector<std::uint8_t>& b, std::size_t at, std::uint16_t v) {
    b[at] = static_cast<std::uint8_t>(v & 0xFF);
    b[at + 1] = static_cast<std::uint8_t>(v >> 8);
}

void put32(std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        b[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(v >> (8 * i));
    }
}

} // namespace

std::array<std::uint8_t, 11> rawName(const std::string& name) {
    std::array<std::uint8_t, 11> raw{};
    raw.fill(' ');
    const auto dot = name.find('.');
    const std::string base = name.substr(0, dot);
    const std::string ext = dot == std::string::npos ? std::string() : name.substr(dot + 1);
    for (std::size_t i = 0; i < base.size() && i < 8; ++i) {
        raw[i] = static_cast<std::uint8_t>(base[i]);
    }
    for (std::size_t i = 0; i < ext.size() && i < 3; ++i) {
        raw[8 + i] = static_cast<std::uint8_t>(ext[i]);
    }
    return raw;
}

void setFat(std::vector<std::uint8_t>& image, std::uint16_t cluster, std::uint16_t value, int copy) {
    for (int c = 0; c < 2; ++c) {
        if (copy != -1 && copy != c) {
            continue;
        }
        const std::size_t base =
            (kReservedSectors + static_cast<std::size_t>(c) * kSectorsPerFat) * kSectorSize;
        const std::size_t at = base + static_cast<std::size_t>(cluster) * 3 / 2;
        if ((cluster & 1) == 0) {
            image[at] = static_cast<std::uint8_t>(value & 0xFF);
            image[at + 1] = static_cast<std::uint8_t>((image[at + 1] & 0xF0) | ((value >> 8) & 0x0F));
        } else {
            image[at] = static_cast<std::uint8_t>((image[at] & 0x0F) | ((value << 4) & 0xF0));
            image[at + 1] = static_cast<std::uint8_t>(value >> 4);
        }
    }
}

std::vector<std::uint8_t> patternBytes(std::size_t size, std::uint8_t seed) {
    std::vector<std::uint8_t> data(size);
    for (std::size_t i = 0; i < size; ++i) {
        data[i] = static_cast<std::uint8_t>((i * 31 + seed * 7 + (i >> 9)) & 0xFF);
    }
    return data;
}

BuiltImage makeImage(const std::vector<ImageFile>& files, const std::string& volumeLabel) {
    BuiltImage built;
    std::vector<std::uint8_t>& b = built.bytes;
    b.assign(kImageSize, 0x00);

    // Boot sector with a standard 1.44 MB BPB.
    b[0] = 0xEB;
    b[1] = 0x3C;
    b[2] = 0x90;
    const char oem[] = "K5KTEST ";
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
    b[510] = 0x55;
    b[511] = 0xAA;

    setFat(b, 0, 0xFF0);
    setFat(b, 1, 0xFFF);

    std::size_t entry = 0;
    const auto nextEntry = [&]() {
        if (entry >= kRootEntries) {
            throw std::runtime_error("root directory full");
        }
        return kRootOffset + kDirEntrySize * entry++;
    };

    if (!volumeLabel.empty()) {
        const std::size_t at = nextEntry();
        auto raw = rawName(volumeLabel);
        std::copy(raw.begin(), raw.end(), b.begin() + static_cast<std::ptrdiff_t>(at));
        b[at + 11] = 0x08;
    }

    std::vector<bool> used(kLastCluster + 1, false);
    std::uint16_t cursor = kFirstCluster;
    for (const ImageFile& file : files) {
        const std::size_t count = (file.data.size() + kClusterSize - 1) / kClusterSize;
        std::vector<std::uint16_t> chain = file.clusters;
        while (chain.size() < count) {
            while (used[cursor]) {
                ++cursor;
            }
            chain.push_back(cursor++);
        }
        for (std::size_t i = 0; i < chain.size(); ++i) {
            used[chain[i]] = true;
            setFat(b, chain[i], i + 1 < chain.size() ? chain[i + 1] : 0xFFF);
            const std::size_t from = i * kClusterSize;
            const std::size_t take = std::min(kClusterSize, file.data.size() - from);
            std::copy(file.data.begin() + static_cast<std::ptrdiff_t>(from),
                      file.data.begin() + static_cast<std::ptrdiff_t>(from + take),
                      b.begin() + static_cast<std::ptrdiff_t>(clusterOffset(chain[i])));
        }

        const std::size_t at = nextEntry();
        const auto raw = rawName(file.name);
        std::copy(raw.begin(), raw.end(), b.begin() + static_cast<std::ptrdiff_t>(at));
        b[at + 11] = 0x20; // archive
        put16(b, at + 26, chain.empty() ? 0 : chain.front());
        put32(b, at + 28, static_cast<std::uint32_t>(file.data.size()));
        built.entryOffsets.push_back(at);
    }
    return built;
}

} // namespace k5000::test
