#pragma once

// The three regions of the Singles screen (docs/UI_SPEC.md): Library on the
// left, the bank panels in the centre, the Inspector on the right - plus the
// import report dialog.

#include "BankView.h"
#include "Models.h"

#include <QDialog>
#include <QFrame>
#include <QTableView>

#include <optional>
#include <utility>

class QAction;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QVBoxLayout;

namespace k5000::gui {

/// Library table. Accepts files and folders dropped from the file manager.
class LibraryView : public QTableView {
    Q_OBJECT

public:
    using QTableView::QTableView;

Q_SIGNALS:
    void pathsDropped(const QStringList& paths);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
};

class LibraryPanel : public QFrame {
    Q_OBJECT

public:
    explicit LibraryPanel(AppController& controller, QWidget* parent = nullptr);

    [[nodiscard]] LibraryView* view() const noexcept { return view_; }
    [[nodiscard]] LibraryProxyModel* proxy() const noexcept { return proxy_; }
    [[nodiscard]] LibraryModel* model() const noexcept { return model_; }
    [[nodiscard]] QLineEdit* searchField() const noexcept { return search_; }

    /// Selected presets in the order shown (so "Add to Bank" follows the
    /// current view sort, top to bottom).
    [[nodiscard]] std::vector<library::PresetPtr> selectedPresets() const;
    [[nodiscard]] library::PresetPtr currentPreset() const;

private:
    void updateCount();

    AppController& controller_;
    LibraryModel* model_;
    LibraryProxyModel* proxy_;
    LibraryView* view_;
    QLineEdit* search_;
    QLabel* count_;
};

class BankPanel : public QFrame {
    Q_OBJECT

public:
    BankPanel(AppController& controller, library::BankId bank, QWidget* parent = nullptr);

    [[nodiscard]] BankView* view() const noexcept { return view_; }
    [[nodiscard]] BankModel* model() const noexcept { return model_; }
    [[nodiscard]] library::BankId bank() const noexcept { return bank_; }
    [[nodiscard]] QLabel* capacityWarning() const noexcept { return warning_; }
    [[nodiscard]] QLabel* stats() const noexcept { return stats_; }

private:
    void updateHeader();

    AppController& controller_;
    library::BankId bank_;
    BankModel* model_;
    BankView* view_;
    QLabel* stats_;
    QLabel* warning_;
};

class InspectorPanel : public QFrame {
    Q_OBJECT

public:
    explicit InspectorPanel(QWidget* parent = nullptr);

    void showPreset(const library::PresetPtr& preset, std::optional<library::SlotRef> slot);
    void showEmptySlot(library::SlotRef slot);
    void clear();

    /// The text currently shown for `key` ("Name", "Checksum", ...).
    [[nodiscard]] QString value(const QString& key) const;

private:
    void setValue(const QString& key, const QString& value);

    QLabel* title_;
    QList<QPair<QString, QLabel*>> rows_;
    QPlainTextEdit* diagnostics_;
};

/// The Disk Images destination: one image, read-only. Its files, their
/// cluster chains, and every inconsistency found.
class DiskImagePanel : public QFrame {
    Q_OBJECT

public:
    explicit DiskImagePanel(AppController& controller, QWidget* parent = nullptr);

    [[nodiscard]] QTableWidget* table() const noexcept { return table_; }
    [[nodiscard]] QLabel* summary() const noexcept { return summary_; }
    /// Files selected in the table, in table order (directories excluded).
    [[nodiscard]] std::vector<const fat12::FileEntry*> selectedFiles() const;
    /// Positions in Image::files of the selected rows (directories excluded).
    [[nodiscard]] std::vector<std::size_t> selectedIndexes() const;

Q_SIGNALS:
    /// Files dropped from the file manager onto the table.
    void filesDropped(const QStringList& paths);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void refresh();

    AppController& controller_;
    QLabel* title_;
    QLabel* summary_;
    QTableWidget* table_;
    QPlainTextEdit* diagnostics_;
};

/// The Multis destination (stage E2d): read-only. Each section shows what it
/// would play with the current workspace, so moving a preset that a Multi
/// refers to is visible at once.
class MultisPanel : public QFrame {
    Q_OBJECT

public:
    explicit MultisPanel(AppController& controller, QWidget* parent = nullptr);

    [[nodiscard]] QTableWidget* table() const noexcept { return table_; }
    [[nodiscard]] QLabel* summary() const noexcept { return summary_; }
    [[nodiscard]] QPushButton* sendMultiButton() const noexcept { return sendMulti_; }
    [[nodiscard]] QPushButton* sendBankButton() const noexcept { return sendBank_; }
    /// Whether anything could be sent now: a MIDI output is open, nothing is
    /// running, and SysEx writing is on. The page itself knows no device.
    void setSendPossible(bool possible);

Q_SIGNALS:
    /// Files dropped from the file manager onto the table.
    void filesDropped(const QStringList& paths);
    /// Send the Multi at `index` of the opened file `file` to its own number.
    void sendMultiRequested(int file, int index);
    /// Send all 64 Multis of the opened file `file`.
    void sendBankRequested(int file);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void refresh();
    void updateButtons();
    /// The opened file and the Multi in it that the one selected row shows.
    [[nodiscard]] std::optional<std::pair<int, int>> selected() const;

    AppController& controller_;
    QLabel* summary_;
    QTableWidget* table_;
    QPushButton* sendMulti_;
    QPushButton* sendBank_;
    bool sendPossible_ = false;
};

/// The Settings destination. It holds no state of its own: every switch is
/// one of the window's menu actions, and the three values are shown from, and
/// reported to, the window.
class SettingsPanel : public QFrame {
    Q_OBJECT

public:
    explicit SettingsPanel(QWidget* parent = nullptr);

    /// A checkbox that triggers `action` and follows its checked state.
    QCheckBox* addSwitch(QAction* action);
    /// Show the current values without reporting them back.
    void showValues(int density, int layout, int channel);

    [[nodiscard]] QComboBox* densityBox() const noexcept { return density_; }
    [[nodiscard]] QComboBox* layoutBox() const noexcept { return layout_; }
    [[nodiscard]] QSpinBox* channelBox() const noexcept { return channel_; }

Q_SIGNALS:
    void densityChosen(int density);
    void layoutChosen(int layout);
    void channelChosen(int channel); ///< 1..16

private:
    QVBoxLayout* switches_;
    QComboBox* density_;
    QComboBox* layout_;
    QSpinBox* channel_;
};

class ImportReportDialog : public QDialog {
    Q_OBJECT

public:
    ImportReportDialog(const std::vector<library::FileReport>& report, const ImportSummary& summary,
                       QWidget* parent = nullptr);

    [[nodiscard]] QTableWidget* table() const noexcept { return table_; }

private:
    void applyFilter();

    QTableWidget* table_;
    QCheckBox* problemsOnly_;
    std::vector<bool> isProblem_;
};

} // namespace k5000::gui
