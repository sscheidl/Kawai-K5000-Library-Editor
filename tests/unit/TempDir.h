#pragma once

// A scratch directory for tests that need real files. Created under the system
// temporary directory, removed again on destruction. Tests only ever write
// here - never into the repository and never into a reference corpus.

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace k5000::test {

class TempDir {
public:
    TempDir();
    ~TempDir();
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

    /// Write `bytes` to `relative` (creating parent directories) and return the
    /// full path.
    std::filesystem::path write(const std::filesystem::path& relative,
                                const std::vector<std::uint8_t>& bytes) const;

private:
    std::filesystem::path path_;
};

std::vector<std::uint8_t> readAll(const std::filesystem::path& path);

} // namespace k5000::test
