#pragma once

// Saving and reopening a working session (specification section 20).
//
// A project file holds REFERENCES, never preset bytes: for every Library entry
// the source file (absolute, and relative to the project), the slot inside a
// bank file, the SHA-256 of the preset's bytes, its name and size. The bank
// workspace refers to Library entries by position.
//
// On opening, every reference is resolved again from disk. A preset counts as
// present only when the file still holds exactly the recorded bytes. A source
// that is missing or has changed becomes a placeholder: it keeps its place in
// the Library and in the banks, says what is wrong, and can be neither placed
// anew nor exported. It is never silently swapped for whatever the file holds
// now. The project opens either way.
//
// The file is JSON, UTF-8, human-readable. Saving is atomic: a temporary file
// is written, read back and parsed again before it replaces the old project,
// so a failed save leaves the previous project intact.

#include "k5000/library/Library.h"
#include "k5000/library/Workspace.h"

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace k5000::library {

inline constexpr char kProjectFormat[] = "k5000-librarian-project";
inline constexpr int kProjectVersion = 1;
inline constexpr char kProjectExtension[] = ".k5kproj";

/// Upper bound on a project file that is read at all.
inline constexpr std::uintmax_t kMaxProjectFileSize = 64ull * 1024 * 1024;

/// Free-form view settings the GUI stores with a project (card density,
/// bank layout). The library layer only carries them.
using ViewSettings = std::map<std::string, std::string>;

/// One Library entry as recorded in a project file.
struct ProjectEntry {
    std::filesystem::path source;   ///< absolute path when saved
    std::filesystem::path relative; ///< relative to the project's folder; may be empty
    ContainerKind container = ContainerKind::Ka1File;
    std::optional<int> slot; ///< bank files only
    std::string sha256;
    std::string name;
    std::size_t size = 0;
};

struct ProjectData {
    std::vector<ProjectEntry> entries;
    /// Bank contents: slot -> index into `entries`.
    std::vector<std::pair<SlotRef, std::size_t>> slots;
    ViewSettings view;
    /// Not written: workspace slots holding a preset that is not in the
    /// Library. A save refuses while there are any, because the file could not
    /// record them and the arrangement would be lost without a word.
    std::vector<SlotRef> orphanSlots;
};

/// Build the project description of the current session. `projectFile` is
/// where it will be saved, used to compute relative paths.
[[nodiscard]] ProjectData describeProject(const Library& library, const Workspace& workspace,
                                          const ViewSettings& view, const std::filesystem::path& projectFile);

[[nodiscard]] std::string serializeProject(const ProjectData& data);

struct ParsedProject {
    bool ok = false;
    std::string message; ///< why it was refused; empty when ok
    ProjectData data;
};

/// Strict parse. Anything malformed - wrong format tag, newer version, wrong
/// types, out-of-range slots, two presets in one slot, a slot referring to an
/// entry that does not exist - refuses the whole file. Nothing is half-loaded.
[[nodiscard]] ParsedProject parseProject(std::string_view text);

struct SaveResult {
    bool ok = false;
    std::string message;
};

/// Save to `target`, replacing an existing project file there. Refused unless
/// `target` ends in exactly ".k5kproj" (case-insensitive), and refused when it
/// is the source file of any preset: a project is never written over a preset
/// file. The strict extension also defeats names such as "Pad.KA1 " or
/// "Pad.KA1." that Windows would silently shorten to "Pad.KA1".
[[nodiscard]] SaveResult saveProject(const std::filesystem::path& target, const Library& library,
                                     const Workspace& workspace, const ViewSettings& view);

struct LoadedProject {
    bool ok = false;
    std::string message; ///< why the file was refused; empty when ok

    /// Library entries in their saved order, placeholders included. Ids are
    /// not assigned yet.
    std::vector<Preset> presets;
    /// Bank contents: slot -> index into `presets`.
    std::vector<std::pair<SlotRef, std::size_t>> slots;
    ViewSettings view;

    int present = 0;
    int missing = 0;
    int changed = 0;
    /// One line per entry that is not present, for the user.
    std::vector<std::string> problems;
};

/// Read `path` and resolve every reference against the disk. Source files are
/// only read.
[[nodiscard]] LoadedProject loadProject(const std::filesystem::path& path);

} // namespace k5000::library
