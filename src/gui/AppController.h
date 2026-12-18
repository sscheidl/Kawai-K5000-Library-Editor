#pragma once

// The single place where the GUI changes application state.
//
// Menus, shortcuts, context menus and drag-and-drop all call the same methods
// here, and every workspace mutation goes Workspace::plan* -> apply -> one
// undoable command. There is no second implementation of any action for a
// particular input device (specification sections 15 and 33).

#include "k5000/core/CommandStack.h"
#include "k5000/library/DiskImage.h"
#include "k5000/library/Exporter.h"
#include "k5000/library/Importer.h"
#include "k5000/library/Library.h"
#include "k5000/library/LibraryCommands.h"
#include "k5000/library/Project.h"
#include "k5000/library/Workspace.h"

#include <QObject>
#include <QStringList>

#include <atomic>
#include <memory>
#include <vector>

class QThread;

namespace k5000::gui {

struct ImportSummary {
    int presetsAdded = 0;
    int presetsUsable = 0;
    int filesSeen = 0;
    int problems = 0;
    int ignoredFiles = 0;
    bool cancelled = false;
};

class AppController : public QObject {
    Q_OBJECT

public:
    explicit AppController(QObject* parent = nullptr);
    ~AppController() override;

    [[nodiscard]] const library::Library& library() const noexcept { return library_; }
    [[nodiscard]] const library::Workspace& workspace() const noexcept { return workspace_; }
    [[nodiscard]] const CommandStack& undoStack() const noexcept { return stack_; }

    // --- import ---------------------------------------------------------
    /// Parse `paths` (files and directories) on a worker thread. The library is
    /// updated on the GUI thread when the worker has finished.
    void startImport(const QStringList& paths);
    /// The same import, run to completion on the calling thread.
    ImportSummary importBlocking(const QStringList& paths);
    void cancelImport();
    [[nodiscard]] bool importRunning() const noexcept { return thread_ != nullptr; }
    [[nodiscard]] const std::vector<library::FileReport>& lastImportReport() const noexcept {
        return lastReport_;
    }

    // --- workspace: each returns false and reports why when refused ------
    bool addToBank(const std::vector<library::PresetPtr>& presets, library::BankId bank);
    bool placeAt(const std::vector<library::PresetPtr>& presets, library::SlotRef start);
    bool moveSlots(const std::vector<library::SlotRef>& sources, library::SlotRef target);
    bool copySlotsTo(const std::vector<library::SlotRef>& sources, library::SlotRef target);
    bool swapSlots(library::SlotRef a, library::SlotRef b);
    bool clearSlots(const std::vector<library::SlotRef>& slots);
    bool sortBankByName(library::BankId bank);
    bool compactBank(library::BankId bank);
    void undo();
    void redo();

    // --- clipboard --------------------------------------------------------
    /// Cut only marks. The source slots are emptied by a successful paste and
    /// by nothing else.
    void cutSlots(const std::vector<library::SlotRef>& slots);
    void copySlots(const std::vector<library::SlotRef>& slots);
    void copyPresets(const std::vector<library::PresetPtr>& presets);
    bool paste(library::SlotRef target);
    void clearClipboard();
    [[nodiscard]] bool canPaste() const noexcept;
    [[nodiscard]] bool isCut(library::SlotRef slot) const noexcept;

    // --- drag-and-drop ----------------------------------------------------
    /// Identifies this instance in internal drag payloads. Ids and slot
    /// addresses from another running instance refer to a different library.
    [[nodiscard]] quint64 instanceToken() const noexcept { return instanceToken_; }
    /// Tells the user that a drop was refused because its payload was not
    /// produced here or is damaged.
    void reportForeignDrop();

    // --- library -------------------------------------------------------------
    /// Take presets out of the Library list, undoably. Refused whole while any
    /// of them is still placed in a bank. No file is touched.
    bool removeFromLibrary(const std::vector<library::PresetPtr>& presets);

    // --- project ------------------------------------------------------------
    /// The file the session was last saved to or opened from; empty for a new,
    /// unsaved session.
    [[nodiscard]] const QString& projectPath() const noexcept { return projectPath_; }
    /// True when there is something a save would keep that is not saved: an
    /// import since the last save, or undo history away from the saved point.
    [[nodiscard]] bool isModified() const noexcept { return libraryDirty_ || !stack_.isClean(); }

    /// Start an empty session. The caller asks about unsaved changes first.
    bool newProject();
    /// Save to `path`. On success it becomes the project path and the session
    /// counts as unmodified.
    bool saveProject(const QString& path, const library::ViewSettings& view);
    /// Replace the session with the project at `path`. On failure the session
    /// is left exactly as it was. `loaded` receives the counts and problems.
    bool openProject(const QString& path, library::LoadedProject* loaded = nullptr);

    // --- disk images (read-only) --------------------------------------------
    /// Read and parse an image. On failure the previously open image stays.
    bool openDiskImage(const QString& path);
    void closeDiskImage();
    /// Null when no image is open.
    [[nodiscard]] const library::OpenedImage* diskImage() const noexcept { return diskImage_.get(); }
    [[nodiscard]] std::vector<library::ExportResult>
    extractFromImage(const std::vector<const fat12::FileEntry*>& files, const QString& directory,
                     bool keepFolders);

    // --- export -----------------------------------------------------------
    [[nodiscard]] library::ExportResult exportToFile(const library::PresetPtr& preset, const QString& file);
    [[nodiscard]] std::vector<library::ExportResult>
    exportToDirectory(const std::vector<library::ExportItem>& items, const QString& directory);

Q_SIGNALS:
    void presetsAdded(int first, int last);
    void workspaceChanged();
    void undoStateChanged();
    void clipboardChanged();
    void statusMessage(const QString& text, bool warning);
    void importStarted();
    void importProgress(int done, int total, const QString& file);
    void importFinished(const k5000::gui::ImportSummary& summary);
    /// The Library is about to change in a way other than appending, and has.
    void libraryAboutToReset();
    void libraryReset();
    /// The project path or the modified state may have changed.
    void projectStateChanged();
    void diskImageChanged();

private:
    bool applyPlan(const library::Plan& plan);
    ImportSummary finishImport(library::ImportResult result);
    [[nodiscard]] library::ImportOptions importOptions() const;

    library::Library library_;
    library::Workspace workspace_;
    CommandStack stack_;

    QThread* thread_ = nullptr;
    std::atomic<bool> cancel_{false};
    std::vector<library::FileReport> lastReport_;

    void dropStaleCut();

    quint64 instanceToken_ = 0;

    bool clipboardIsCut_ = false;
    std::vector<library::SlotRef> cutSlots_;
    /// What each cut slot held when it was cut, in step with cutSlots_. A cut
    /// refers to those presets, not to whatever sits in the slots later.
    std::vector<library::PresetPtr> cutPresets_;
    std::vector<library::PresetPtr> copied_;

    std::unique_ptr<library::OpenedImage> diskImage_;

    QString projectPath_;
    bool libraryDirty_ = false;
};

} // namespace k5000::gui

Q_DECLARE_METATYPE(k5000::gui::ImportSummary)
