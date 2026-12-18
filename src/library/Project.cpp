#include "k5000/library/Project.h"

#include "FileWrite.h"
#include "k5000/core/Sha256.h"
#include "k5000/ka1/Layout.h"
#include "k5000/library/Importer.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <set>

namespace k5000::library {
namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;
using namespace detail;

std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

fs::path fromUtf8(const std::string& text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

std::string lowerExtension(const fs::path& path) {
    std::string ext = utf8(path.extension());
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return ext;
}

bool isK5000Extension(const fs::path& path) {
    static const std::set<std::string> extensions{".ka1", ".kaa", ".kc1", ".kca",
                                                  ".kra", ".kb1", ".syx", ".img"};
    return extensions.count(lowerExtension(path)) != 0;
}

const char* containerName(ContainerKind kind) {
    switch (kind) {
    case ContainerKind::KaaBank:
        return "KAA";
    case ContainerKind::SyxDump:
        return "SYX";
    case ContainerKind::Ka1File:
        break;
    }
    return "KA1";
}

std::string slotLabel(const std::optional<int>& slot) {
    if (!slot) {
        return {};
    }
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%03d", *slot + 1);
    return buffer;
}

std::string describeEntry(const ProjectEntry& entry) {
    std::string text = utf8(entry.source.filename());
    if (entry.slot) {
        text += " slot " + slotLabel(entry.slot);
    }
    std::string name = entry.name;
    while (!name.empty() && name.back() == ' ') {
        name.pop_back();
    }
    return text + " (\"" + name + "\")";
}

ParsedProject refuse(std::string message) {
    ParsedProject parsed;
    parsed.ok = false;
    parsed.message = std::move(message);
    return parsed;
}

bool isInteger(const json& value) {
    return value.is_number_integer() || value.is_number_unsigned();
}

} // namespace

ProjectData describeProject(const Library& library, const Workspace& workspace, const ViewSettings& view,
                            const fs::path& projectFile) {
    ProjectData data;
    data.view = view;

    std::error_code ec;
    fs::path folder = fs::absolute(projectFile, ec).parent_path();

    std::map<const Preset*, std::size_t> index;
    for (const PresetPtr& preset : library.presets()) {
        ProjectEntry entry;
        if (preset->sourceState == SourceState::Present) {
            std::error_code absError;
            entry.source = fs::absolute(preset->sourceFile, absError).lexically_normal();
            if (absError) {
                entry.source = preset->sourceFile;
            }
            std::error_code relError;
            fs::path relative = fs::relative(entry.source, folder, relError);
            if (!relError && !relative.empty()) {
                entry.relative = relative;
            }
        } else {
            // A placeholder's reference is written back as it was read. Its
            // absolute path may come from another machine or OS, so it is not
            // made absolute here; the relative one is re-derived from where it
            // pointed, so a Save As to another folder keeps it valid.
            entry.source = preset->sourceFile;
            if (!preset->alternateSource.empty()) {
                fs::path relative = preset->alternateSource.lexically_relative(folder);
                if (!relative.empty()) {
                    entry.relative = relative;
                }
            }
        }
        entry.container = preset->container;
        entry.slot = preset->sourceSlot;
        entry.sha256 = preset->payloadSha256;
        entry.name = preset->single.name;
        entry.size = preset->single.structuralSize;
        index[preset.get()] = data.entries.size();
        data.entries.push_back(std::move(entry));
    }

    for (int b = 0; b < kBankCount; ++b) {
        for (int i = 0; i < kSlotsPerBank; ++i) {
            const SlotRef ref{static_cast<BankId>(b), i};
            const PresetPtr& preset = workspace.at(ref);
            if (!preset) {
                continue;
            }
            const auto it = index.find(preset.get());
            if (it != index.end()) {
                data.slots.emplace_back(ref, it->second);
            } else {
                data.orphanSlots.push_back(ref);
            }
        }
    }
    return data;
}

std::string serializeProject(const ProjectData& data) {
    json root = json::object();
    root["format"] = kProjectFormat;
    root["version"] = kProjectVersion;

    json entries = json::array();
    for (const ProjectEntry& entry : data.entries) {
        json item = json::object();
        item["source"] = utf8(entry.source);
        if (!entry.relative.empty()) {
            item["relative"] = utf8(entry.relative);
        }
        item["container"] = containerName(entry.container);
        item["slot"] = entry.slot ? json(*entry.slot) : json(nullptr);
        item["sha256"] = entry.sha256;
        item["name"] = entry.name;
        item["size"] = entry.size;
        entries.push_back(std::move(item));
    }
    root["library"] = std::move(entries);

    json banks = json::object();
    // A and D are always written, so a project from this version still reads
    // the same in one that knows only those two; E and F only when used.
    banks["A"] = json::array();
    banks["D"] = json::array();
    for (const auto& [ref, entryIndex] : data.slots) {
        json item = json::object();
        item["slot"] = ref.slot;
        item["preset"] = entryIndex;
        banks[std::string(1, bankLetter(ref.bank))].push_back(std::move(item));
    }
    root["banks"] = std::move(banks);

    json view = json::object();
    for (const auto& [key, value] : data.view) {
        view[key] = value;
    }
    root["view"] = std::move(view);

    return root.dump(2, ' ', false, json::error_handler_t::replace) + "\n";
}

ParsedProject parseProject(std::string_view text) {
    const json root = json::parse(text.begin(), text.end(), nullptr, false);
    if (root.is_discarded()) {
        return refuse("the file is not valid JSON - it may be damaged or truncated");
    }
    if (!root.is_object() || !root.contains("format") || !root["format"].is_string() ||
        root["format"].get<std::string>() != kProjectFormat) {
        return refuse("this is not a K5000 Librarian project file");
    }
    if (!root.contains("version") || !isInteger(root["version"])) {
        return refuse("the project file has no valid version number");
    }
    const auto version = root["version"].get<std::int64_t>();
    if (version > kProjectVersion) {
        return refuse("the project was saved by a newer version of the K5000 Librarian (format version " +
                      std::to_string(version) + ")");
    }
    if (version < 1) {
        return refuse("the project file has an invalid version number");
    }

    ParsedProject parsed;
    ProjectData& data = parsed.data;

    if (!root.contains("library") || !root["library"].is_array()) {
        return refuse("the project file has no library list");
    }
    std::size_t position = 0;
    for (const json& item : root["library"]) {
        const std::string where = "library entry " + std::to_string(position + 1);
        ++position;
        if (!item.is_object()) {
            return refuse(where + " is not an object");
        }
        ProjectEntry entry;
        if (!item.contains("source") || !item["source"].is_string() ||
            item["source"].get<std::string>().empty()) {
            return refuse(where + " has no source file");
        }
        entry.source = fromUtf8(item["source"].get<std::string>());
        if (item.contains("relative")) {
            if (!item["relative"].is_string()) {
                return refuse(where + " has an invalid relative path");
            }
            entry.relative = fromUtf8(item["relative"].get<std::string>());
        }
        if (!item.contains("container") || !item["container"].is_string()) {
            return refuse(where + " has no container type");
        }
        const std::string container = item["container"].get<std::string>();
        if (container == "KA1") {
            entry.container = ContainerKind::Ka1File;
        } else if (container == "KAA") {
            entry.container = ContainerKind::KaaBank;
        } else if (container == "SYX") {
            entry.container = ContainerKind::SyxDump;
        } else {
            return refuse(where + " has an unknown container type \"" + container + "\"");
        }
        if (!item.contains("slot")) {
            return refuse(where + " has no slot field");
        }
        if (item["slot"].is_null()) {
            if (entry.container != ContainerKind::Ka1File) {
                return refuse(where + " is from a bank or dump file but has no slot");
            }
        } else {
            if (!isInteger(item["slot"])) {
                return refuse(where + " has an invalid slot");
            }
            const auto slot = item["slot"].get<std::int64_t>();
            if (entry.container == ContainerKind::Ka1File || slot < 0 || slot >= kaa::kSlotCount) {
                return refuse(where + " has an invalid slot");
            }
            entry.slot = static_cast<int>(slot);
        }
        if (!item.contains("sha256") || !item["sha256"].is_string() ||
            !isSha256Hex(item["sha256"].get<std::string>())) {
            return refuse(where + " has no valid SHA-256 digest");
        }
        entry.sha256 = item["sha256"].get<std::string>();
        std::transform(entry.sha256.begin(), entry.sha256.end(), entry.sha256.begin(),
                       [](char c) { return (c >= 'A' && c <= 'F') ? static_cast<char>(c - 'A' + 'a') : c; });
        if (!item.contains("name") || !item["name"].is_string() ||
            item["name"].get<std::string>().size() > ka1::kNameLength) {
            return refuse(where + " has no valid name");
        }
        entry.name = item["name"].get<std::string>();
        if (!item.contains("size") || !isInteger(item["size"])) {
            return refuse(where + " has no valid size");
        }
        const auto size = item["size"].get<std::int64_t>();
        if (size < 0 || static_cast<std::uint64_t>(size) > ka1::kMaxPatchSize) {
            return refuse(where + " has an impossible size");
        }
        entry.size = static_cast<std::size_t>(size);
        data.entries.push_back(std::move(entry));
    }

    if (!root.contains("banks") || !root["banks"].is_object()) {
        return refuse("the project file has no bank section");
    }
    std::set<SlotRef> used;
    for (const auto& [key, bank] : root["banks"].items()) {
        const std::optional<BankId> parsed =
            key.size() == 1 && key[0] >= 'A' && key[0] <= 'Z' ? bankFromLetter(key[0]) : std::nullopt;
        if (!parsed) {
            return refuse("the project file names an unknown bank \"" + key + "\"");
        }
        if (!bank.is_array()) {
            return refuse("bank " + key + " is not a list");
        }
        const BankId id = *parsed;
        for (const json& item : bank) {
            if (!item.is_object() || !item.contains("slot") || !isInteger(item["slot"]) ||
                !item.contains("preset") || !isInteger(item["preset"])) {
                return refuse("bank " + key + " has an invalid entry");
            }
            const auto slot = item["slot"].get<std::int64_t>();
            const auto preset = item["preset"].get<std::int64_t>();
            if (slot < 0 || slot >= kSlotsPerBank) {
                return refuse("bank " + key + " names a slot that does not exist");
            }
            const SlotRef ref{id, static_cast<int>(slot)};
            if (preset < 0 || static_cast<std::uint64_t>(preset) >= data.entries.size()) {
                return refuse("slot " + ref.label() + " refers to a library entry that does not exist");
            }
            if (!used.insert(ref).second) {
                return refuse("slot " + ref.label() + " is assigned twice");
            }
            data.slots.emplace_back(ref, static_cast<std::size_t>(preset));
        }
    }

    if (root.contains("view")) {
        if (!root["view"].is_object()) {
            return refuse("the view settings are invalid");
        }
        for (const auto& [key, value] : root["view"].items()) {
            if (value.is_string()) {
                data.view[key] = value.get<std::string>();
            }
            // Unknown or non-string view settings are ignored: they affect
            // presentation only.
        }
    }

    parsed.ok = true;
    return parsed;
}

SaveResult saveProject(const fs::path& target, const Library& library, const Workspace& workspace,
                       const ViewSettings& view) {
    SaveResult result;
    if (lowerExtension(target) != kProjectExtension) {
        result.message = isK5000Extension(target)
                             ? "a project cannot be saved under a K5000 file extension - choose a " +
                                   std::string(kProjectExtension) + " name"
                             : "a project file name must end in " + std::string(kProjectExtension);
        return result;
    }
    const fs::path normalizedTarget = normalizedSource(target);
    std::error_code existsError;
    const bool targetExists = fs::exists(target, existsError);
    for (const PresetPtr& preset : library.presets()) {
        std::error_code sameError;
        if (normalizedSource(preset->sourceFile) == normalizedTarget ||
            (targetExists && fs::equivalent(preset->sourceFile, target, sameError) && !sameError)) {
            result.message = "that file is a preset source of this project - it was not overwritten";
            return result;
        }
    }
    std::error_code ec;
    const fs::path directory = target.has_parent_path() ? target.parent_path() : fs::path(".");
    if (!fs::is_directory(directory, ec) || ec) {
        result.message = "the destination folder does not exist";
        return result;
    }
    if (fs::is_directory(target, ec)) {
        result.message = "a folder with that name exists";
        return result;
    }

    const ProjectData data = describeProject(library, workspace, view, target);
    if (!data.orphanSlots.empty()) {
        std::string slots;
        for (const SlotRef& ref : data.orphanSlots) {
            slots += (slots.empty() ? "" : ", ") + ref.label();
        }
        result.message = "slot(s) " + slots +
                         " hold a preset that is no longer in the Library, so the project could not record "
                         "them - nothing was saved";
        return result;
    }
    const std::string text = serializeProject(data);
    const std::vector<std::uint8_t> bytes(text.begin(), text.end());

    const fs::path temporary = temporaryName(target);
    if (!writeNewFile(temporary, bytes)) {
        result.message = "the project file could not be written (disk full or no permission?)";
        return result;
    }
    std::vector<std::uint8_t> onDisk;
    if (!readBack(temporary, onDisk) || onDisk != bytes) {
        removeQuietly(temporary);
        result.message =
            "the project read back from disk differs from what was written - the old file was kept";
        return result;
    }
    const ParsedProject reparsed = parseProject(text);
    if (!reparsed.ok || reparsed.data.entries.size() != data.entries.size() ||
        reparsed.data.slots.size() != data.slots.size()) {
        removeQuietly(temporary);
        result.message = "the written project does not read back correctly - the old file was kept";
        return result;
    }
    if (!renameReplace(temporary, target)) {
        removeQuietly(temporary);
        result.message = "the project file could not be given its final name - the old file was kept";
        return result;
    }
    result.ok = true;
    result.message = std::to_string(data.entries.size()) + " library entries, " +
                     std::to_string(data.slots.size()) + " bank slots";
    return result;
}

LoadedProject loadProject(const fs::path& path) {
    LoadedProject loaded;

    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec) {
        loaded.message = "the project file could not be opened";
        return loaded;
    }
    if (size > kMaxProjectFileSize) {
        loaded.message = "the file is far too large to be a project file; it was not read";
        return loaded;
    }
    std::vector<std::uint8_t> bytes;
    if (!readBack(path, bytes) || bytes.size() != size) {
        loaded.message = "the project file could not be read completely";
        return loaded;
    }

    ParsedProject parsed =
        parseProject(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    if (!parsed.ok) {
        loaded.message = parsed.message;
        return loaded;
    }
    loaded.view = std::move(parsed.data.view);
    loaded.slots = std::move(parsed.data.slots);

    const fs::path folder = fs::absolute(path, ec).parent_path();

    // Each source file is parsed once, however many entries refer to it.
    std::map<fs::path, std::vector<Preset>> cache;
    const auto presetsIn = [&cache](const fs::path& file) -> const std::vector<Preset>& {
        const fs::path key = normalizedSource(file);
        auto it = cache.find(key);
        if (it == cache.end()) {
            std::vector<Preset> presets;
            std::error_code existsError;
            if (fs::is_regular_file(file, existsError)) {
                (void)importFile(file, presets);
            }
            it = cache.emplace(key, std::move(presets)).first;
        }
        return it->second;
    };

    for (const ProjectEntry& entry : parsed.data.entries) {
        // An absolute path from another system (C:/... read on Linux, or the
        // reverse) is not absolute here. It is not resolved against the
        // working directory - only the relative path can find such a file.
        std::vector<fs::path> candidates;
        if (entry.source.is_absolute()) {
            candidates.push_back(entry.source);
        }
        fs::path alternate;
        if (!entry.relative.empty()) {
            alternate = (folder / entry.relative).lexically_normal();
            if (candidates.empty() || normalizedSource(alternate) != normalizedSource(entry.source)) {
                candidates.push_back(alternate);
            }
        }

        const Preset* match = nullptr;
        bool foundDifferent = false;
        for (const fs::path& candidate : candidates) {
            for (const Preset& preset : presetsIn(candidate)) {
                const bool sameSlot =
                    entry.container == ContainerKind::Ka1File
                        ? preset.container == ContainerKind::Ka1File
                        : preset.container == entry.container && preset.sourceSlot == entry.slot;
                if (!sameSlot) {
                    continue;
                }
                if (preset.payloadSha256 == entry.sha256) {
                    match = &preset;
                    break;
                }
                foundDifferent = true;
                // A .SYX file may hold the same slot more than once; keep looking.
                if (entry.container != ContainerKind::SyxDump) {
                    break;
                }
            }
            if (match != nullptr) {
                break;
            }
        }

        if (match != nullptr) {
            loaded.presets.push_back(*match);
            ++loaded.present;
            continue;
        }

        // A placeholder: the reference, and nothing that pretends to be bytes.
        Preset placeholder;
        placeholder.sourceFile = entry.source;
        placeholder.alternateSource = alternate;
        placeholder.container = entry.container;
        placeholder.sourceSlot = entry.slot;
        placeholder.payloadSha256 = entry.sha256;
        placeholder.single.name = entry.name;
        placeholder.single.structuralSize = entry.size;
        placeholder.structureKnown = false;
        placeholder.sourceState = foundDifferent ? SourceState::Changed : SourceState::Missing;
        loaded.presets.push_back(std::move(placeholder));
        if (foundDifferent) {
            ++loaded.changed;
            loaded.problems.push_back("changed: " + describeEntry(entry));
        } else {
            ++loaded.missing;
            loaded.problems.push_back("missing: " + describeEntry(entry));
        }
    }

    loaded.ok = true;
    return loaded;
}

} // namespace k5000::library
