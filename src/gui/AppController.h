#pragma once

// The single place where the GUI changes application state.
//
// Menus, shortcuts, context menus and drag-and-drop all call the same methods
// here, and every workspace mutation goes Workspace::plan* -> apply -> one
// undoable command. There is no second implementation of any action for a
// particular input device (specification sections 15 and 33).

#include "k5000/core/CommandStack.h"
#include "k5000/kc1/Multi.h"
#include "k5000/library/DiskImage.h"
#include "k5000/library/Exporter.h"
#include "k5000/library/Importer.h"
#include "k5000/library/Library.h"
#include "k5000/library/LibraryCommands.h"
#include "k5000/library/Project.h"
#include "k5000/library/Workspace.h"

#include <QList>
#include <QObject>
#include <QStringList>
#include <QUrl>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QTemporaryDir;
class QThread;

namespace k5000::gui {

/// What to do with a KAA bank file dropped on a bank slot (docs/UI_SPEC.md,
/// "Drag-and-drop"): the choice is the user's, never made silently.
enum class KaaDropChoice {
    OpenAsBank,   ///< every preset goes to the slot number it has in the file
    InsertAtSlot, ///< the presets go to consecutive slots from the drop slot
    LibraryOnly,  ///< the file is imported and nothing is placed
    Cancel
};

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

    // --- files dropped on a bank slot ----------------------------------------
    /// Import `paths`, then place the usable presets of those files in one
    /// undoable step: in consecutive slots from `target`, or, with
    /// `keepSourceSlots`, each in the slot of `target.bank` that it has in its
    /// bank file. A file that is already in the Library is not imported again;
    /// its presets are placed from there. An occupied destination refuses the
    /// placement whole - the presets are then in the Library and nowhere else.
    void importInto(const QStringList& paths, library::SlotRef target, bool keepSourceSlots = false);
    /// The entry point for files dropped on a slot. One KAA asks
    /// `kaaDropPrompt` first, after the drop has returned to the file manager;
    /// anything else is imported and placed from `target` on.
    void dropFilesOnSlot(const QStringList& paths, library::SlotRef target);
    /// Set by the window. Unset, a dropped KAA goes to the Library only.
    std::function<KaaDropChoice(const QString& file, library::SlotRef target)> kaaDropPrompt;

    // --- dragging presets out to the file manager -----------------------------
    /// More presets than one bank holds are not written out for a drag.
    static constexpr int kMaxDragFiles = library::kSlotsPerBank;
    /// Write byte-exact KA1 copies of `items` into a temporary folder of this
    /// session and return their locations, for a drag that may end in the file
    /// manager. Empty when there is nothing to write or too much. The folder
    /// is removed when the application closes; no source file is touched.
    [[nodiscard]] QList<QUrl> filesForDrag(const std::vector<library::ExportItem>& items);

    // --- workspace: each returns false and reports why when refused ------
    bool addToBank(const std::vector<library::PresetPtr>& presets, library::BankId bank);
    bool placeAt(const std::vector<library::PresetPtr>& presets, library::SlotRef start);
    /// Each preset of a bank file into the slot of `bank` it has in that file.
    bool placeAtSourceSlots(const std::vector<library::PresetPtr>& presets, library::BankId bank);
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

    // --- disk images: editing (in memory until Save As) ----------------------
    /// Start a new, empty 1.44 MB image. Unsaved image edits are the caller's
    /// to ask about.
    void newDiskImage();
    /// True when the open image can be edited; otherwise imageEditBlocker() says why.
    [[nodiscard]] bool imageEditable() const noexcept { return imageEdit_.has_value(); }
    [[nodiscard]] const QString& imageEditBlocker() const noexcept { return imageEditBlocker_; }
    /// What editing this image would leave behind (deleted entries), shown before the first edit.
    [[nodiscard]] const QString& imageEditNotice() const noexcept { return imageEditNotice_; }
    /// Why the last image edit was refused; empty after a successful one.
    [[nodiscard]] const QString& lastImageEditError() const noexcept { return lastImageEditError_; }
    /// Edits since the image was opened, created or saved.
    [[nodiscard]] bool imageModified() const noexcept { return imageModified_; }
    /// Each returns false, changing nothing, and reports why when refused.
    bool addFileToImage(const QString& path, const QString& shortName);
    bool replaceImageFile(std::size_t index, const QString& path);
    bool renameImageFile(std::size_t index, const QString& shortName);
    bool removeImageFiles(const std::vector<std::size_t>& indexes);
    /// Writing images is Experimental (decision Q4): off until the user turns
    /// it on. Editing in memory is always allowed; saving is not.
    [[nodiscard]] bool imageWritingEnabled() const noexcept { return imageWritingEnabled_; }
    void setImageWritingEnabled(bool enabled);
    /// Save to a NEW file; the opened image and any existing file are never replaced.
    library::ExportResult saveDiskImageAs(const QString& path);

    // --- export -----------------------------------------------------------
    [[nodiscard]] library::ExportResult exportToFile(const library::PresetPtr& preset, const QString& file);
    [[nodiscard]] std::vector<library::ExportResult>
    exportToDirectory(const std::vector<library::ExportItem>& items, const QString& directory);

    // --- bank writing (stages E2c, E4) ---------------------------------------
    /// Writing banks as KAA or SysEx, and presets as SysEx, is Experimental
    /// (decision Q4): off until the user turns it on, for this session only.
    [[nodiscard]] bool bankWritingEnabled() const noexcept { return bankWritingEnabled_; }
    void setBankWritingEnabled(bool enabled);
    /// SysEx unit channel used when writing dumps, 0..15 (shown as 1..16).
    [[nodiscard]] std::uint8_t sysexChannel() const noexcept { return sysexChannel_; }
    void setSysexChannel(std::uint8_t channel) { sysexChannel_ = channel <= 15 ? channel : sysexChannel_; }
    library::ExportResult saveBankAsKaa(library::BankId bank, const QString& file);
    library::ExportResult saveBankAsSyx(library::BankId bank, const QString& file);
    library::ExportResult exportSlotAsSyx(library::SlotRef slot, const QString& file);
    /// A new, unsaved disk image holding one KAA per non-empty workspace bank
    /// (BANKA.KAA ...). Needs bank writing; saving it needs image writing.
    bool newImageFromWorkspace();

    // --- Multis (stage E2d, read-only) ----------------------------------------
    struct MultiFile {
        std::filesystem::path path;
        std::vector<kc1::Multi> multis;
        std::vector<int> numbers; ///< the Multi number of each, 0..63
        QString message;
    };
    /// Read a KCA, a KC1 or a .SYX with Multi dumps for display. Nothing is
    /// written and the file is not kept open.
    bool openMultiFile(const QString& path);
    void closeMultiFiles();
    [[nodiscard]] const std::vector<MultiFile>& multiFiles() const noexcept { return multiFiles_; }
    /// What a section would play with the current workspace: "A001 Bass",
    /// "A001 - empty in the workspace", "B003 - ROM bank, not in the workspace".
    [[nodiscard]] QString sectionTarget(const kc1::Section& section, bool* problem = nullptr) const;
    /// How many sections of the open Multis refer to one of `slots`.
    [[nodiscard]] int sectionsReferring(const std::vector<library::SlotRef>& slots) const;

    // --- preset renaming (stage E2b) ---------------------------------------
    /// Writing a renamed KA1 is GoldenTested but keeps its switch: off until
    /// the user turns it on, for this session only.
    [[nodiscard]] bool presetRenamingEnabled() const noexcept { return presetRenamingEnabled_; }
    void setPresetRenamingEnabled(bool enabled);
    /// Whether `preset` can be renamed at all: it must read as Valid, its
    /// source must be present, and its bytes must be trustworthy.
    [[nodiscard]] static bool renamable(const library::PresetPtr& preset);
    /// Write a renamed copy of `preset` to the NEW file `file` and add that file
    /// to the library. The preset, its source file and the workspace are not
    /// changed: projects refer to files, and the copy is a file of its own.
    library::ExportResult exportRenamedCopy(const library::PresetPtr& preset, const QString& newName,
                                            const QString& file);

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
    void presetRenamingChanged();
    void bankWritingChanged();
    void multisChanged();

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
    void placeImported(const std::vector<library::PresetPtr>& added);

    struct PendingPlacement {
        library::SlotRef target;
        bool keepSourceSlots = false;
    };
    /// Set while an import started by importInto() is running.
    std::optional<PendingPlacement> pendingPlacement_;

    std::unique_ptr<QTemporaryDir> dragDir_;
    int dragCount_ = 0;

    quint64 instanceToken_ = 0;

    bool clipboardIsCut_ = false;
    std::vector<library::SlotRef> cutSlots_;
    /// What each cut slot held when it was cut, in step with cutSlots_. A cut
    /// refers to those presets, not to whatever sits in the slots later.
    std::vector<library::PresetPtr> cutPresets_;
    std::vector<library::PresetPtr> copied_;

    void showEditedImage();
    [[nodiscard]] static std::pair<std::uint16_t, std::uint16_t> nowForDos();

    std::unique_ptr<library::OpenedImage> diskImage_;
    std::optional<library::ImageEdit> imageEdit_;
    QString imageEditBlocker_;
    QString imageEditNotice_;
    QString lastImageEditError_;
    bool imageModified_ = false;
    bool imageWritingEnabled_ = false;
    bool presetRenamingEnabled_ = false;
    bool bankWritingEnabled_ = false;
    std::uint8_t sysexChannel_ = 0;
    std::vector<MultiFile> multiFiles_;

    QString projectPath_;
    bool libraryDirty_ = false;
};

} // namespace k5000::gui

Q_DECLARE_METATYPE(k5000::gui::ImportSummary)
