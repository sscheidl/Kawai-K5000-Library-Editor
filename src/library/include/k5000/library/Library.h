#pragma once

// The set of imported presets, plus the ordering and search rules the Library
// view uses. Sorting here is a property of a VIEW: it never changes which slot
// a preset came from and never touches a bank workspace.

#include "k5000/library/Preset.h"

#include <functional>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace k5000::library {

class Library {
public:
    /// Takes ownership, assigns ids in the order given, returns the stored
    /// presets in that same order.
    std::vector<PresetPtr> add(std::vector<Preset> presets);

    [[nodiscard]] const std::vector<PresetPtr>& presets() const noexcept { return presets_; }
    [[nodiscard]] std::size_t size() const noexcept { return presets_.size(); }
    [[nodiscard]] PresetPtr find(std::uint64_t id) const;

    /// Source files already represented by a Present preset, in the form
    /// produced by normalizedSource(). Passed to the importer so a file is not
    /// added twice. A file whose presets are all placeholders (missing or
    /// changed) is not listed, so it can be imported afresh.
    [[nodiscard]] const std::set<std::filesystem::path>& knownSources() const noexcept { return sources_; }

    /// A preset that was taken out, with the position it had.
    using Removed = std::pair<std::size_t, PresetPtr>;

    /// Take the presets with these ids out of the list. Returns them with
    /// their former positions, ascending, for restore(). Unknown ids are
    /// ignored. The Library never touches a file.
    std::vector<Removed> remove(const std::vector<std::uint64_t>& ids);
    /// Put presets back where remove() found them. Ids are kept.
    void restore(const std::vector<Removed>& removed);
    /// Empty the list. Ids are not reused afterwards.
    void clear();

    /// Called before and after every change made by remove(), restore() and
    /// clear() - not by add(), which only appends and is announced by its
    /// caller. Views use the pair to reset themselves.
    void setObserver(std::function<void()> aboutToChange, std::function<void()> changed);

private:
    void rebuildSources();
    void aboutToChange() const;
    void changed() const;

    std::vector<PresetPtr> presets_;
    std::set<std::filesystem::path> sources_;
    std::uint64_t nextId_ = 1;
    std::function<void()> aboutToChange_;
    std::function<void()> changed_;
};

/// Absolute, lexically normalized path used to recognise a file that was
/// already imported. Never touches the file.
[[nodiscard]] std::filesystem::path normalizedSource(const std::filesystem::path& path);

enum class SortKey { Name, SourceSlot, Source, Composition, Size, Status };

/// Strict weak ordering for the Library view. Ties are broken by source file,
/// source slot and finally id, so the order is total and stable across runs.
///
/// SourceSlot ordering puts presets without a slot (loose KA1 files) after all
/// slotted ones rather than pretending they are slot 0.
[[nodiscard]] bool lessThan(const Preset& a, const Preset& b, SortKey key) noexcept;

/// Case-insensitive (ASCII) comparison of two preset names: negative, zero or
/// positive. Preset names are 7-bit, so ASCII folding is exact.
[[nodiscard]] int compareNames(const Preset& a, const Preset& b) noexcept;

/// Case-insensitive substring search over the preset name and the source file
/// name. An empty or all-space query matches everything.
[[nodiscard]] bool matchesQuery(const Preset& preset, std::string_view query);

} // namespace k5000::library
