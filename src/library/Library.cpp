#include "k5000/library/Library.h"

#include <algorithm>
#include <cstdio>

namespace k5000::library {
namespace {

char lowerAscii(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

int compareNoCase(std::string_view a, std::string_view b) noexcept {
    const std::size_t common = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < common; ++i) {
        const char x = lowerAscii(a[i]);
        const char y = lowerAscii(b[i]);
        if (x != y) {
            return static_cast<unsigned char>(x) < static_cast<unsigned char>(y) ? -1 : 1;
        }
    }
    if (a.size() == b.size()) {
        return 0;
    }
    return a.size() < b.size() ? -1 : 1;
}

bool containsNoCase(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty()) {
        return true;
    }
    if (needle.size() > haystack.size()) {
        return false;
    }
    for (std::size_t start = 0; start + needle.size() <= haystack.size(); ++start) {
        bool match = true;
        for (std::size_t i = 0; i < needle.size(); ++i) {
            if (lowerAscii(haystack[start + i]) != lowerAscii(needle[i])) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

std::string pathText(const std::filesystem::path& path) {
    const auto utf8 = path.generic_u8string();
    return std::string(utf8.begin(), utf8.end());
}

/// Fallback ordering shared by every key: source file, then slot, then id.
bool tieBreak(const Preset& a, const Preset& b) noexcept {
    const int bySource = compareNoCase(pathText(a.sourceFile), pathText(b.sourceFile));
    if (bySource != 0) {
        return bySource < 0;
    }
    const int slotA = a.sourceSlot.value_or(-1);
    const int slotB = b.sourceSlot.value_or(-1);
    if (slotA != slotB) {
        return slotA < slotB;
    }
    return a.id < b.id;
}

} // namespace

std::string_view toString(ContainerKind kind) noexcept {
    return kind == ContainerKind::Ka1File ? "KA1 file" : "KAA bank";
}

bool Preset::usable() const noexcept {
    return structureKnown && !containerSuspect && !single.rawPayload.empty() &&
           single.rawPayload.size() == single.structuralSize &&
           (single.validationState == ValidationState::Valid ||
            single.validationState == ValidationState::ChecksumMismatch);
}

std::string Preset::composition() const {
    if (single.sourceCount <= 0) {
        return {};
    }
    const int add = single.addSourceCount;
    const int pcm = pcmSourceCount();
    std::string text;
    if (add > 0) {
        text += std::to_string(add) + " ADD";
    }
    if (pcm > 0) {
        if (!text.empty()) {
            text += " + ";
        }
        text += std::to_string(pcm) + " PCM";
    }
    return text;
}

std::string Preset::sourceSlotLabel() const {
    if (!sourceSlot) {
        return {};
    }
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%03d", *sourceSlot + 1);
    return buffer;
}

std::filesystem::path normalizedSource(const std::filesystem::path& path) {
    std::error_code ec;
    auto absolute = std::filesystem::absolute(path, ec);
    if (ec) {
        absolute = path;
    }
    return absolute.lexically_normal();
}

std::vector<PresetPtr> Library::add(std::vector<Preset> presets) {
    std::vector<PresetPtr> added;
    added.reserve(presets.size());
    for (Preset& preset : presets) {
        preset.id = nextId_++;
        sources_.insert(normalizedSource(preset.sourceFile));
        auto stored = std::make_shared<const Preset>(std::move(preset));
        presets_.push_back(stored);
        added.push_back(std::move(stored));
    }
    return added;
}

PresetPtr Library::find(std::uint64_t id) const {
    // Ids are assigned in increasing order and presets are never removed, so
    // the vector is sorted by id.
    const auto it = std::lower_bound(presets_.begin(), presets_.end(), id,
                                     [](const PresetPtr& p, std::uint64_t value) { return p->id < value; });
    return (it != presets_.end() && (*it)->id == id) ? *it : nullptr;
}

int compareNames(const Preset& a, const Preset& b) noexcept {
    return compareNoCase(a.single.name, b.single.name);
}

bool lessThan(const Preset& a, const Preset& b, SortKey key) noexcept {
    switch (key) {
    case SortKey::Name: {
        const int byName = compareNoCase(a.single.name, b.single.name);
        if (byName != 0) {
            return byName < 0;
        }
        break;
    }
    case SortKey::SourceSlot: {
        // Presets without a slot sort after every slotted one.
        if (a.sourceSlot.has_value() != b.sourceSlot.has_value()) {
            return a.sourceSlot.has_value();
        }
        if (a.sourceSlot && b.sourceSlot && *a.sourceSlot != *b.sourceSlot) {
            return *a.sourceSlot < *b.sourceSlot;
        }
        const int byName = compareNoCase(a.single.name, b.single.name);
        if (byName != 0) {
            return byName < 0;
        }
        break;
    }
    case SortKey::Source:
        break; // the tie-break already orders by source file and slot
    case SortKey::Composition: {
        if (a.single.addSourceCount != b.single.addSourceCount) {
            return a.single.addSourceCount < b.single.addSourceCount;
        }
        if (a.single.sourceCount != b.single.sourceCount) {
            return a.single.sourceCount < b.single.sourceCount;
        }
        break;
    }
    case SortKey::Size:
        if (a.size() != b.size()) {
            return a.size() < b.size();
        }
        break;
    case SortKey::Status:
        if (a.single.validationState != b.single.validationState) {
            return a.single.validationState < b.single.validationState;
        }
        break;
    }
    return tieBreak(a, b);
}

bool matchesQuery(const Preset& preset, std::string_view query) {
    while (!query.empty() && query.front() == ' ') {
        query.remove_prefix(1);
    }
    while (!query.empty() && query.back() == ' ') {
        query.remove_suffix(1);
    }
    if (query.empty()) {
        return true;
    }
    if (containsNoCase(preset.single.name, query)) {
        return true;
    }
    const auto fileName = preset.sourceFile.filename().u8string();
    return containsNoCase(std::string_view(reinterpret_cast<const char*>(fileName.data()), fileName.size()),
                          query);
}

} // namespace k5000::library
