#include "k5000/kaa/Writer.h"

#include "k5000/ka1/Parser.h"
#include "k5000/kaa/Bank.h"

#include <algorithm>
#include <bitset>
#include <limits>

namespace k5000::kaa {
namespace {

void put32(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint32_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value >> 24);
    bytes[offset + 1] = static_cast<std::uint8_t>(value >> 16);
    bytes[offset + 2] = static_cast<std::uint8_t>(value >> 8);
    bytes[offset + 3] = static_cast<std::uint8_t>(value);
}

BuildResult refuse(std::string message) {
    BuildResult r;
    r.message = std::move(message);
    return r;
}

} // namespace

BuildResult buildBank(std::vector<BankEntry> entries, std::uint32_t baseAddress) {
    if (entries.empty()) {
        return refuse(
            "a bank needs at least one patch; an empty bank is reported to corrupt the instrument's memory");
    }
    if (baseAddress == 0) {
        return refuse("the base address must not be zero, which marks an unused pointer");
    }
    std::sort(entries.begin(), entries.end(),
              [](const BankEntry& a, const BankEntry& b) { return a.slot < b.slot; });

    std::bitset<kSlotCount> used;
    std::vector<ka1::Single> singles;
    std::size_t total = 0;
    for (const BankEntry& e : entries) {
        if (e.slot < 0 || e.slot >= kSlotCount) {
            return refuse("a slot is outside 1 to 128");
        }
        if (used.test(static_cast<std::size_t>(e.slot))) {
            return refuse("slot " + std::to_string(e.slot + 1) + " is given twice");
        }
        used.set(static_cast<std::size_t>(e.slot));
        ka1::ParseResult parsed = ka1::parse(e.patch);
        if (!parsed.structureKnown || parsed.state() != ValidationState::Valid ||
            parsed.single.structuralSize != e.patch.size()) {
            return refuse("slot " + std::to_string(e.slot + 1) + " reads as " +
                          std::string(k5000::toString(parsed.state())) +
                          "; only Valid patches go into a bank");
        }
        if (std::any_of(e.patch.begin(), e.patch.end(), [](std::uint8_t b) { return b >= 0x80; })) {
            // Every K5000 patch byte is 7-bit (all 937 complete corpus files);
            // the checksum cannot see bit 7, so this is checked on its own.
            return refuse("slot " + std::to_string(e.slot + 1) +
                          " holds a byte of 0x80 or above; K5000 data is 7-bit");
        }
        total += e.patch.size();
        singles.push_back(std::move(parsed.single));
    }
    if (total > kDataRegionSize) {
        return refuse("the patches need " + std::to_string(total) + " bytes; a bank holds " +
                      std::to_string(kDataRegionSize));
    }
    if (static_cast<std::uint64_t>(baseAddress) + total > std::numeric_limits<std::uint32_t>::max()) {
        return refuse("the base address is too high for the bank's size");
    }

    std::vector<std::uint8_t> bytes(kFileSize, 0x00);
    std::size_t cursor = 0; // within the data region
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const BankEntry& e = entries[i];
        const ka1::Single& single = singles[i];
        const std::uint32_t pointer = baseAddress + static_cast<std::uint32_t>(cursor);
        const std::size_t row = static_cast<std::size_t>(e.slot) * kPointersPerSlot * 4;
        put32(bytes, row, pointer);
        int kit = 0;
        for (const ka1::SourceDescriptor& source : single.sources) {
            if (source.type == ka1::SourceType::Additive) {
                const auto offset = ka1::addWaveKitOffset(single.sourceCount, kit++);
                put32(bytes, row + static_cast<std::size_t>(source.index + 1) * 4,
                      pointer + static_cast<std::uint32_t>(offset));
            }
        }
        std::copy(e.patch.begin(), e.patch.end(),
                  bytes.begin() + static_cast<std::ptrdiff_t>(kHeaderSize + cursor));
        cursor += e.patch.size();
    }
    put32(bytes, kEndOfDataPointerOffset, baseAddress + static_cast<std::uint32_t>(cursor));

    // --- verify with the reader ----------------------------------------------
    const BankResult reread = parseBank(bytes);
    if (!reread.usable || reread.bank.baseAddress != baseAddress ||
        reread.bank.validationState != ValidationState::Valid ||
        reread.bank.occupiedSlotCount() != static_cast<int>(entries.size()) ||
        reread.bank.usedBytes() != cursor) {
        return refuse("the built bank does not read back as intended");
    }
    const ExtractionResult extracted = extractAll(reread.bank, bytes);
    if (extracted.validationState != ValidationState::Valid || !extracted.failedSlots.empty() ||
        extracted.patches.size() != entries.size()) {
        return refuse("the built bank's patches do not read back as intended");
    }
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (extracted.patches[i].slot != entries[i].slot ||
            extracted.patches[i].payload() != entries[i].patch) {
            return refuse("slot " + std::to_string(entries[i].slot + 1) +
                          " does not read back byte for byte");
        }
    }

    BuildResult r;
    r.ok = true;
    r.bytes = std::move(bytes);
    r.usedBytes = cursor;
    r.message = std::to_string(entries.size()) + " patches, " + std::to_string(cursor) + " of " +
                std::to_string(kDataRegionSize) + " bytes";
    return r;
}

} // namespace k5000::kaa
