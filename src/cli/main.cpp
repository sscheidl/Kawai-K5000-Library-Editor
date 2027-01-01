// k5000cli - diagnostic tool over the same core libraries as the GUI.
//
// Read-only except for the commands that write NEW files - `extract`,
// `img-extract`, and the switch-gated `img-create` and `ka1-rename` - none of
// which overwrites an existing file. Source files are never modified.

#include "k5000/ka1/Parser.h"
#include "k5000/kaa/Bank.h"
#include "k5000/kaa/Writer.h"
#include "k5000/kc1/Multi.h"
#include "k5000/library/BankExport.h"
#include "k5000/library/DiskImage.h"
#include "k5000/library/Exporter.h"
#include "k5000/library/Importer.h"
#include "k5000/sysex/Frames.h"

#include "k5000/core/CommandStack.h"
#include "k5000/device/K5000Session.h"
#include "k5000/device/MidiPort.h"

#include <charconv>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::vector<std::uint8_t> readFile(const std::filesystem::path& path, bool& ok) {
    std::ifstream stream(path, std::ios::binary);
    ok = static_cast<bool>(stream);
    if (!ok) {
        return {};
    }
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(stream),
                                     std::istreambuf_iterator<char>());
}

void printDiagnostics(const std::vector<k5000::Diagnostic>& diagnostics,
                      const std::filesystem::path& source) {
    for (const auto& diagnostic : diagnostics) {
        std::cout << "  [" << k5000::toString(diagnostic.severity) << "] " << source.filename().string()
                  << ": " << diagnostic.message() << '\n';
    }
}

void printSupport(const k5000::FormatSupport& s) {
    std::cout << "  " << std::left << std::setw(6) << s.format << " parsing=" << std::setw(17)
              << k5000::toString(s.parsing) << " writing=" << std::setw(13) << k5000::toString(s.writing)
              << " conversion=" << k5000::toString(s.conversion) << '\n';
}

int commandFormats() {
    std::cout << "Format support (docs/OPEN_QUESTIONS.md Q4).\n"
                 "Write paths below GoldenTested are disabled.\n\n";
    printSupport(k5000::ka1::support());
    printSupport(k5000::kaa::support());
    printSupport(k5000::fat12::support());
    std::cout << "\nEvidence:\n"
              << "  KA1 parsing: " << k5000::ka1::support().parsingEvidence << '\n'
              << "  KAA parsing: " << k5000::kaa::support().parsingEvidence << '\n';
    return 0;
}

int commandInfoKa1(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    const auto result = k5000::ka1::parse(bytes);
    const auto& single = result.single;

    std::cout << path.filename().string() << '\n'
              << "  state           : " << k5000::toString(single.validationState) << '\n'
              << "  name            : \"" << single.name << "\"\n"
              << "  sources         : " << single.sourceCount << " (" << single.addSourceCount << " ADD, "
              << single.sourceCount - single.addSourceCount << " PCM)\n";

    if (result.structureKnown) {
        std::cout << "  structural size : " << single.structuralSize << " bytes\n"
                  << "  file size       : " << bytes.size() << " bytes\n"
                  << "  checksum        : stored 0x" << std::hex << std::uppercase
                  << static_cast<int>(single.checksumStored) << ", calculated 0x"
                  << static_cast<int>(single.checksumCalculated) << std::dec << std::nouppercase
                  << (single.checksumMatches() ? "  (match)" : "  (MISMATCH)") << '\n';
        for (const auto& source : single.sources) {
            std::cout << "    source " << source.index + 1 << ": " << k5000::ka1::toString(source.type)
                      << ", wave kit " << source.waveKit << '\n';
        }
    }

    printDiagnostics(single.diagnostics, path);
    return single.validationState == k5000::ValidationState::Valid ? 0 : 1;
}

int commandInfoKaa(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    const auto parsed = k5000::kaa::parseBank(bytes);
    const auto& bank = parsed.bank;

    std::cout << path.filename().string() << '\n'
              << "  state       : " << k5000::toString(bank.validationState) << '\n';
    if (!parsed.usable) {
        printDiagnostics(bank.diagnostics, path);
        return 1;
    }

    std::cout << "  base address: 0x" << std::hex << std::uppercase << bank.baseAddress << std::dec
              << std::nouppercase << '\n'
              << "  occupied    : " << bank.occupiedSlotCount() << " / " << k5000::kaa::kSlotCount
              << " slots\n"
              << "  used        : " << bank.usedBytes() << " / " << k5000::kaa::kPatchDataBudget << " bytes ("
              << bank.usedBytes() * 100 / k5000::kaa::kPatchDataBudget << "%)\n";

    const auto extraction = k5000::kaa::extractAll(bank, bytes);
    std::cout << "  extracted   : " << extraction.patches.size() << " patches";
    if (!extraction.failedSlots.empty()) {
        std::cout << ", " << extraction.failedSlots.size() << " slots FAILED";
    }
    std::cout << '\n';

    for (const auto& patch : extraction.patches) {
        std::cout << "    " << std::setw(3) << patch.slot + 1 << "  \"" << patch.single.name << "\"  "
                  << std::setw(5) << patch.single.structuralSize << " bytes  " << patch.single.sourceCount
                  << " src / " << patch.single.addSourceCount << " ADD  "
                  << k5000::toString(patch.single.validationState) << '\n';
    }

    printDiagnostics(bank.diagnostics, path);
    printDiagnostics(extraction.diagnostics, path);
    return extraction.failedSlots.empty() ? 0 : 1;
}

std::string sanitize(const std::string& name) {
    std::string out;
    for (char c : name) {
        const bool invalid = c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' ||
                             c == '|' || c == '?' || c == '*' || static_cast<unsigned char>(c) < 0x20;
        out.push_back(invalid ? '_' : c);
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) {
        out.pop_back();
    }
    return out.empty() ? std::string("unnamed") : out;
}

int commandExtract(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes,
                   const std::filesystem::path& outDir) {
    const auto parsed = k5000::kaa::parseBank(bytes);
    if (!parsed.usable) {
        std::cerr << "not a readable KAA bank\n";
        printDiagnostics(parsed.bank.diagnostics, path);
        return 1;
    }

    std::error_code ec;
    std::filesystem::create_directories(outDir, ec);
    if (ec) {
        std::cerr << "cannot create output directory: " << ec.message() << '\n';
        return 1;
    }

    const auto extraction = k5000::kaa::extractAll(parsed.bank, bytes);
    int written = 0;
    int skipped = 0;

    for (const auto& patch : extraction.patches) {
        k5000::library::Preset preset;
        preset.single = patch.single;
        preset.sourceFile = path;
        preset.container = k5000::library::ContainerKind::KaaBank;
        preset.sourceSlot = patch.slot;
        preset.structureKnown = true;

        char prefix[8];
        std::snprintf(prefix, sizeof(prefix), "A%03d_", patch.slot + 1);
        const auto target = outDir / (prefix + sanitize(patch.single.trimmedName()) + ".KA1");

        // The library exporter creates the file exclusively, verifies it by
        // reading it back, and promotes it with a no-replace rename, so an
        // existing file is never replaced - not even one that appears while
        // this runs (audit finding F6).
        const auto exported = k5000::library::exportKa1(preset, target);
        if (!exported.ok()) {
            std::cerr << "  " << target.filename().string() << ": " << exported.message << '\n';
            ++skipped;
            continue;
        }
        ++written;
    }

    std::cout << "extracted " << written << " patches to " << outDir.string() << '\n';
    if (skipped != 0) {
        std::cout << skipped << " skipped\n";
    }
    for (const auto& patch : extraction.patches) {
        if (patch.displacedKitsOffset) {
            std::cout << "  slot " << patch.slot + 1
                      << ": wave kits lie away from the patch header; taken from where the bank points\n";
        }
    }
    if (!extraction.failedSlots.empty()) {
        std::cout << extraction.failedSlots.size() << " occupied slots could not be read:\n";
        printDiagnostics(extraction.diagnostics, path);
    }
    return (skipped == 0 && extraction.failedSlots.empty()) ? 0 : 1;
}

int commandImage(const std::filesystem::path& path) {
    const auto opened = k5000::library::openImage(path);
    std::cout << path.filename().string() << '\n';
    if (!opened.usable) {
        std::cout << "  not readable: " << opened.message << '\n';
        printDiagnostics(opened.image.diagnostics, path);
        return 1;
    }
    const auto& image = opened.image;
    std::cout << "  state  : " << k5000::toString(image.validationState) << '\n'
              << "  label  : \"" << image.volumeLabel << "\"\n"
              << "  free   : " << image.freeBytes() << " of " << image.totalDataBytes() << " bytes"
              << (image.fatCopiesMatch ? "" : "  (FAT copies differ)") << '\n';
    for (const auto& file : image.files) {
        std::cout << "    " << std::left << std::setw(24) << (file.path + (file.directory ? "/" : ""))
                  << std::right << std::setw(8) << file.size << "  " << std::setw(4) << file.clusters.size()
                  << " cl" << (file.fragmented ? "  fragmented" : "") << "  " << k5000::toString(file.state)
                  << '\n';
        printDiagnostics(file.diagnostics, path);
    }
    printDiagnostics(image.diagnostics, path);
    return image.validationState == k5000::ValidationState::Valid ? 0 : 1;
}

int commandImageExtract(const std::filesystem::path& path, const std::filesystem::path& outDir) {
    const auto opened = k5000::library::openImage(path);
    if (!opened.usable) {
        std::cerr << "not a readable 1.44 MB FAT12 image: " << opened.message << '\n';
        return 1;
    }
    std::error_code ec;
    std::filesystem::create_directories(outDir, ec);
    if (ec) {
        std::cerr << "cannot create output directory: " << ec.message() << '\n';
        return 1;
    }
    int written = 0;
    int refused = 0;
    for (const auto& result : k5000::library::extractAllImageFiles(opened, outDir)) {
        if (result.ok()) {
            ++written;
        } else {
            ++refused;
            std::cerr << "  " << result.target.filename().string() << ": " << result.message << '\n';
        }
    }
    std::cout << "extracted " << written << " files to " << outDir.string() << '\n';
    if (refused != 0) {
        std::cout << refused << " not extracted\n";
    }
    return refused == 0 ? 0 : 1;
}

int commandImageCreate(const std::vector<std::string>& args) {
    // args: --experimental <out.IMG> <file>...
    if (args.size() < 3 || args[0] != "--experimental") {
        std::cerr << "img-create writes a disk image, which is Experimental (decision Q4).\n"
                     "Run it as: k5000cli img-create --experimental <new.IMG> <file>...\n";
        return 2;
    }
    const std::filesystem::path target(args[1]);
    k5000::library::ImageEdit edit;
    edit.bytes = k5000::fat12::build(edit.model).bytes;
    for (std::size_t i = 2; i < args.size(); ++i) {
        const std::filesystem::path source(args[i]);
        std::string why;
        const auto name = k5000::fat12::makeShortName(source.filename().string(), why);
        if (!name) {
            std::cerr << source.filename().string() << ": " << why << " - rename the file first\n";
            return 1;
        }
        std::vector<std::uint8_t> data;
        const auto read = k5000::library::readFileForImage(source, data);
        if (!read.ok) {
            std::cerr << source.filename().string() << ": " << read.message << '\n';
            return 1;
        }
        const auto added = k5000::library::addFile(edit, *name, std::move(data), 0, 0x0021);
        if (!added.ok) {
            std::cerr << source.filename().string() << ": " << added.message << '\n';
            return 1;
        }
    }
    const auto saved = k5000::library::saveImageAs(edit, target);
    if (!saved.ok()) {
        std::cerr << "not written: " << saved.message << '\n';
        return 1;
    }
    std::cout << "wrote " << target.string() << " (" << saved.message
              << "; image writing: " << k5000::toString(k5000::fat12::support().writing) << ")\n";
    return 0;
}

int commandKa1Rename(const std::vector<std::string>& args) {
    // args: --experimental <in.KA1> <new.KA1> <name>
    if (args.size() != 4 || args[0] != "--experimental") {
        std::cerr
            << "ka1-rename writes a renamed KA1. The writer is GoldenTested against the corpus but not\n"
               "tried on a K5000, so it still needs its switch.\n"
               "Run it as: k5000cli ka1-rename --experimental <in.KA1> <new.KA1> <name>\n";
        return 2;
    }
    const std::filesystem::path source(args[1]);
    const std::filesystem::path target(args[2]);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(source, ec)) {
        std::cerr << source.string() << ": not a file\n";
        return 1;
    }
    const k5000::library::ImportResult imported = k5000::library::importPaths({source});
    if (imported.presets.size() != 1 || imported.presets.front().sourceSlot.has_value()) {
        std::cerr << source.filename().string()
                  << ": not a single KA1 patch (to rename a bank slot, extract it first)\n";
        return 1;
    }
    const k5000::library::Preset& preset = imported.presets.front();
    const auto written = k5000::library::exportRenamedKa1(preset, args[3], target);
    if (!written.ok()) {
        std::cerr << "not written (" << k5000::library::toString(written.outcome) << "): " << written.message
                  << '\n';
        return 1;
    }
    std::cout << "wrote " << target.string() << ": \"" << preset.single.trimmedName() << "\" -> \"" << args[3]
              << "\" (" << written.message
              << "; KA1 writing: " << k5000::toString(k5000::ka1::support().writing) << ")\n";
    return 0;
}

int commandSysex(const std::filesystem::path& path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size > 8u * 1024u * 1024u) {
        std::cerr << path.string() << ": not readable, or larger than 8 MiB\n";
        return 1;
    }
    bool ok = false;
    const auto bytes = readFile(path, ok);
    if (!ok) {
        std::cerr << "cannot read " << path.string() << '\n';
        return 1;
    }
    const auto split = k5000::sysex::splitFrames(bytes, bytes.size() + 2);
    std::cout << path.filename().string() << ": " << bytes.size() << " bytes, " << split.frames.size()
              << " SysEx message(s)\n";
    std::size_t index = 0;
    for (const auto& frame : split.frames) {
        std::cout << "  #" << ++index << "  " << frame.size() << " bytes  header";
        for (std::size_t i = 0; i < frame.size() && i < 10; ++i) {
            std::cout << ' ' << std::hex << std::setw(2) << std::setfill('0') << int{frame[i]};
        }
        std::cout << std::dec << std::setfill(' ') << '\n';
    }
    for (const auto& report : split.reports) {
        std::cout << "  [problem] " << k5000::sysex::toString(report.problem) << " (" << report.bytes
                  << " bytes)\n";
    }
    if (split.endsInsideFrame) {
        std::cout << "  [problem] the file ends inside a message\n";
    }
    return split.reports.empty() && !split.endsInsideFrame ? 0 : 1;
}

std::optional<std::vector<std::uint8_t>> readSmallFile(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) ||
        std::filesystem::file_size(path, ec) > 8u * 1024u * 1024u) {
        std::cerr << path.string() << ": not a file, or larger than 8 MiB\n";
        return std::nullopt;
    }
    bool ok = false;
    auto bytes = readFile(path, ok);
    if (!ok) {
        std::cerr << "cannot read " << path.string() << '\n';
        return std::nullopt;
    }
    return bytes;
}

int commandKca(const std::filesystem::path& path, const std::optional<std::filesystem::path>& outDir) {
    const auto bytes = readSmallFile(path);
    if (!bytes) {
        return 1;
    }
    std::vector<std::vector<std::uint8_t>> records;
    std::vector<k5000::kc1::Multi> multis;
    if (bytes->size() == k5000::kc1::kBankSize) {
        const auto bank = k5000::kc1::parseMultiBank(*bytes);
        multis = bank.multis;
    } else {
        multis.push_back(k5000::kc1::parseMulti(*bytes));
    }
    std::cout << path.filename().string() << ": " << multis.size()
              << " Multi(s) (Multi reading: " << k5000::toString(k5000::kc1::support().parsing) << ")\n";
    int problems = 0;
    for (std::size_t i = 0; i < multis.size(); ++i) {
        const auto& m = multis[i];
        std::cout << "  " << std::setw(2) << i + 1 << "  " << std::left << std::setw(8) << m.trimmedName()
                  << std::right << "  " << k5000::toString(m.validationState) << "  sections:";
        for (const auto& section : m.sections) {
            std::cout << ' ' << section.instrument.label() << (section.active ? "" : "(muted)");
        }
        std::cout << '\n';
        problems += m.validationState == k5000::ValidationState::Valid ? 0 : 1;
    }
    if (!outDir) {
        return problems == 0 ? 0 : 1;
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(*outDir, ec)) {
        std::cerr << "the output directory does not exist\n";
        return 1;
    }
    int written = 0;
    for (std::size_t i = 0; i < multis.size(); ++i) {
        if (multis[i].rawPayload.size() != k5000::kc1::kMultiSize) {
            continue;
        }
        char prefix[8];
        std::snprintf(prefix, sizeof(prefix), "M%02zu_", i + 1);
        const auto target = *outDir / (prefix + sanitize(multis[i].trimmedName()) + ".KC1");
        // A byte-exact slice of the bank: nothing is recomputed.
        const auto result = k5000::library::writeNewFileExactly(multis[i].rawPayload, target);
        if (result.ok()) {
            ++written;
        } else {
            std::cerr << "  " << target.filename().string() << ": " << result.message << '\n';
        }
    }
    std::cout << written << " KC1 file(s) written\n";
    return written == static_cast<int>(multis.size()) ? 0 : 1;
}

int commandSyxExtract(const std::filesystem::path& path, const std::filesystem::path& outDir) {
    const auto imported = k5000::library::importPaths({path});
    std::error_code ec;
    if (!std::filesystem::is_directory(outDir, ec)) {
        std::cerr << "the output directory does not exist\n";
        return 1;
    }
    for (const auto& report : imported.files) {
        std::cout << report.path.filename().string() << ": " << report.message << '\n';
    }
    std::vector<k5000::library::ExportItem> items;
    for (const auto& preset : imported.presets) {
        if (preset.usable()) {
            items.push_back(
                {std::make_shared<const k5000::library::Preset>(preset),
                 preset.sourceSlotLabel() + "_" + sanitize(preset.single.trimmedName()) + ".KA1"});
        }
    }
    int failed = 0;
    for (const auto& result : k5000::library::exportBatch(items, outDir)) {
        if (!result.ok()) {
            ++failed;
            std::cerr << "  " << result.target.filename().string() << ": " << result.message << '\n';
        }
    }
    std::cout << items.size() - static_cast<std::size_t>(failed) << " KA1 file(s) written\n";
    return failed == 0 && !imported.presets.empty() ? 0 : 1;
}

int commandKaaBuild(const std::vector<std::string>& args) {
    // args: --experimental <new.KAA> <in.KA1>...   (slot 1, 2, ... in order)
    if (args.size() < 3 || args[0] != "--experimental") {
        std::cerr << "kaa-build writes a bank, which is Experimental (decision Q4).\n"
                     "Run it as: k5000cli kaa-build --experimental <new.KAA> <in.KA1>...\n";
        return 2;
    }
    k5000::library::Workspace workspace;
    k5000::CommandStack stack;
    int slot = 0;
    for (std::size_t i = 2; i < args.size(); ++i) {
        const auto imported = k5000::library::importPaths({std::filesystem::path(args[i])});
        if (imported.presets.size() != 1 || imported.presets.front().sourceSlot) {
            std::cerr << args[i] << ": not a single KA1 patch\n";
            return 1;
        }
        const auto preset = std::make_shared<const k5000::library::Preset>(imported.presets.front());
        if (slot >= k5000::library::kSlotsPerBank) {
            std::cerr << "more than 128 patches\n";
            return 1;
        }
        const auto plan = workspace.planPlace({preset}, {k5000::library::BankId::A, slot});
        if (!plan.ok || !workspace.apply(plan, stack)) {
            std::cerr << args[i] << ": " << (plan.message.empty() ? "could not be placed" : plan.message)
                      << '\n';
            return 1;
        }
        ++slot;
    }
    const auto saved = k5000::library::saveBankAsKaa(workspace, k5000::library::BankId::A, args[1]);
    if (!saved.ok()) {
        std::cerr << "not written: " << saved.message << '\n';
        return 1;
    }
    std::cout << "wrote " << args[1] << " (" << saved.message
              << "; KAA writing: " << k5000::toString(k5000::kaa::support().writing) << ")\n";
    return 0;
}

int commandToSyx(const std::vector<std::string>& args) {
    // args: --experimental <in.KA1|in.KAA> <new.SYX> <bank A|D|E|F> [slot 1..128] [channel 1..16]
    if (args.size() < 4 || args[0] != "--experimental") {
        std::cerr << "to-syx writes SysEx, which is Experimental (decision Q4).\n"
                     "Run it as: k5000cli to-syx --experimental <in.KA1|in.KAA> <new.SYX> <A|D|E|F> [slot] "
                     "[channel]\n";
        return 2;
    }
    const auto bank = args[3].size() == 1 ? k5000::library::bankFromLetter(args[3][0]) : std::nullopt;
    if (!bank) {
        std::cerr << "the bank must be A, D, E or F\n";
        return 2;
    }
    const auto number = [](const std::string& text, int low, int high) -> std::optional<int> {
        try {
            const int value = std::stoi(text);
            return value >= low && value <= high ? std::optional<int>(value) : std::nullopt;
        } catch (...) {
            return std::nullopt;
        }
    };
    const auto slot = args.size() > 4 ? number(args[4], 1, 128) : std::optional<int>(1);
    const auto channel = args.size() > 5 ? number(args[5], 1, 16) : std::optional<int>(1);
    if (!slot || !channel) {
        std::cerr << "the slot must be 1 to 128 and the channel 1 to 16\n";
        return 2;
    }
    const auto imported = k5000::library::importPaths({std::filesystem::path(args[1])});
    if (imported.presets.empty() || imported.files.size() != 1) {
        std::cerr << args[1] << ": no preset could be read\n";
        return 1;
    }
    // Nothing may be left out quietly: a bank whose slots did not all read
    // cleanly is refused whole, not converted without them.
    const auto& report = imported.files.front();
    if (report.outcome != k5000::library::FileOutcome::Imported || report.occupiedSlotsFailed != 0) {
        std::cerr << args[1] << ": not converted - " << report.message
                  << " (every slot must read as Valid; nothing is left out)\n";
        return 1;
    }
    k5000::library::ExportResult written;
    if (imported.presets.size() == 1 && !imported.presets.front().sourceSlot) {
        written = k5000::library::exportSyxSingle(imported.presets.front(), *bank, *slot - 1,
                                                  static_cast<std::uint8_t>(*channel - 1), args[2]);
    } else {
        // A bank: every slot keeps its number. A .SYX holding several banks or
        // the same slot twice cannot become one bank dump.
        const char firstBank = imported.presets.front().sourceBank;
        k5000::library::Workspace workspace;
        k5000::CommandStack stack;
        for (const auto& preset : imported.presets) {
            if (!preset.sourceSlot || preset.sourceBank != firstBank) {
                std::cerr << args[1] << ": holds more than one bank; convert one bank at a time\n";
                return 1;
            }
            const auto shared = std::make_shared<const k5000::library::Preset>(preset);
            const auto plan = workspace.planPlace({shared}, {*bank, *preset.sourceSlot});
            if (!plan.ok || !workspace.apply(plan, stack)) {
                std::cerr << args[1] << ": slot " << *preset.sourceSlot + 1
                          << " appears more than once; nothing was written\n";
                return 1;
            }
        }
        written =
            k5000::library::saveBankAsSyx(workspace, *bank, static_cast<std::uint8_t>(*channel - 1), args[2]);
    }
    if (!written.ok()) {
        std::cerr << "not written: " << written.message << '\n';
        return 1;
    }
    std::cout << "wrote " << args[2] << " (" << written.message
              << "; SysEx writing: " << k5000::toString(k5000::sysex::support().writing) << ")\n";
    return 0;
}

/// List the system's MIDI ports. Nothing is opened and nothing is sent.
int commandMidiPorts() {
    const std::unique_ptr<k5000::device::MidiPort> port = k5000::device::makeSystemMidiPort();
    if (!port) {
        std::cout << "This build has no MIDI port.\n";
        return 1;
    }
    std::cout << port->backendName() << '\n';
    if (!port->refresh()) {
        std::cerr << "The MIDI ports could not be listed: " << port->lastError() << '\n';
        return 1;
    }
    std::cout << "Inputs (" << port->inputs().size() << "):\n";
    for (const std::string& name : port->inputs()) {
        std::cout << "  " << name << '\n';
    }
    std::cout << "Outputs (" << port->outputs().size() << "):\n";
    for (const std::string& name : port->outputs()) {
        std::cout << "  " << name << '\n';
    }
    return 0;
}

// --- the K5000 on a real MIDI port -------------------------------------------------
// For scripted hardware checks. Ports are named as `midi-ports` lists them, or
// "-" for none.

std::optional<std::size_t> findPort(const std::vector<std::string>& names, const std::string& wanted) {
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i] == wanted) {
            return i;
        }
    }
    return std::nullopt;
}

std::unique_ptr<k5000::device::MidiPort> openPorts(const std::string& in, const std::string& out) {
    std::unique_ptr<k5000::device::MidiPort> port = k5000::device::makeSystemMidiPort();
    if (!port) {
        std::cerr << "This build has no MIDI port.\n";
        return nullptr;
    }
    if (!port->refresh()) {
        std::cerr << "The MIDI ports could not be listed: " << port->lastError() << '\n';
        return nullptr;
    }
    const auto input = in == "-" ? std::nullopt : findPort(port->inputs(), in);
    const auto output = out == "-" ? std::nullopt : findPort(port->outputs(), out);
    if ((in != "-" && !input) || (out != "-" && !output)) {
        std::cerr << "No such MIDI port: " << (in != "-" && !input ? in : out) << '\n';
        return nullptr;
    }
    if (!port->open(input, output)) {
        std::cerr << "The MIDI ports were not opened: " << port->lastError() << '\n';
        return nullptr;
    }
    return port;
}

std::string hex(std::span<const std::uint8_t> bytes, std::size_t limit = 24) {
    std::ostringstream text;
    text << std::hex << std::uppercase << std::setfill('0');
    for (std::size_t i = 0; i < bytes.size() && i < limit; ++i) {
        text << (i ? " " : "") << std::setw(2) << static_cast<int>(bytes[i]);
    }
    if (bytes.size() > limit) {
        text << " ... " << std::setw(2) << static_cast<int>(bytes.back()) << std::dec << " (" << bytes.size()
             << " bytes)";
    }
    return text.str();
}

std::optional<int> toInt(const std::string& text, int base = 10) {
    int value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, base);
    return error == std::errc() && end == text.data() + text.size() ? std::optional(value) : std::nullopt;
}

/// The unit channel as the user counts it, 1..16; -1 when it is not one.
int channelArg(const std::vector<std::string>& args, std::size_t index) {
    if (index >= args.size()) {
        return 0;
    }
    const auto value = toInt(args[index]);
    return value && *value >= 1 && *value <= 16 ? *value - 1 : -1;
}

std::optional<k5000::sysex::SingleBank> bankArg(const std::string& letter) {
    using k5000::sysex::SingleBank;
    return letter == "A"   ? std::optional(SingleBank::A)
           : letter == "D" ? std::optional(SingleBank::D)
           : letter == "E" ? std::optional(SingleBank::E)
           : letter == "F" ? std::optional(SingleBank::F)
                           : std::nullopt;
}

/// Send the given bytes (if any) and print everything that arrives for `ms`.
/// What is sent is the caller's business: this is the raw tool.
int commandMidiRaw(const std::vector<std::string>& args) {
    const auto ms = args.size() >= 3 ? toInt(args[2]) : std::nullopt;
    if (!ms || *ms < 0 || *ms > 600000) {
        return 2;
    }
    std::vector<std::uint8_t> out;
    for (std::size_t i = 3; i < args.size(); ++i) {
        const auto byte = toInt(args[i], 16);
        if (!byte || *byte < 0 || *byte > 255) {
            std::cerr << "Not a hex byte: " << args[i] << '\n';
            return 2;
        }
        out.push_back(static_cast<std::uint8_t>(*byte));
    }
    const auto port = openPorts(args[0], args[1]);
    if (!port) {
        return 1;
    }
    k5000::device::SteadyClock clock;
    if (!out.empty()) {
        std::cout << "sent      " << hex(out, 64) << '\n';
        if (port->send(out) != k5000::device::PortStatus::Ok) {
            std::cerr << "Send failed: " << port->lastError() << '\n';
            return 1;
        }
    }
    k5000::sysex::FrameAssembler assembler(512 * 1024);
    std::size_t total = 0;
    int frames = 0;
    while (clock.nowMs() < static_cast<std::uint64_t>(*ms)) {
        std::vector<std::uint8_t> in;
        if (port->poll(in) != k5000::device::PortStatus::Ok) {
            std::cerr << "Receive failed: " << port->lastError() << '\n';
            return 1;
        }
        total += in.size();
        if (!in.empty()) {
            std::cout << "bytes     " << std::setw(6) << clock.nowMs() << " ms  " << hex(in, 32) << '\n';
        }
        assembler.feed(in);
        while (assembler.hasFrame()) {
            const k5000::sysex::Frame frame = assembler.takeFrame();
            std::cout << "received  " << std::setw(6) << clock.nowMs() << " ms  "
                      << k5000::sysex::toString(k5000::sysex::classify(frame).type) << "  " << hex(frame)
                      << '\n';
            ++frames;
        }
        for (const k5000::sysex::StreamReport& report : assembler.takeReports()) {
            std::cout << "stream    " << k5000::sysex::toString(report.problem) << ", " << report.bytes
                      << " bytes\n";
        }
        clock.waitMs(2);
    }
    std::cout << frames << " SysEx message(s), " << total << " bytes in " << *ms << " ms\n";
    return frames > 0 ? 0 : 3;
}

int commandMidiIdentify(const std::vector<std::string>& args) {
    const int channel = channelArg(args, 2);
    if (channel < 0) {
        return 2;
    }
    const auto port = openPorts(args[0], args[1]);
    if (!port) {
        return 1;
    }
    k5000::device::SteadyClock clock;
    k5000::device::SessionOptions options;
    options.channel = static_cast<std::uint8_t>(channel);
    k5000::device::K5000Session session(*port, clock, options);
    const auto identity = session.identify();
    if (!identity) {
        std::cout << "No identity reply on unit channel " << channel + 1 << ".\n";
        return 3;
    }
    const char* model = identity->model == k5000::sysex::Model::K5000W   ? "K5000W"
                        : identity->model == k5000::sysex::Model::K5000S ? "K5000S"
                        : identity->model == k5000::sysex::Model::K5000R ? "K5000R"
                                                                         : "unknown model";
    std::cout << model << ", ME-1 " << (identity->me1Installed ? "installed" : "not installed") << '\n';
    return 0;
}

/// Request one Single or a bank and save the dump as it arrived.
/// `midi-get <in> <out> M <number|all> <new.SYX>`: one Multi or all 64.
int commandMidiGetMultis(const std::vector<std::string>& args) {
    const bool whole = args[3] == "all";
    const auto number = whole ? std::optional(1) : toInt(args[3]);
    const int channel = channelArg(args, 5);
    if (!number || *number < 1 || *number > k5000::sysex::kMultisPerBank || channel < 0) {
        return 2;
    }
    const std::filesystem::path target(args[4]);
    if (std::filesystem::exists(target)) {
        std::cerr << "Refused: " << target.string() << " exists.\n";
        return 1;
    }
    const auto port = openPorts(args[0], args[1]);
    if (!port) {
        return 1;
    }
    k5000::device::SteadyClock clock;
    k5000::device::SessionOptions options;
    options.channel = static_cast<std::uint8_t>(channel);
    k5000::device::K5000Session session(*port, clock, options);
    const std::uint64_t started = clock.nowMs();
    const k5000::device::MultisReply reply =
        whole ? session.requestMultiBank() : session.requestMulti(*number - 1);
    const std::uint64_t took = clock.nowMs() - started;
    if (reply.outcome != k5000::device::RequestOutcome::Received) {
        std::cout << k5000::device::toString(reply.outcome);
        if (reply.outcome == k5000::device::RequestOutcome::PortError) {
            std::cout << ": " << port->lastError();
        }
        std::cout << " (" << took << " ms)\n";
        return 3;
    }
    const k5000::library::ExportResult written = k5000::library::writeNewFileExactly(reply.frame, target);
    if (!written.ok()) {
        std::cerr << "Not saved: " << written.message << '\n';
        return 1;
    }
    std::cout << "received " << reply.frame.size() << " bytes in " << took
              << " ms: " << reply.decoded.multis.size() << " Multi(s), "
              << k5000::toString(reply.decoded.validationState) << '\n';
    for (const k5000::sysex::DumpMulti& multi : reply.decoded.multis) {
        std::cout << "  " << std::setw(2) << multi.number + 1 << "  " << multi.multi.trimmedName() << "  "
                  << k5000::toString(multi.multi.validationState) << '\n';
    }
    return 0;
}

int commandMidiGet(const std::vector<std::string>& args) {
    if (args[2] == "M") {
        return commandMidiGetMultis(args);
    }
    const auto bank = bankArg(args[2]);
    const bool whole = args[3] == "all";
    const auto slot = whole ? std::optional(1) : toInt(args[3]);
    const int channel = channelArg(args, 5);
    if (!bank || !slot || *slot < 1 || *slot > 128 || channel < 0) {
        return 2;
    }
    const std::filesystem::path target(args[4]);
    if (std::filesystem::exists(target)) {
        std::cerr << "Refused: " << target.string() << " exists.\n";
        return 1;
    }
    const auto port = openPorts(args[0], args[1]);
    if (!port) {
        return 1;
    }
    k5000::device::SteadyClock clock;
    k5000::device::SessionOptions options;
    options.channel = static_cast<std::uint8_t>(channel);
    k5000::device::K5000Session session(*port, clock, options);
    const std::uint64_t started = clock.nowMs();
    const k5000::device::SinglesReply reply =
        whole ? session.requestSingleBank(*bank) : session.requestSingle(*bank, *slot - 1);
    const std::uint64_t took = clock.nowMs() - started;
    if (reply.outcome != k5000::device::RequestOutcome::Received) {
        std::cout << k5000::device::toString(reply.outcome);
        if (reply.outcome == k5000::device::RequestOutcome::PortError) {
            std::cout << ": " << port->lastError();
        }
        std::cout << " (" << took << " ms, " << reply.ignored << " other message(s) ignored)\n";
        return 3;
    }
    const k5000::library::ExportResult written = k5000::library::writeNewFileExactly(reply.frame, target);
    if (!written.ok()) {
        std::cerr << "Not saved: " << written.message << '\n';
        return 1;
    }
    std::cout << "received " << reply.frame.size() << " bytes in " << took
              << " ms: " << reply.decoded.singles.size() << " preset(s), "
              << k5000::toString(reply.decoded.validationState) << ", "
              << reply.decoded.unreadableSlots.size() << " unreadable, " << reply.ignored
              << " other message(s) ignored\n";
    for (const k5000::sysex::DumpSingle& single : reply.decoded.singles) {
        std::cout << "  " << k5000::sysex::bankLetter(reply.decoded.bank) << std::setw(3) << std::setfill('0')
                  << single.slot + 1 << std::setfill(' ') << "  " << single.single.trimmedName() << "  "
                  << k5000::toString(single.single.validationState) << '\n';
    }
    for (const k5000::Diagnostic& diagnostic : reply.decoded.diagnostics) {
        std::cout << "  [" << k5000::toString(diagnostic.severity) << "] " << diagnostic.message() << '\n';
    }
    return 0;
}

/// Send the Single and Multi dumps of a .SYX file to the instrument, byte for byte as
/// they are in the file. Overwrites the instrument's working memory.
int commandMidiSend(const std::vector<std::string>& args) {
    bool ok = false;
    const std::vector<std::uint8_t> bytes = readFile(std::filesystem::path(args[2]), ok);
    if (!ok) {
        std::cerr << "Cannot read " << args[2] << '\n';
        return 1;
    }
    const bool waitReply = args.size() == 4 && args[3] == "--wait-reply";
    const k5000::sysex::SplitResult split = k5000::sysex::splitFrames(bytes, 512 * 1024);
    if (split.frames.empty() || split.endsInsideFrame || !split.reports.empty()) {
        std::cerr << "Refused: the file is not a clean sequence of SysEx messages.\n";
        return 1;
    }
    for (const k5000::sysex::Frame& frame : split.frames) {
        const k5000::sysex::MessageType type = k5000::sysex::classify(frame).type;
        const bool single = type == k5000::sysex::MessageType::OneSingleDump ||
                            type == k5000::sysex::MessageType::SingleBlockDump;
        const bool multi = type == k5000::sysex::MessageType::OneMultiDump ||
                           type == k5000::sysex::MessageType::MultiBlockDump;
        const k5000::ValidationState state = single  ? k5000::sysex::decodeSingles(frame).validationState
                                             : multi ? k5000::sysex::decodeMultis(frame).validationState
                                                     : k5000::ValidationState::Malformed;
        if ((!single && !multi) || state != k5000::ValidationState::Valid) {
            std::cerr << "Refused: only Single and Multi dumps that read as Valid are sent ("
                      << k5000::sysex::toString(type) << ", " << k5000::toString(state) << ").\n";
            return 1;
        }
    }
    const auto port = openPorts(waitReply ? args[0] : std::string("-"), args[1]);
    if (!port) {
        return 1;
    }
    k5000::device::SteadyClock clock;
    for (const k5000::sysex::Frame& frame : split.frames) {
        const std::uint64_t started = clock.nowMs();
        if (port->send(frame) != k5000::device::PortStatus::Ok) {
            std::cerr << "Send failed: " << port->lastError() << '\n';
            return 1;
        }
        std::cout << "sent " << frame.size() << " bytes in " << clock.nowMs() - started << " ms ("
                  << k5000::sysex::toString(k5000::sysex::classify(frame).type) << ")\n";
        if (waitReply) {
            k5000::device::Receiver receiver(*port, clock);
            const k5000::device::WaitResult wait =
                receiver.collect([](const k5000::sysex::Frame&) { return k5000::device::Verdict::Finish; },
                                 {5000, 5000, 5, 64 * 1024, 64});
            if (wait.finished()) {
                std::cout << "  reply: "
                          << k5000::sysex::toString(k5000::sysex::classify(wait.accepted.front()).type)
                          << "  " << hex(wait.accepted.front()) << '\n';
            } else {
                std::cout << "  no reply within 5 s\n";
            }
        }
    }
    return 0;
}

int usage() {
    std::cerr << "k5000cli - K5000 Librarian diagnostic tool\n\n"
                 "  k5000cli formats\n"
                 "  k5000cli midi-ports\n"
                 "  k5000cli midi-raw <in|-> <out|-> <milliseconds> [hex byte]...\n"
                 "  k5000cli midi-identify <in> <out> [channel]\n"
                 "  k5000cli midi-get <in> <out> <A|D|E|F> <slot|all> <new.SYX> [channel]\n"
                 "  k5000cli midi-get <in> <out> M <number|all> <new.SYX> [channel]\n"
                 "  k5000cli midi-send --experimental <in|-> <out> <file.SYX> [--wait-reply]\n"
                 "  k5000cli info <file.KA1|file.KAA>\n"
                 "  k5000cli extract <file.KAA> <output-directory>\n"
                 "  k5000cli img <file.IMG>\n"
                 "  k5000cli img-extract <file.IMG> <output-directory>\n"
                 "  k5000cli img-create --experimental <new.IMG> <file>...\n"
                 "  k5000cli ka1-rename --experimental <in.KA1> <new.KA1> <name>\n"
                 "  k5000cli syx <file.SYX>\n"
                 "  k5000cli syx-extract <file.SYX> <output-directory>\n"
                 "  k5000cli kca <file.KCA|file.KC1>\n"
                 "  k5000cli kca-extract --experimental <file.KCA> <output-directory>\n"
                 "  k5000cli kaa-build --experimental <new.KAA> <in.KA1>...\n"
                 "  k5000cli to-syx --experimental <in.KA1|in.KAA> <new.SYX> <A|D|E|F> [slot] [channel]\n\n"
                 "Input files are never modified. Extraction never overwrites.\n";
    return 2;
}

} // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    if (args.empty()) {
        return usage();
    }

    if (args[0] == "formats") {
        return commandFormats();
    }
    if (args[0] == "midi-ports" && args.size() == 1) {
        return commandMidiPorts();
    }
    const std::vector<std::string> rest(args.begin() + 1, args.end());
    if (args[0] == "midi-raw" && args.size() >= 4) {
        const int result = commandMidiRaw(rest);
        return result == 2 ? usage() : result;
    }
    if (args[0] == "midi-identify" && (args.size() == 3 || args.size() == 4)) {
        const int result = commandMidiIdentify(rest);
        return result == 2 ? usage() : result;
    }
    if (args[0] == "midi-get" && (args.size() == 6 || args.size() == 7)) {
        const int result = commandMidiGet(rest);
        return result == 2 ? usage() : result;
    }
    if (args[0] == "midi-send") {
        // Sending overwrites the instrument's working memory (decision Q4).
        if ((args.size() != 5 && args.size() != 6) || args[1] != "--experimental") {
            std::cerr << "midi-send overwrites the instrument's working memory and needs --experimental.\n";
            return 2;
        }
        return commandMidiSend(std::vector<std::string>(args.begin() + 2, args.end()));
    }

    if (args[0] == "img" && args.size() == 2) {
        return commandImage(std::filesystem::path(args[1]));
    }
    if (args[0] == "img-create") {
        return commandImageCreate(std::vector<std::string>(args.begin() + 1, args.end()));
    }
    if (args[0] == "syx-extract" && args.size() == 3) {
        return commandSyxExtract(std::filesystem::path(args[1]), std::filesystem::path(args[2]));
    }
    if (args[0] == "kca" && args.size() == 2) {
        return commandKca(std::filesystem::path(args[1]), std::nullopt);
    }
    if (args[0] == "kca-extract") {
        // The KC1 boundaries come from the Hypothesis-level Multi layout, so a
        // slice is written only on request (decision Q4).
        if (args.size() != 4 || args[1] != "--experimental") {
            std::cerr << "kca-extract relies on the Multi layout, which is Experimental (decision Q4).\n"
                         "Run it as: k5000cli kca-extract --experimental <file.KCA> <output-directory>\n";
            return 2;
        }
        return commandKca(std::filesystem::path(args[2]), std::filesystem::path(args[3]));
    }
    if (args[0] == "kaa-build") {
        return commandKaaBuild(std::vector<std::string>(args.begin() + 1, args.end()));
    }
    if (args[0] == "to-syx") {
        return commandToSyx(std::vector<std::string>(args.begin() + 1, args.end()));
    }
    if (args[0] == "syx" && args.size() == 2) {
        return commandSysex(std::filesystem::path(args[1]));
    }
    if (args[0] == "ka1-rename") {
        return commandKa1Rename(std::vector<std::string>(args.begin() + 1, args.end()));
    }
    if (args[0] == "img-extract" && args.size() == 3) {
        return commandImageExtract(std::filesystem::path(args[1]), std::filesystem::path(args[2]));
    }

    if ((args[0] == "info" && args.size() == 2) || (args[0] == "extract" && args.size() == 3)) {
        const std::filesystem::path path(args[1]);
        bool ok = false;
        const auto bytes = readFile(path, ok);
        if (!ok) {
            std::cerr << "cannot read " << path.string() << '\n';
            return 1;
        }

        if (args[0] == "extract") {
            return commandExtract(path, bytes, std::filesystem::path(args[2]));
        }
        return bytes.size() == k5000::kaa::kFileSize ? commandInfoKaa(path, bytes)
                                                     : commandInfoKa1(path, bytes);
    }

    return usage();
}
