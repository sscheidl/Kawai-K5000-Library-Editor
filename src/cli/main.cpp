// k5000cli - diagnostic tool over the same core libraries as the GUI.
//
// Read-only except for the commands that write NEW files - `extract`,
// `img-extract`, and the Experimental `img-create` and `ka1-rename` - none of
// which overwrites an existing file. Source files are never modified.

#include "k5000/ka1/Parser.h"
#include "k5000/kaa/Bank.h"
#include "k5000/library/DiskImage.h"
#include "k5000/library/Exporter.h"
#include "k5000/library/Importer.h"
#include "k5000/sysex/Frames.h"

#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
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
        std::cerr << "ka1-rename writes a renamed KA1, which is Experimental (decision Q4).\n"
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

int usage() {
    std::cerr << "k5000cli - K5000 Librarian diagnostic tool\n\n"
                 "  k5000cli formats\n"
                 "  k5000cli info <file.KA1|file.KAA>\n"
                 "  k5000cli extract <file.KAA> <output-directory>\n"
                 "  k5000cli img <file.IMG>\n"
                 "  k5000cli img-extract <file.IMG> <output-directory>\n"
                 "  k5000cli img-create --experimental <new.IMG> <file>...\n"
                 "  k5000cli ka1-rename --experimental <in.KA1> <new.KA1> <name>\n"
                 "  k5000cli syx <file.SYX>\n\n"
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

    if (args[0] == "img" && args.size() == 2) {
        return commandImage(std::filesystem::path(args[1]));
    }
    if (args[0] == "img-create") {
        return commandImageCreate(std::vector<std::string>(args.begin() + 1, args.end()));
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
