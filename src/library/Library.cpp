#include "k5000/library/Library.h"

#include <algorithm>
#include <cstdio>
#include <set>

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

std::string_view toString(SourceState state) noexcept {
    switch (state) {
    case SourceState::Present:
        return "Present";
    case SourceState::Missing:
        return "Source missing";
    case SourceState::Changed:
        return "Source changed";
    }
    return "Source missing";
}

std::string_view toString(ContainerKind kind) noexcept {
    switch (kind) {
    case ContainerKind::Ka1File:
        return "KA1 file";
    case ContainerKind::KaaBank:
        return "KAA bank";
    case ContainerKind::SyxDump:
        return "SysEx dump";
    }
    return "KA1 file";
}

bool Preset::usable() const noexcept {
    return sourceState == SourceState::Present && structureKnown && !containerSuspect &&
           !single.rawPayload.empty() && single.rawPayload.size() == single.structuralSize &&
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
    if (sourceBank != 0) {
        std::snprintf(buffer, sizeof(buffer), "%c%03d", sourceBank, *sourceSlot + 1);
    } else {
        std::snprintf(buffer, sizeof(buffer), "%03d", *sourceSlot + 1);
    }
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
        if (preset.sourceState == SourceState::Present) {
            sources_.insert(normalizedSource(preset.sourceFile));
        }
        auto stored = std::make_shared<const Preset>(std::move(preset));
        presets_.push_back(stored);
        added.push_back(std::move(stored));
    }
    return added;
}

std::vector<Library::Removed> Library::remove(const std::vector<std::uint64_t>& ids) {
    const std::set<std::uint64_t> wanted(ids.begin(), ids.end());
    std::vector<Removed> removed;
    for (std::size_t i = 0; i < presets_.size(); ++i) {
        if (wanted.count(presets_[i]->id) != 0) {
            removed.emplace_back(i, presets_[i]);
        }
    }
    if (removed.empty()) {
        return removed;
    }
    aboutToChange();
    // Back to front, so the recorded positions stay valid while erasing.
    for (auto it = removed.rbegin(); it != removed.rend(); ++it) {
        presets_.erase(presets_.begin() + static_cast<std::ptrdiff_t>(it->first));
    }
    rebuildSources();
    changed();
    return removed;
}

void Library::restore(const std::vector<Removed>& removed) {
    if (removed.empty()) {
        return;
    }
    aboutToChange();
    // Front to back: each position was valid with every earlier one present.
    for (const Removed& entry : removed) {
        const std::size_t at = std::min(entry.first, presets_.size());
        presets_.insert(presets_.begin() + static_cast<std::ptrdiff_t>(at), entry.second);
    }
    rebuildSources();
    changed();
}

void Library::clear() {
    aboutToChange();
    presets_.clear();
    sources_.clear();
    changed();
}

void Library::setObserver(std::function<void()> aboutToChange, std::function<void()> changed) {
    aboutToChange_ = std::move(aboutToChange);
    changed_ = std::move(changed);
}

void Library::rebuildSources() {
    sources_.clear();
    for (const PresetPtr& preset : presets_) {
        if (preset->sourceState == SourceState::Present) {
            sources_.insert(normalizedSource(preset->sourceFile));
        }
    }
}

void Library::aboutToChange() const {
    if (aboutToChange_) {
        aboutToChange_();
    }
}

void Library::changed() const {
    if (changed_) {
        changed_();
    }
}

PresetPtr Library::find(std::uint64_t id) const {
    // Ids are assigned in increasing order, removal keeps the order and
    // restore() puts presets back where they were, so the vector stays sorted
    // by id.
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
        if (a.sourceState != b.sourceState) {
            return a.sourceState < b.sourceState;
        }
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
