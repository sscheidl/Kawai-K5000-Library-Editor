#include "k5000/ka1/Writer.h"

#include "k5000/ka1/Parser.h"

#include <algorithm>

namespace k5000::ka1 {
namespace {

RenameResult refuse(RenameOutcome outcome, std::string message) {
    RenameResult r;
    r.outcome = outcome;
    r.message = std::move(message);
    return r;
}

bool insideName(std::size_t offset) noexcept {
    return offset >= kNameOffset && offset < kNameOffset + kNameLength;
}

} // namespace

std::string_view toString(RenameOutcome outcome) noexcept {
    switch (outcome) {
    case RenameOutcome::Renamed:
        return "Renamed";
    case RenameOutcome::InvalidName:
        return "Invalid name";
    case RenameOutcome::NotRenamable:
        return "Not renamable";
    case RenameOutcome::VerificationFailed:
        return "Verification failed";
    }
    return "Not renamable";
}

std::optional<RawName> encodeName(std::string_view name, std::string* error) {
    const auto fail = [error](std::string message) -> std::optional<RawName> {
        if (error != nullptr) {
            *error = std::move(message);
        }
        return std::nullopt;
    };
    while (!name.empty() && name.back() == ' ') {
        name.remove_suffix(1);
    }
    if (name.empty()) {
        return fail("the name is empty");
    }
    // The character check comes first: before it, the input may be UTF-8, in
    // which bytes are not characters and a length would be miscounted. Up to
    // the first non-ASCII byte, position i is character i.
    for (std::size_t i = 0; i < name.size(); ++i) {
        const auto c = static_cast<unsigned char>(name[i]);
        if (c < 0x20 || c > 0x7E) {
            return fail("character " + std::to_string(i + 1) +
                        " is not printable ASCII; only characters 0x20..0x7E can be written");
        }
    }
    if (name.size() > kNameLength) {
        return fail("the name has " + std::to_string(name.size()) +
                    " characters; a K5000 name holds at most " + std::to_string(kNameLength));
    }
    RawName raw;
    raw.fill(0x20);
    std::copy(name.begin(), name.end(), raw.begin());
    return raw;
}

RenameResult rename(std::span<const std::uint8_t> patch, std::string_view newName) {
    std::string error;
    const auto raw = encodeName(newName, &error);
    if (!raw) {
        return refuse(RenameOutcome::InvalidName, error);
    }
    return rename(patch, *raw);
}

RenameResult rename(std::span<const std::uint8_t> patch, const RawName& newName) {
    for (const std::uint8_t b : newName) {
        if (b < 0x20 || b > 0x7E) {
            return refuse(RenameOutcome::InvalidName, "the name holds a byte outside 0x20..0x7E");
        }
    }
    if (std::all_of(newName.begin(), newName.end(), [](std::uint8_t b) { return b == 0x20; })) {
        return refuse(RenameOutcome::InvalidName, "the name is empty");
    }

    // --- precondition: a complete, healthy standalone patch ---------------
    const ParseResult before = parse(patch);
    if (!before.structureKnown || before.state() != ValidationState::Valid ||
        before.single.structuralSize != patch.size()) {
        return refuse(RenameOutcome::NotRenamable,
                      "only a complete KA1 patch that reads as Valid can be renamed; this one reads as " +
                          std::string(k5000::toString(before.state())) +
                          ", and re-checksumming it would hide the damage");
    }

    // --- the mutation --------------------------------------------------------
    std::vector<std::uint8_t> out(patch.begin(), patch.end());
    for (std::size_t i = 0; i < kNameLength; ++i) {
        out[kNameOffset + i] = newName[i];
    }
    const auto checksum = computeChecksum(out, before.single.sourceCount);
    if (!checksum) {
        return refuse(RenameOutcome::VerificationFailed, "the checksum could not be computed");
    }
    out[kChecksumOffset] = *checksum;

    // --- post-check: only the name and the checksum changed ---------------
    if (out.size() != patch.size()) {
        return refuse(RenameOutcome::VerificationFailed, "the length changed");
    }
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (out[i] != patch[i] && i != kChecksumOffset && !insideName(i)) {
            return refuse(RenameOutcome::VerificationFailed,
                          "byte " + std::to_string(i) + " outside the name changed");
        }
    }
    const ParseResult after = parse(out);
    if (!after.structureKnown || after.state() != ValidationState::Valid ||
        after.single.structuralSize != before.single.structuralSize ||
        after.single.sourceCount != before.single.sourceCount ||
        after.single.addSourceCount != before.single.addSourceCount || after.single.rawName != newName) {
        return refuse(RenameOutcome::VerificationFailed, "the renamed patch does not read back as intended");
    }

    RenameResult r;
    r.outcome = RenameOutcome::Renamed;
    r.payload = std::move(out);
    r.message = "renamed; checksum " + std::to_string(before.single.checksumStored) + " -> " +
                std::to_string(*checksum);
    return r;
}

} // namespace k5000::ka1
