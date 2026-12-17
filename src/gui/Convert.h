#pragma once

// Conversions between the Qt-free core types and Qt types. The GUI contains no
// parsing or serialization (docs/ARCHITECTURE.md); this is only text and paths.

#include <QString>

#include <filesystem>
#include <string>
#include <string_view>

namespace k5000::gui {

inline QString toQString(const std::filesystem::path& path) {
    return QString::fromStdU16String(path.u16string());
}

inline std::filesystem::path toPath(const QString& text) {
    return std::filesystem::path(text.toStdU16String());
}

inline QString toQString(std::string_view text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

// Exact-match overloads: a std::string or a literal would otherwise convert
// equally well to a path and to a string_view.
inline QString toQString(const std::string& text) {
    return toQString(std::string_view(text));
}

inline QString toQString(const char* text) {
    return toQString(std::string_view(text));
}

} // namespace k5000::gui
