#pragma once

// The approved visual direction (prototype/gui/GUI_HANDOFF.md): dark graphite,
// restrained gold accent, conventional desktop behaviour. The colour tokens are
// the ones in prototype/gui/styles.css.

#include <QColor>
#include <QString>

class QApplication;

namespace k5000::gui::theme {

inline constexpr QColor kBackground{0x11, 0x13, 0x17};
inline constexpr QColor kPanel{0x17, 0x1a, 0x20};
inline constexpr QColor kPanel2{0x1d, 0x21, 0x28};
inline constexpr QColor kCard{0x22, 0x27, 0x30};
inline constexpr QColor kLine{0x30, 0x36, 0x40};
inline constexpr QColor kText{0xee, 0xf1, 0xf5};
inline constexpr QColor kMuted{0x92, 0x9a, 0xa7};
inline constexpr QColor kAccent{0xd7, 0xb3, 0x6b};
inline constexpr QColor kOk{0x77, 0xbd, 0x8a};

void apply(QApplication& application);
QString styleSheet();

} // namespace k5000::gui::theme
