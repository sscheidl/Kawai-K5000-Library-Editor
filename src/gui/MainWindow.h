#pragma once

#include "AppController.h"
#include "DeviceController.h"
#include "DevicePanel.h"
#include "Panels.h"

#include <QMainWindow>

#include <array>
#include <functional>
#include <optional>

class QAction;
class QProgressBar;
class QPushButton;
class QSplitter;
class QStackedWidget;

namespace k5000::gui {

enum class BankLayout { Automatic, Dual, Single };

/// Answer to "save the changes first?".
enum class UnsavedChoice { Save, Discard, Cancel };

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);

    [[nodiscard]] AppController& controller() noexcept { return controller_; }
    [[nodiscard]] LibraryPanel* libraryPanel() const noexcept { return library_; }
    [[nodiscard]] BankPanel* bankPanel(library::BankId bank) const noexcept {
        return banks_[static_cast<std::size_t>(bank)];
    }
    /// Whether the user said an ME-1 is installed, which adds banks E and F.
    [[nodiscard]] bool me1Enabled() const noexcept { return me1_; }
    void setMe1Enabled(bool enabled);
    [[nodiscard]] InspectorPanel* inspector() const noexcept { return inspector_; }
    [[nodiscard]] MultisPanel* multisPanel() const noexcept { return multisPanel_; }
    [[nodiscard]] SettingsPanel* settingsPanel() const noexcept { return settingsPanel_; }
    [[nodiscard]] DeviceController& device() noexcept { return device_; }
    [[nodiscard]] DevicePanel* devicePanel() const noexcept { return devicePanel_; }

    void setBankLayout(BankLayout layout);
    [[nodiscard]] BankLayout bankLayout() const noexcept { return bankLayout_; }
    /// True when two banks (A and D, or E and F) are shown side by side.
    [[nodiscard]] bool dualBankShown() const noexcept { return dualShown_; }
    void setDensity(Density density);
    [[nodiscard]] Density density() const noexcept { return density_; }
    void showBank(library::BankId bank);

    /// Dual-bank needs this much window width (docs/UI_SPEC.md, decision Q5).
    static constexpr int kDualBankMinimumWidth = 1920;

    // The actions are public so that tests trigger exactly what a menu click
    // or a shortcut triggers.
    QAction* importFilesAction = nullptr;
    QAction* importFolderAction = nullptr;
    QAction* importReportAction = nullptr;
    QAction* exportAction = nullptr;
    QAction* undoAction = nullptr;
    QAction* redoAction = nullptr;
    QAction* cutAction = nullptr;
    QAction* copyAction = nullptr;
    QAction* pasteAction = nullptr;
    QAction* clearAction = nullptr;
    QAction* swapAction = nullptr;
    QAction* renameAction = nullptr;
    QAction* addToBankAAction = nullptr;
    QAction* addToBankDAction = nullptr;
    QAction* addToBankEAction = nullptr;
    QAction* addToBankFAction = nullptr;
    QAction* me1Action = nullptr;
    QAction* sortBankAction = nullptr;
    QAction* compactBankAction = nullptr;
    QAction* findAction = nullptr;
    QAction* openImageAction = nullptr;
    QAction* closeImageAction = nullptr;
    QAction* extractSelectedAction = nullptr;
    QAction* extractAllAction = nullptr;
    QAction* newImageAction = nullptr;
    QAction* addToImageAction = nullptr;
    QAction* replaceInImageAction = nullptr;
    QAction* renameInImageAction = nullptr;
    QAction* removeFromImageAction = nullptr;
    QAction* saveImageAsAction = nullptr;
    QAction* enableImageWritingAction = nullptr;
    QAction* deepExtractAction = nullptr;
    QAction* openMultisAction = nullptr;
    QAction* closeMultisAction = nullptr;
    QAction* enableBankWritingAction = nullptr;
    QAction* saveBankKaaAction = nullptr;
    QAction* saveBankSyxAction = nullptr;
    QAction* exportSlotSyxAction = nullptr;
    QAction* sysexChannelAction = nullptr;
    QAction* imageFromWorkspaceAction = nullptr;
    QAction* enablePresetRenamingAction = nullptr;
    QAction* newProjectAction = nullptr;
    QAction* openProjectAction = nullptr;
    QAction* saveProjectAction = nullptr;
    QAction* saveProjectAsAction = nullptr;
    QAction* backAction = nullptr;
    QAction* forwardAction = nullptr;
    QMenu* recentMenu = nullptr;

    // --- project, callable without dialogs ---------------------------------
    /// Ask about unsaved changes if there are any. True when it is fine to
    /// discard the session now (nothing to save, saved, or discarded).
    bool maybeSave();
    /// Save to `path` with the current view settings.
    bool saveProjectTo(const QString& path);
    /// Ask about unsaved changes, then open `path`.
    bool openProjectFile(const QString& path);
    /// Ask about unsaved changes, then start an empty session.
    bool newProject();
    [[nodiscard]] QStringList recentProjects() const;

    /// Replaceable for tests: asks whether to save unsaved changes.
    std::function<UnsavedChoice()> unsavedChangesPrompt;
    /// Replaceable for tests: asks where to save; empty means cancelled.
    std::function<QString()> saveAsPrompt;
    /// Replaceable for tests: asks for a folder to extract into; empty means cancelled.
    std::function<QString()> extractDirectoryPrompt;
    /// Replaceable for tests: files to add to the image; empty means cancelled.
    std::function<QStringList()> addToImagePrompt;
    /// Replaceable for tests: the file whose bytes replace the selected one.
    std::function<QString()> replaceInImagePrompt;
    /// Replaceable for tests: an 8.3 name, given a suggestion and why one is
    /// needed; empty means skip.
    std::function<QString(const QString& suggestion, const QString& reason)> imageNamePrompt;
    /// Replaceable for tests: where to save the image; empty means cancelled.
    std::function<QString()> saveImageAsPrompt;
    /// Replaceable for tests: a new preset name, given the current one and a
    /// prompt (which carries the reason after a refused attempt); nullopt
    /// means cancelled.
    std::function<std::optional<QString>(const QString& current, const QString& prompt)> presetNamePrompt;
    /// Replaceable for tests: where to write the renamed copy; empty means cancelled.
    std::function<QString(const QString& suggestion)> renamedCopyPrompt;
    /// Replaceable for tests: a new file to write, given a dialog title, a
    /// suggested name, a filter and the default suffix; empty means cancelled.
    std::function<QString(const QString& title, const QString& suggestion, const QString& filter,
                          const QString& suffix)>
        newFilePrompt;
    /// Replaceable for tests: the SysEx unit channel 1..16; nullopt means cancelled.
    std::function<std::optional<int>(int current)> channelPrompt;
    /// Replaceable for tests: Multi files to open; empty means cancelled.
    std::function<QStringList()> multiFilesPrompt;
    /// Replaceable for tests: asks whether to save unsaved image edits.
    std::function<UnsavedChoice()> unsavedImagePrompt;
    /// Replaceable for tests: confirms sending to the instrument, given what
    /// the send will overwrite.
    std::function<bool(const QString& what)> sendConfirmPrompt;
    /// Replaceable for tests: what to do with a KAA dropped on a bank slot.
    std::function<KaaDropChoice(const QString& file, library::SlotRef target)> kaaDropPrompt;

    /// Ask about unsaved image edits if there are any; true when the image may
    /// be dropped now.
    bool maybeSaveImage();
    /// Add these files, asking for an 8.3 name where a file's own name is not one.
    int addFilesToImage(const QStringList& paths);

    /// Replaceable for tests: shows files that could not be extracted.
    std::function<void(const QString& summary, const QStringList& details)> extractionReport;

    enum class Destination { Singles = 0, DiskImages = 1, Multis = 2, Settings = 3, SysEx = 4 };
    /// Show a destination and add it to the navigation history.
    void showDestination(Destination destination);
    [[nodiscard]] Destination destination() const noexcept { return destination_; }
    /// Navigation history (specification section 14: Mouse 4 / Mouse 5, also
    /// Alt+Left / Alt+Right). It walks the destinations visited; it changes
    /// no data.
    void goBack();
    void goForward();
    /// Open the files dropped on the Multis page.
    void openMultiFiles(const QStringList& paths);
    /// Files dropped on the Disk Images page: one image file is opened, anything
    /// else is added to the open image.
    void dropOnDiskPage(const QStringList& paths);
    [[nodiscard]] DiskImagePanel* diskImagePanel() const noexcept { return diskPanel_; }
    /// Extract into `directory` (no dialog): the selected files, or all.
    std::vector<library::ExportResult> extractImageFilesTo(const QString& directory, bool all);

    /// Replaceable for tests: shows what could not be resolved on opening.
    std::function<void(const QString& summary, const QStringList& problems)> openProblemsReport;

    static constexpr int kMaxRecentProjects = 8;

protected:
    void resizeEvent(QResizeEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    enum class Pane { Library, Bank };

    void createActions();
    void createMenus();
    QWidget* createNavigationBar();
    void connectViews();

    [[nodiscard]] BankPanel* activeBankPanel() const;
    [[nodiscard]] library::BankId focusedBank() const;
    void setActivePane(Pane pane);
    void updateActions();
    void updateInspector();
    void updateBankLayout();
    void showContextMenu(QWidget* view, const QPoint& position);

    void importFiles();
    void importFolder();
    void showImportReport();
    void exportSelection();
    /// The one preset the selection names, in the active pane; null otherwise.
    [[nodiscard]] library::PresetPtr
    singleSelectedPreset(std::optional<library::SlotRef>* slot = nullptr) const;
    void renameSelection();
    void addSelectionToBank(library::BankId bank);
    void cutSelection();
    void copySelection();
    void pasteClipboard();
    void clearSelection();
    void swapSelection();
    void sortFocusedBank();
    void showFormatSupport();
    void removeSelectionFromLibrary();
    void deleteSelection();
    bool saveProjectInteractive(bool askForName);
    void openProjectInteractive();
    void updateWindowTitle();
    void rememberRecent(const QString& path);
    void rebuildRecentMenu();
    [[nodiscard]] library::ViewSettings viewSettings() const;
    void applyViewSettings(const library::ViewSettings& view);
    void presentDestination(Destination destination);

    AppController controller_;
    DeviceController device_{controller_};
    DevicePanel* devicePanel_ = nullptr;
    DiskImagePanel* diskPanel_ = nullptr;
    MultisPanel* multisPanel_ = nullptr;
    SettingsPanel* settingsPanel_ = nullptr;
    std::vector<Destination> history_{Destination::Singles};
    std::size_t historyAt_ = 0;
    QStackedWidget* stack_ = nullptr;
    QList<QPushButton*> navTabs_;
    Destination destination_ = Destination::Singles;
    LibraryPanel* library_ = nullptr;
    std::array<BankPanel*, library::kBankCount> banks_{};
    InspectorPanel* inspector_ = nullptr;
    std::array<QPushButton*, library::kBankCount> switches_{};
    QWidget* bankSwitch_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QPushButton* cancelImport_ = nullptr;

    Pane activePane_ = Pane::Library;
    library::BankId activeBank_ = library::BankId::A; ///< meaningful while activePane_ is Bank
    bool me1_ = false;
    /// The window was asked to close while the instrument was busy: it closes
    /// when that exchange has ended, without asking about unsaved work again.
    bool closingWhenIdle_ = false;
    library::BankId shownBank_ = library::BankId::A;
    BankLayout bankLayout_ = BankLayout::Automatic;
    bool dualShown_ = false;
    Density density_ = Density::Normal;
    ImportSummary lastSummary_;
};

} // namespace k5000::gui
