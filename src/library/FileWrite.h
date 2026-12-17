#pragma once

// File-writing primitives shared by the KA1 exporter and project saving.
// Internal to src/library; not part of its public headers.

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <vector>

namespace k5000::library::detail {

/// Create `path` for binary writing, failing if anything already has that name.
std::FILE* createExclusive(const std::filesystem::path& path);

enum class RenameStatus { Ok, TargetExists, Failed };

/// Give `from` the name `to` only if nothing is called `to`, atomically.
RenameStatus renameNoReplace(const std::filesystem::path& from, const std::filesystem::path& to);

/// Give `from` the name `to`, atomically replacing whatever is called `to`.
/// Readers see either the old file or the new one, never a mixture.
bool renameReplace(const std::filesystem::path& from, const std::filesystem::path& to);

/// A name next to `target` that nothing should be using.
std::filesystem::path temporaryName(const std::filesystem::path& target);

bool readBack(const std::filesystem::path& path, std::vector<std::uint8_t>& bytes);
void removeQuietly(const std::filesystem::path& path);

/// Create `temporary` exclusively, write `bytes`, flush and close, checking
/// every step. On failure the temporary file is removed.
bool writeNewFile(const std::filesystem::path& temporary, const std::vector<std::uint8_t>& bytes);

} // namespace k5000::library::detail
