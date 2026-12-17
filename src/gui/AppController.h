#pragma once

// The single place where the GUI changes application state.
//
// Menus, shortcuts, context menus and drag-and-drop all call the same methods
// here, and every workspace mutation goes Workspace::plan* -> apply -> one
// undoable command. There is no second implementation of any action for a
// particular input device (specification sections 15 and 33).

#include "k5000/core/CommandStack.h"
#include "k5000/library/Exporter.h"
#include "k5000/library/Importer.h"
#include "k5000/library/Library.h"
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

    bool clipboardIsCut_ = false;
    std::vector<library::SlotRef> cutSlots_;
    std::vector<library::PresetPtr> copied_;
};

} // namespace k5000::gui

Q_DECLARE_METATYPE(k5000::gui::ImportSummary)
