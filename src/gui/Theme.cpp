#include "Theme.h"

#include <QApplication>
#include <QPalette>
#include <QStyleFactory>

namespace k5000::gui::theme {

void apply(QApplication& application) {
    application.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));

    QPalette palette;
    palette.setColor(QPalette::Window, kBackground);
    palette.setColor(QPalette::WindowText, kText);
    palette.setColor(QPalette::Base, kPanel);
    palette.setColor(QPalette::AlternateBase, kPanel2);
    palette.setColor(QPalette::Text, kText);
    palette.setColor(QPalette::Button, kCard);
    palette.setColor(QPalette::ButtonText, kText);
    palette.setColor(QPalette::ToolTipBase, kPanel2);
    palette.setColor(QPalette::ToolTipText, kText);
    palette.setColor(QPalette::PlaceholderText, kMuted);
    palette.setColor(QPalette::Highlight, QColor(0x4a, 0x41, 0x2c));
    palette.setColor(QPalette::HighlightedText, kText);
    palette.setColor(QPalette::Link, kAccent);
    palette.setColor(QPalette::Disabled, QPalette::Text, kMuted.darker(140));
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, kMuted.darker(140));
    palette.setColor(QPalette::Disabled, QPalette::WindowText, kMuted.darker(140));
    application.setPalette(palette);
    application.setStyleSheet(styleSheet());
}

QString styleSheet() {
    return QStringLiteral(R"(
QMainWindow, QDialog { background: #111317; }
QToolTip { background: #1d2128; color: #eef1f5; border: 1px solid #303640; padding: 4px; }

QMenuBar { background: #13161b; border-bottom: 1px solid #303640; }
QMenuBar::item { padding: 5px 10px; background: transparent; }
QMenuBar::item:selected { background: #2c323b; }
QMenu { background: #1d2128; border: 1px solid #303640; padding: 4px; }
QMenu::item { padding: 5px 22px; border-radius: 4px; }
QMenu::item:selected { background: #2c323b; }
QMenu::item:disabled { color: #5d6470; }
QMenu::separator { height: 1px; background: #303640; margin: 4px 6px; }

#navBar { background: #13161b; border-bottom: 1px solid #303640; }
#brandMark { color: #d7b36b; font-weight: 800; border: 1px solid #505967; border-radius: 8px;
             min-width: 32px; min-height: 32px; max-width: 32px; max-height: 32px; }
#brandTitle { font-weight: 700; font-size: 14px; }
#brandSub { color: #929aa7; font-size: 11px; }

QPushButton { border: 1px solid #3a414c; border-radius: 7px; background: #21262e; color: #d8dde4;
              padding: 6px 12px; }
QPushButton:hover { background: #2a3039; border-color: #515b68; }
QPushButton:disabled { color: #5d6470; border-color: #2a2f38; background: #1a1d23; }
QPushButton#navTab { background: transparent; border-color: transparent; }
QPushButton#navTab:checked { background: #2c323b; border-color: #46505d; color: #ffffff; }
QPushButton#navTab:disabled { color: #5d6470; background: transparent; border-color: transparent; }
QPushButton#bankSwitch:checked { background: #d7b36b; color: #171717; font-weight: 700;
                                 border-color: transparent; }

#panel { background: #171a20; border: 1px solid #303640; border-radius: 9px; }
#panelTitle { font-weight: 700; font-size: 13px; }
#panelStat { color: #929aa7; font-size: 11px; }
#capacityWarning { color: #d7b36b; font-size: 11px; }
#inspectorKey { color: #929aa7; }
#hint { color: #929aa7; }

QLineEdit { background: #111317; border: 1px solid #3a414c; border-radius: 7px; padding: 6px 9px;
            selection-background-color: #4a412c; }
QLineEdit:focus { border-color: #d7b36b; }

QTableView, QListView, QPlainTextEdit, QTableWidget { background: #171a20; border: none;
            alternate-background-color: #1a1e25; gridline-color: #262b33; }
QTableView::item:selected, QTableWidget::item:selected { background: #3a3424; color: #eef1f5; }
QHeaderView::section { background: #1d2128; color: #929aa7; border: none;
                       border-bottom: 1px solid #303640; padding: 5px 8px; }
QTableCornerButton::section { background: #1d2128; border: none; }

QScrollBar:vertical { background: transparent; width: 11px; margin: 0; }
QScrollBar::handle:vertical { background: #3a414c; border-radius: 5px; min-height: 28px; }
QScrollBar:horizontal { background: transparent; height: 11px; margin: 0; }
QScrollBar::handle:horizontal { background: #3a414c; border-radius: 5px; min-width: 28px; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

QSplitter::handle { background: #111317; }
QStatusBar { background: #13161b; border-top: 1px solid #303640; color: #929aa7; }
QStatusBar::item { border: none; }
QProgressBar { background: #111317; border: 1px solid #3a414c; border-radius: 5px; text-align: center;
               max-height: 14px; }
QProgressBar::chunk { background: #d7b36b; border-radius: 4px; }
QCheckBox { spacing: 7px; }
)");
}

} // namespace k5000::gui::theme
