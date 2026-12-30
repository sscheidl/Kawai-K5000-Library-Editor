#include "AppController.h"

#include "Convert.h"
#include "k5000/ka1/Parser.h"
#include "k5000/kaa/Writer.h"
#include "k5000/library/BankExport.h"
#include "k5000/sysex/K5000.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <set>

namespace k5000::gui {

using namespace k5000::library;

namespace {

std::vector<std::filesystem::path> toPaths(const QStringList& paths) {
    std::vector<std::filesystem::path> out;
    out.reserve(static_cast<std::size_t>(paths.size()));
    for (const QString& path : paths) {
        if (!path.isEmpty()) {
            out.push_back(toPath(path));
        }
    }
    return out;
}

} // namespace

AppController::AppController(QObject* parent) : QObject(parent) {
    qRegisterMetaType<k5000::gui::ImportSummary>();
    instanceToken_ = QRandomGenerator::system()->generate64();
    workspace_.setChangedCallback([this] {
        dropStaleCut();
        Q_EMIT workspaceChanged();
    });
    stack_.setChangedCallback([this] {
        Q_EMIT undoStateChanged();
        Q_EMIT projectStateChanged();
    });
    library_.setObserver(
        [this] { Q_EMIT libraryAboutToReset(); },
        [this] {
            // A copied preset that has left the Library - by a
            // removal, its redo, or a new project - must not be
            // pasted back into a bank.
            const auto before = copied_.size();
            copied_.erase(std::remove_if(copied_.begin(), copied_.end(),
                                         [this](const PresetPtr& p) { return library_.find(p->id) != p; }),
                          copied_.end());
            Q_EMIT libraryReset();
            if (copied_.size() != before) {
                Q_EMIT clipboardChanged();
            }
        });
}

AppController::~AppController() {
    if (thread_ != nullptr) {
        cancel_.store(true);
        thread_->wait();
        delete thread_;
        thread_ = nullptr;
    }
    workspace_.setChangedCallback({});
    stack_.setChangedCallback({});
    library_.setObserver({}, {});
}

ImportOptions AppController::importOptions() const {
    ImportOptions options;
    options.recursive = true;
    options.knownSources = library_.knownSources();
    return options;
}

void AppController::importInto(const QStringList& paths, SlotRef target, bool keepSourceSlots) {
    if (importRunning()) {
        Q_EMIT statusMessage(tr("An import is already running."), true);
        return;
    }
    if (!target.valid() || toPaths(paths).empty()) {
        return;
    }
    pendingPlacement_ = PendingPlacement{target, keepSourceSlots};
    startImport(paths);
}

void AppController::dropFilesOnSlot(const QStringList& paths, SlotRef target) {
    const bool oneBank =
        paths.size() == 1 &&
        QFileInfo(paths.front()).suffix().compare(QLatin1String("kaa"), Qt::CaseInsensitive) == 0;
    if (!oneBank) {
        importInto(paths, target);
        return;
    }
    // Asked after the drop event has returned: a dialog inside it would keep
    // the file manager waiting for its drag to end.
    QTimer::singleShot(0, this, [this, paths, target] {
        const KaaDropChoice choice =
            kaaDropPrompt ? kaaDropPrompt(paths.front(), target) : KaaDropChoice::LibraryOnly;
        switch (choice) {
        case KaaDropChoice::OpenAsBank:
            importInto(paths, target, true);
            break;
        case KaaDropChoice::InsertAtSlot:
            importInto(paths, target);
            break;
        case KaaDropChoice::LibraryOnly:
            startImport(paths);
            break;
        case KaaDropChoice::Cancel:
            break;
        }
    });
}

void AppController::placeImported(const std::vector<PresetPtr>& added) {
    const PendingPlacement pending = *pendingPlacement_;
    // The files this import looked at: those it read, and those it skipped
    // because the Library already holds them.
    std::set<std::filesystem::path> files;
    for (const FileReport& report : lastReport_) {
        files.insert(normalizedSource(report.path));
    }
    std::set<std::uint64_t> fresh;
    for (const PresetPtr& preset : added) {
        fresh.insert(preset->id);
    }
    std::vector<PresetPtr> presets;
    for (const PresetPtr& preset : library_.presets()) {
        if (preset->usable() &&
            (fresh.count(preset->id) != 0 || files.count(normalizedSource(preset->sourceFile)) != 0)) {
            presets.push_back(preset);
        }
    }
    if (presets.empty()) {
        Q_EMIT statusMessage(tr("Nothing was placed: the dropped files hold no preset that can be placed."),
                             true);
        return;
    }
    if (pending.keepSourceSlots) {
        placeAtSourceSlots(presets, pending.target.bank);
    } else {
        placeAt(presets, pending.target);
    }
}

QList<QUrl> AppController::filesForDrag(const std::vector<ExportItem>& items) {
    if (items.empty() || items.size() > static_cast<std::size_t>(kMaxDragFiles)) {
        return {};
    }
    if (!dragDir_) {
        dragDir_ = std::make_unique<QTemporaryDir>();
    }
    if (!dragDir_->isValid()) {
        return {};
    }
    // One folder per drag, so equal names of two drags never meet. The folders
    // stay until the application ends: the target of a drag may open its files
    // long after later drags have started. They hold a few kilobytes each.
    ++dragCount_;
    const QString folder = dragDir_->filePath(QString::number(dragCount_));
    if (!QDir().mkpath(folder)) {
        return {};
    }
    // Two presets of the same name both get a file.
    std::vector<ExportItem> unique = items;
    std::set<std::string> taken;
    for (ExportItem& item : unique) {
        const std::filesystem::path name(item.fileName);
        std::string candidate = item.fileName;
        // Names that differ in case only are one file on Windows.
        const auto key = [](const std::string& s) { return toQString(s).toLower().toStdString(); };
        for (int n = 2; !taken.insert(key(candidate)).second; ++n) {
            candidate = name.stem().string() + " (" + std::to_string(n) + ")" + name.extension().string();
        }
        item.fileName = candidate;
    }
    QList<QUrl> urls;
    for (const ExportResult& result : exportBatch(unique, toPath(folder))) {
        if (result.ok()) {
            urls.push_back(QUrl::fromLocalFile(toQString(result.target)));
        }
    }
    return urls;
}

void AppController::startImport(const QStringList& paths) {
    if (importRunning()) {
        Q_EMIT statusMessage(tr("An import is already running."), true);
        return;
    }
    const auto inputs = toPaths(paths);
    if (inputs.empty()) {
        return;
    }

    cancel_.store(false);
    const ImportOptions options = importOptions();

    thread_ = QThread::create([this, inputs, options] {
        QElapsedTimer sinceReport;
        sinceReport.start();
        // Parsing touches no shared state. The result crosses to the GUI
        // thread through a queued call; only that thread touches the library.
        auto result = std::make_shared<ImportResult>(
            importPaths(inputs, options, [this, &sinceReport](const ImportProgress& progress) {
                if (progress.done == progress.total || sinceReport.elapsed() >= 40) {
                    sinceReport.restart();
                    const int done = static_cast<int>(progress.done);
                    const int total = static_cast<int>(progress.total);
                    // total == 0: still scanning directories, no file is being read.
                    const QString file = total == 0 ? QString() : toQString(progress.current.filename());
                    QMetaObject::invokeMethod(
                        this, [this, done, total, file] { Q_EMIT importProgress(done, total, file); },
                        Qt::QueuedConnection);
                }
                return !cancel_.load();
            }));
        QMetaObject::invokeMethod(
            this,
            [this, result] {
                if (thread_ != nullptr) {
                    thread_->wait();
                    delete thread_;
                    thread_ = nullptr;
                }
                finishImport(std::move(*result));
            },
            Qt::QueuedConnection);
    });
    // Announced once importRunning() is true, so listeners that refresh their
    // state on this signal see the import as running.
    Q_EMIT importStarted();
    thread_->start();
}

ImportSummary AppController::importBlocking(const QStringList& paths) {
    const auto inputs = toPaths(paths);
    if (inputs.empty() || importRunning()) {
        return {};
    }
    Q_EMIT importStarted();
    return finishImport(importPaths(inputs, importOptions()));
}

void AppController::cancelImport() {
    cancel_.store(true);
}

ImportSummary AppController::finishImport(ImportResult result) {
    ImportSummary summary;
    summary.filesSeen = static_cast<int>(result.files.size());
    summary.problems = static_cast<int>(result.problemCount());
    summary.ignoredFiles = static_cast<int>(result.ignoredFiles);
    summary.cancelled = result.cancelled;
    summary.presetsAdded = static_cast<int>(result.presets.size());

    lastReport_ = std::move(result.files);

    std::vector<PresetPtr> added;
    if (!result.presets.empty()) {
        const int first = static_cast<int>(library_.size());
        added = library_.add(std::move(result.presets));
        summary.presetsUsable = static_cast<int>(
            std::count_if(added.begin(), added.end(), [](const PresetPtr& p) { return p->usable(); }));
        Q_EMIT presetsAdded(first, first + static_cast<int>(added.size()) - 1);
        libraryDirty_ = true;
        Q_EMIT projectStateChanged();
    }

    QString text = summary.cancelled ? tr("Import cancelled: ") : tr("Import finished: ");
    text += tr("%n preset(s) added", nullptr, summary.presetsAdded);
    if (summary.problems > 0) {
        text += tr(", %n file(s) with problems - see Import Report", nullptr, summary.problems);
    }
    Q_EMIT statusMessage(text, summary.problems > 0);
    if (pendingPlacement_) {
        // A cancelled import places nothing: only part of what was dropped
        // would arrive, in slots chosen for all of it.
        if (!summary.cancelled) {
            placeImported(added);
        }
        pendingPlacement_.reset();
    }
    Q_EMIT importFinished(summary);
    return summary;
}

bool AppController::applyPlan(const Plan& plan) {
    if (!plan.ok) {
        Q_EMIT statusMessage(toQString(plan.message), true);
        return false;
    }
    if (!workspace_.apply(plan, stack_)) {
        Q_EMIT statusMessage(tr("Nothing was changed."), true);
        return false;
    }
    QString text = toQString(plan.text) + QLatin1Char('.');
    if (!plan.message.empty()) {
        text += QLatin1Char(' ') + toQString(plan.message);
    }
    // A Multi refers to slots, not to sounds: moving a preset changes what a
    // Multi section plays. Say so whenever it happens to an open Multi.
    std::vector<SlotRef> changed;
    for (const SlotChange& change : plan.changes) {
        changed.push_back(change.where);
    }
    const int affected = sectionsReferring(changed);
    if (affected > 0) {
        text += QLatin1Char(' ') +
                tr("%n Multi section(s) refer to a changed slot - see Multis.", nullptr, affected);
    }
    Q_EMIT statusMessage(text, !plan.message.empty() || affected > 0);
    if (affected > 0) {
        Q_EMIT multisChanged();
    }
    return true;
}

bool AppController::addToBank(const std::vector<PresetPtr>& presets, BankId bank) {
    return applyPlan(workspace_.planFill(presets, SlotRef{bank, 0}));
}

bool AppController::placeAt(const std::vector<PresetPtr>& presets, SlotRef start) {
    // Everything placed in a bank must be in the Library, or a save could not
    // record it.
    for (const PresetPtr& preset : presets) {
        if (!preset || library_.find(preset->id) != preset) {
            Q_EMIT statusMessage(tr("Nothing was placed: a preset is no longer in the Library."), true);
            return false;
        }
    }
    return applyPlan(workspace_.planPlace(presets, start));
}

bool AppController::placeAtSourceSlots(const std::vector<PresetPtr>& presets, BankId bank) {
    std::vector<std::pair<SlotRef, PresetPtr>> placements;
    for (const PresetPtr& preset : presets) {
        if (!preset || library_.find(preset->id) != preset) {
            Q_EMIT statusMessage(tr("Nothing was placed: a preset is no longer in the Library."), true);
            return false;
        }
        if (!preset->sourceSlot) {
            Q_EMIT statusMessage(tr("Nothing was placed: %1 has no slot number of its own.")
                                     .arg(toQString(preset->single.trimmedName())),
                                 true);
            return false;
        }
        placements.emplace_back(SlotRef{bank, *preset->sourceSlot}, preset);
    }
    return applyPlan(workspace_.planPlaceEach(placements));
}

bool AppController::moveSlots(const std::vector<SlotRef>& sources, SlotRef target) {
    return applyPlan(workspace_.planMove(sources, target));
}

bool AppController::copySlotsTo(const std::vector<SlotRef>& sources, SlotRef target) {
    std::vector<SlotRef> ordered = sources;
    std::sort(ordered.begin(), ordered.end());
    ordered.erase(std::unique(ordered.begin(), ordered.end()), ordered.end());
    std::vector<PresetPtr> presets;
    for (const SlotRef& ref : ordered) {
        if (const PresetPtr& preset = workspace_.at(ref)) {
            presets.push_back(preset);
        }
    }
    return placeAt(presets, target);
}

bool AppController::swapSlots(SlotRef a, SlotRef b) {
    return applyPlan(workspace_.planSwap(a, b));
}

bool AppController::clearSlots(const std::vector<SlotRef>& slots) {
    return applyPlan(workspace_.planClear(slots));
}

bool AppController::sortBankByName(BankId bank) {
    return applyPlan(workspace_.planSortByName(bank));
}

bool AppController::compactBank(BankId bank) {
    return applyPlan(workspace_.planCompact(bank));
}

void AppController::undo() {
    if (stack_.canUndo()) {
        const QString text = toQString(stack_.undoText());
        stack_.undo();
        Q_EMIT statusMessage(tr("Undone: %1.").arg(text), false);
    }
}

void AppController::redo() {
    if (stack_.canRedo()) {
        const QString text = toQString(stack_.redoText());
        stack_.redo();
        Q_EMIT statusMessage(tr("Redone: %1.").arg(text), false);
    }
}

void AppController::reportForeignDrop() {
    Q_EMIT statusMessage(tr("Nothing was dropped: the dragged items do not belong to this window's library. "
                            "Presets cannot be dragged between two running instances."),
                         true);
}

void AppController::dropStaleCut() {
    // A cut marks particular presets. Once any marked slot holds something
    // else - after a sort, a move, an undo - pasting would move the wrong
    // preset, so the mark is withdrawn instead. Nothing is lost: a cut never
    // removed anything.
    if (!clipboardIsCut_) {
        return;
    }
    for (std::size_t i = 0; i < cutSlots_.size(); ++i) {
        if (workspace_.at(cutSlots_[i]) != cutPresets_[i]) {
            cutSlots_.clear();
            cutPresets_.clear();
            clipboardIsCut_ = false;
            Q_EMIT clipboardChanged();
            return;
        }
    }
}

void AppController::cutSlots(const std::vector<SlotRef>& slots) {
    cutSlots_.clear();
    cutPresets_.clear();
    copied_.clear();
    for (const SlotRef& ref : slots) {
        if (workspace_.occupied(ref)) {
            cutSlots_.push_back(ref);
            cutPresets_.push_back(workspace_.at(ref));
        }
    }
    clipboardIsCut_ = !cutSlots_.empty();
    Q_EMIT clipboardChanged();
    if (clipboardIsCut_) {
        Q_EMIT statusMessage(tr("%n preset(s) marked for moving. They stay where they are until pasted.",
                                nullptr, static_cast<int>(cutSlots_.size())),
                             false);
    }
}

void AppController::copySlots(const std::vector<SlotRef>& slots) {
    std::vector<SlotRef> ordered = slots;
    std::sort(ordered.begin(), ordered.end());
    std::vector<PresetPtr> presets;
    for (const SlotRef& ref : ordered) {
        if (const PresetPtr& preset = workspace_.at(ref)) {
            presets.push_back(preset);
        }
    }
    copyPresets(presets);
}

void AppController::copyPresets(const std::vector<PresetPtr>& presets) {
    cutSlots_.clear();
    cutPresets_.clear();
    clipboardIsCut_ = false;
    copied_ = presets;
    Q_EMIT clipboardChanged();
    if (!copied_.empty()) {
        Q_EMIT statusMessage(tr("%n preset(s) copied.", nullptr, static_cast<int>(copied_.size())), false);
    }
}

bool AppController::paste(SlotRef target) {
    if (clipboardIsCut_) {
        // The move changes the cut slots, which withdraws the mark through
        // dropStaleCut(); work on a copy of the list.
        const std::vector<SlotRef> sources = cutSlots_;
        const bool moved = moveSlots(sources, target);
        if (moved) {
            clearClipboard();
        }
        return moved;
    }
    if (copied_.empty()) {
        return false;
    }
    return placeAt(copied_, target);
}

void AppController::clearClipboard() {
    const bool had = canPaste();
    cutSlots_.clear();
    cutPresets_.clear();
    copied_.clear();
    clipboardIsCut_ = false;
    if (had) {
        Q_EMIT clipboardChanged();
    }
}

bool AppController::canPaste() const noexcept {
    return clipboardIsCut_ ? !cutSlots_.empty() : !copied_.empty();
}

bool AppController::isCut(SlotRef slot) const noexcept {
    return clipboardIsCut_ && std::find(cutSlots_.begin(), cutSlots_.end(), slot) != cutSlots_.end();
}

bool AppController::removeFromLibrary(const std::vector<PresetPtr>& presets) {
    const RemovalPlan plan = planRemoval(library_, workspace_, presets);
    if (!plan.ok) {
        Q_EMIT statusMessage(toQString(plan.message), true);
        return false;
    }
    // A copied preset that leaves the Library must not be pasted back in.
    copied_.erase(std::remove_if(copied_.begin(), copied_.end(),
                                 [&plan](const PresetPtr& p) {
                                     return std::find(plan.ids.begin(), plan.ids.end(), p->id) !=
                                            plan.ids.end();
                                 }),
                  copied_.end());
    if (!applyRemoval(library_, plan, stack_)) {
        Q_EMIT statusMessage(tr("Nothing was removed."), true);
        return false;
    }
    Q_EMIT clipboardChanged();
    Q_EMIT statusMessage(tr("%1. The files were not touched.").arg(toQString(plan.text)), false);
    return true;
}

bool AppController::newProject() {
    if (importRunning()) {
        Q_EMIT statusMessage(tr("Wait for the import to finish first."), true);
        return false;
    }
    clearClipboard();
    stack_.clear();
    workspace_.reset({});
    library_.clear();
    lastReport_.clear();
    projectPath_.clear();
    libraryDirty_ = false;
    Q_EMIT projectStateChanged();
    Q_EMIT statusMessage(tr("New project."), false);
    return true;
}

bool AppController::saveProject(const QString& path, const ViewSettings& view) {
    const SaveResult result = library::saveProject(toPath(path), library_, workspace_, view);
    if (!result.ok) {
        Q_EMIT statusMessage(tr("Not saved: %1.").arg(toQString(result.message)), true);
        return false;
    }
    projectPath_ = path;
    libraryDirty_ = false;
    stack_.setClean();
    Q_EMIT projectStateChanged();
    Q_EMIT statusMessage(
        tr("Saved %1 (%2).").arg(toQString(toPath(path).filename()), toQString(result.message)), false);
    return true;
}

bool AppController::openProject(const QString& path, LoadedProject* report) {
    if (importRunning()) {
        Q_EMIT statusMessage(tr("Wait for the import to finish first."), true);
        return false;
    }
    LoadedProject loaded = loadProject(toPath(path));
    if (!loaded.ok) {
        Q_EMIT statusMessage(tr("Not opened: %1.").arg(toQString(loaded.message)), true);
        if (report != nullptr) {
            *report = std::move(loaded);
        }
        return false;
    }

    // Everything was read and resolved; only now is the session replaced.
    clearClipboard();
    stack_.clear();
    workspace_.reset({});
    library_.clear();
    lastReport_.clear();
    const auto stored = library_.add(std::move(loaded.presets));
    if (!stored.empty()) {
        Q_EMIT presetsAdded(0, static_cast<int>(stored.size()) - 1);
    }
    std::vector<std::pair<SlotRef, PresetPtr>> contents;
    contents.reserve(loaded.slots.size());
    for (const auto& [ref, index] : loaded.slots) {
        contents.emplace_back(ref, stored[index]);
    }
    workspace_.reset(contents);

    projectPath_ = path;
    libraryDirty_ = false;
    stack_.setClean();
    Q_EMIT projectStateChanged();

    QString text = tr("Opened %1: %n preset(s) present", nullptr, loaded.present)
                       .arg(toQString(toPath(path).filename()));
    if (loaded.missing + loaded.changed > 0) {
        text +=
            tr(", %1 missing, %2 changed - shown as placeholders").arg(loaded.missing).arg(loaded.changed);
    }
    Q_EMIT statusMessage(text + QLatin1Char('.'), loaded.missing + loaded.changed > 0);
    if (report != nullptr) {
        loaded.presets.clear(); // moved into the library
        *report = std::move(loaded);
    }
    return true;
}

bool AppController::openDiskImage(const QString& path) {
    auto opened = std::make_unique<OpenedImage>(openImage(toPath(path)));
    if (!opened->usable) {
        Q_EMIT statusMessage(tr("Not opened: %1.").arg(toQString(opened->message)), true);
        return false;
    }
    const auto& image = opened->image;
    const auto files = std::count_if(image.files.begin(), image.files.end(),
                                     [](const fat12::FileEntry& f) { return !f.directory; });
    const bool clean = image.validationState == ValidationState::Valid;
    // The display keeps the image as it is on disk until the first edit; the
    // edit state starts from the rebuilt form, which is what a save writes.
    EditStart start = startEditing(*opened);
    if (start.ok) {
        imageEdit_ = std::move(start.edit);
        imageEditBlocker_.clear();
        imageEditNotice_ = toQString(start.notice);
    } else {
        imageEdit_.reset();
        imageEditBlocker_ = toQString(start.message);
        imageEditNotice_.clear();
    }
    imageModified_ = false;
    diskImage_ = std::move(opened);
    Q_EMIT diskImageChanged();
    Q_EMIT statusMessage(tr("Opened disk image %1: %n file(s)%2.", nullptr, static_cast<int>(files))
                             .arg(toQString(diskImage_->path.filename()),
                                  clean ? QString() : tr(", with problems - see the diagnostics")),
                         !clean);
    return true;
}

void AppController::closeDiskImage() {
    if (diskImage_) {
        diskImage_.reset();
        imageEdit_.reset();
        imageEditBlocker_.clear();
        imageEditNotice_.clear();
        imageModified_ = false;
        Q_EMIT diskImageChanged();
    }
}

std::pair<std::uint16_t, std::uint16_t> AppController::nowForDos() {
    const QDateTime now = QDateTime::currentDateTime();
    const auto [date, time] = dosDateTime(now.date().year(), now.date().month(), now.date().day(),
                                          now.time().hour(), now.time().minute(), now.time().second());
    return {time, date};
}

void AppController::showEditedImage() {
    // What is displayed is always what the model builds - and what Save As
    // will write.
    auto shown = std::make_unique<OpenedImage>();
    shown->path = diskImage_ ? diskImage_->path : std::filesystem::path();
    shown->bytes = imageEdit_->bytes;
    fat12::ParseResult parsed = fat12::parse(shown->bytes);
    shown->image = std::move(parsed.image);
    shown->usable = parsed.usable;
    diskImage_ = std::move(shown);
    Q_EMIT diskImageChanged();
}

void AppController::newDiskImage() {
    library::ImageEdit edit;
    edit.bytes = fat12::build(edit.model).bytes;
    imageEdit_ = std::move(edit);
    imageEditBlocker_.clear();
    imageEditNotice_.clear();
    diskImage_.reset();
    showEditedImage();
    imageModified_ = false;
    Q_EMIT diskImageChanged();
    Q_EMIT statusMessage(tr("New empty 1.44 MB disk image. Nothing is written until Save Image As."), false);
}

bool AppController::addFileToImage(const QString& path, const QString& shortName) {
    if (!imageEdit_) {
        lastImageEditError_ = tr("This image cannot be edited: %1.").arg(imageEditBlocker_);
        Q_EMIT statusMessage(lastImageEditError_, true);
        return false;
    }
    std::string why;
    const auto name = fat12::makeShortName(shortName.toStdString(), why);
    if (!name) {
        lastImageEditError_ = tr("Not added: \"%1\" - %2.").arg(shortName, toQString(why));
        Q_EMIT statusMessage(lastImageEditError_, true);
        return false;
    }
    std::vector<std::uint8_t> data;
    const EditResult read = readFileForImage(toPath(path), data);
    if (!read.ok) {
        Q_EMIT statusMessage(
            tr("Not added: %1 - %2.").arg(toQString(toPath(path).filename()), toQString(read.message)), true);
        return false;
    }
    const auto [time, date] = nowForDos();
    const EditResult added = addFile(*imageEdit_, *name, std::move(data), time, date);
    if (!added.ok) {
        lastImageEditError_ = tr("Not added: %1.").arg(toQString(added.message));
        Q_EMIT statusMessage(lastImageEditError_, true);
        return false;
    }
    lastImageEditError_.clear();
    imageModified_ = true;
    showEditedImage();
    Q_EMIT statusMessage(tr("Added %1 to the image (%2). Not saved yet.")
                             .arg(toQString(fat12::displayShortName(*name)), toQString(added.message)),
                         false);
    return true;
}

bool AppController::replaceImageFile(std::size_t index, const QString& path) {
    if (!imageEdit_) {
        return false;
    }
    std::vector<std::uint8_t> data;
    const EditResult read = readFileForImage(toPath(path), data);
    if (!read.ok) {
        Q_EMIT statusMessage(tr("Not replaced: %1.").arg(toQString(read.message)), true);
        return false;
    }
    const auto [time, date] = nowForDos();
    const EditResult replaced = replaceFile(*imageEdit_, index, std::move(data), time, date);
    if (!replaced.ok) {
        Q_EMIT statusMessage(tr("Not replaced: %1.").arg(toQString(replaced.message)), true);
        return false;
    }
    imageModified_ = true;
    showEditedImage();
    Q_EMIT statusMessage(tr("Replaced the file's contents. Not saved yet."), false);
    return true;
}

bool AppController::renameImageFile(std::size_t index, const QString& shortName) {
    if (!imageEdit_) {
        return false;
    }
    std::string why;
    const auto name = fat12::makeShortName(shortName.toStdString(), why);
    if (!name) {
        Q_EMIT statusMessage(tr("Not renamed: \"%1\" - %2.").arg(shortName, toQString(why)), true);
        return false;
    }
    const EditResult renamed = renameFile(*imageEdit_, index, *name);
    if (!renamed.ok) {
        Q_EMIT statusMessage(tr("Not renamed: %1.").arg(toQString(renamed.message)), true);
        return false;
    }
    imageModified_ = true;
    showEditedImage();
    return true;
}

bool AppController::removeImageFiles(const std::vector<std::size_t>& indexes) {
    if (!imageEdit_) {
        return false;
    }
    const EditResult removed = removeFiles(*imageEdit_, indexes);
    if (!removed.ok) {
        Q_EMIT statusMessage(tr("Nothing removed: %1.").arg(toQString(removed.message)), true);
        return false;
    }
    imageModified_ = true;
    showEditedImage();
    Q_EMIT statusMessage(
        tr("%n file(s) removed from the image. Not saved yet.", nullptr, static_cast<int>(indexes.size())),
        false);
    return true;
}

void AppController::setImageWritingEnabled(bool enabled) {
    imageWritingEnabled_ = enabled;
    Q_EMIT diskImageChanged();
}

ExportResult AppController::saveDiskImageAs(const QString& path) {
    if (!imageWritingEnabled_) {
        ExportResult refused;
        refused.outcome = ExportOutcome::NotExportable;
        refused.message =
            "writing disk images is experimental and turned off - enable it in the Disk menu first";
        Q_EMIT statusMessage(tr("Image not saved: %1.").arg(toQString(refused.message)), true);
        return refused;
    }
    if (!imageEdit_) {
        ExportResult refused;
        refused.outcome = ExportOutcome::NotExportable;
        refused.message = imageEditBlocker_.toStdString();
        return refused;
    }
    ExportResult saved = saveImageAs(*imageEdit_, toPath(path));
    if (saved.ok()) {
        imageModified_ = false;
        diskImage_->path = saved.target;
        Q_EMIT diskImageChanged();
        // The level is part of the message, as Q4 asks of every write below
        // GoldenTested.
        Q_EMIT statusMessage(tr("Saved disk image %1 (%2; image writing: %3).")
                                 .arg(toQString(saved.target.filename()), toQString(saved.message),
                                      toQString(k5000::toString(fat12::support().writing))),
                             false);
    } else {
        Q_EMIT statusMessage(tr("Image not saved: %1.").arg(toQString(saved.message)), true);
    }
    return saved;
}

std::vector<ExportResult> AppController::extractFromImage(const std::vector<const fat12::FileEntry*>& files,
                                                          const QString& directory, bool keepFolders) {
    if (!diskImage_) {
        return {};
    }
    std::vector<ExportResult> results = extractImageFiles(*diskImage_, files, toPath(directory), keepFolders);
    const int written = static_cast<int>(
        std::count_if(results.begin(), results.end(), [](const ExportResult& r) { return r.ok(); }));
    const int refused = static_cast<int>(results.size()) - written;
    QString text = tr("%n file(s) extracted", nullptr, written);
    if (refused > 0) {
        text += tr(", %n not extracted", nullptr, refused);
    }
    Q_EMIT statusMessage(text + QLatin1Char('.'), refused > 0);
    return results;
}

ExportResult AppController::exportToFile(const PresetPtr& preset, const QString& file) {
    if (!preset) {
        return {};
    }
    ExportResult result = exportKa1(*preset, toPath(file));
    Q_EMIT statusMessage(
        result.ok()
            ? tr("Exported %1 (%2).").arg(toQString(result.target.filename()), toQString(result.message))
            : tr("Not exported: %1.").arg(toQString(result.message)),
        !result.ok());
    return result;
}

void AppController::setBankWritingEnabled(bool enabled) {
    bankWritingEnabled_ = enabled;
    Q_EMIT bankWritingChanged();
}

namespace {

ExportResult refusedWrite(const QString& file, std::string message) {
    ExportResult r;
    r.outcome = ExportOutcome::NotExportable;
    r.target = toPath(file);
    r.message = std::move(message);
    return r;
}

const char* const kBankWritingOff =
    "writing banks and SysEx is experimental and turned off - enable it in the Bank menu first";

} // namespace

ExportResult AppController::saveBankAsKaa(BankId bank, const QString& file) {
    ExportResult r = bankWritingEnabled_ ? library::saveBankAsKaa(workspace_, bank, toPath(file))
                                         : refusedWrite(file, kBankWritingOff);
    Q_EMIT statusMessage(r.ok() ? tr("Saved Bank %1 as %2 (%3; KAA writing: %4).")
                                      .arg(QLatin1Char(bankLetter(bank)), toQString(r.target.filename()),
                                           toQString(r.message),
                                           toQString(k5000::toString(kaa::support().writing)))
                                : tr("Bank not saved: %1.").arg(toQString(r.message)),
                         !r.ok());
    return r;
}

ExportResult AppController::saveBankAsSyx(BankId bank, const QString& file) {
    ExportResult r = bankWritingEnabled_
                         ? library::saveBankAsSyx(workspace_, bank, sysexChannel_, toPath(file))
                         : refusedWrite(file, kBankWritingOff);
    Q_EMIT statusMessage(
        r.ok() ? tr("Saved Bank %1 as SysEx %2 (%3; unit channel %4; SysEx writing: %5).")
                     .arg(QLatin1Char(bankLetter(bank)), toQString(r.target.filename()), toQString(r.message))
                     .arg(sysexChannel_ + 1)
                     .arg(toQString(k5000::toString(sysex::support().writing)))
               : tr("Bank not saved: %1.").arg(toQString(r.message)),
        !r.ok());
    return r;
}

ExportResult AppController::exportSlotAsSyx(SlotRef slot, const QString& file) {
    const PresetPtr& preset = workspace_.at(slot);
    ExportResult r =
        !bankWritingEnabled_ ? refusedWrite(file, kBankWritingOff)
        : !preset            ? refusedWrite(file, "the slot is empty")
                  : library::exportSyxSingle(*preset, slot.bank, slot.slot, sysexChannel_, toPath(file));
    Q_EMIT statusMessage(r.ok() ? tr("Exported %1 as SysEx %2 (%3; SysEx writing: %4).")
                                      .arg(toQString(slot.label()), toQString(r.target.filename()),
                                           toQString(r.message),
                                           toQString(k5000::toString(sysex::support().writing)))
                                : tr("Not exported: %1.").arg(toQString(r.message)),
                         !r.ok());
    return r;
}

bool AppController::newImageFromWorkspace() {
    if (!bankWritingEnabled_) {
        Q_EMIT statusMessage(tr("No image built: %1.").arg(QString::fromLatin1(kBankWritingOff)), true);
        return false;
    }
    library::ImageEdit edit;
    edit.bytes = fat12::build(edit.model).bytes;
    const auto [time, date] = nowForDos();
    int banks = 0;
    for (const BankId bank : kAllBanks) {
        if (workspace_.occupiedCount(bank) == 0) {
            continue;
        }
        const library::BankContent content = library::bankContent(workspace_, bank);
        std::vector<kaa::BankEntry> entries;
        for (const auto& [slot, patch] : content.slots) {
            entries.push_back({slot, patch});
        }
        const kaa::BuildResult built = content.ok ? kaa::buildBank(std::move(entries)) : kaa::BuildResult{};
        if (!built.ok) {
            Q_EMIT statusMessage(tr("No image built: Bank %1 - %2.")
                                     .arg(QLatin1Char(bankLetter(bank)),
                                          toQString(content.ok ? built.message : content.message)),
                                 true);
            return false;
        }
        std::string why;
        const auto name = fat12::makeShortName(std::string("BANK") + bankLetter(bank) + ".KAA", why);
        const EditResult added = addFile(edit, *name, built.bytes, time, date);
        if (!added.ok) {
            Q_EMIT statusMessage(tr("No image built: %1.").arg(toQString(added.message)), true);
            return false;
        }
        ++banks;
    }
    if (banks == 0) {
        Q_EMIT statusMessage(tr("No image built: every workspace bank is empty."), true);
        return false;
    }
    imageEdit_ = std::move(edit);
    imageEditBlocker_.clear();
    imageEditNotice_.clear();
    diskImage_.reset();
    showEditedImage();
    imageModified_ = true;
    Q_EMIT diskImageChanged();
    Q_EMIT statusMessage(
        tr("New disk image with %n bank(s) from the workspace. Nothing is written until Save "
           "Image As.",
           nullptr, banks),
        false);
    return true;
}

bool AppController::openMultiFile(const QString& path) {
    const auto file = toPath(path);
    std::vector<std::uint8_t> bytes;
    const EditResult read = readFileForImage(file, bytes); // bounded read of a whole small file
    if (!read.ok) {
        Q_EMIT statusMessage(tr("Multis not opened: %1.").arg(toQString(read.message)), true);
        return false;
    }
    MultiFile loaded;
    loaded.path = file;
    std::string ext = file.extension().string();
    for (char& c : ext) {
        c = static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
    }
    if (ext == ".SYX") {
        for (const sysex::Frame& frame : sysex::splitFrames(bytes, bytes.size() + 2).frames) {
            const sysex::DecodedMultis decoded = sysex::decodeMultis(frame);
            for (const sysex::DumpMulti& m : decoded.multis) {
                loaded.multis.push_back(m.multi);
                loaded.numbers.push_back(m.number);
            }
        }
    } else if (bytes.size() == kc1::kBankSize) {
        const kc1::MultiBank bank = kc1::parseMultiBank(bytes);
        for (std::size_t i = 0; i < bank.multis.size(); ++i) {
            loaded.multis.push_back(bank.multis[i]);
            loaded.numbers.push_back(static_cast<int>(i));
        }
    } else if (bytes.size() == kc1::kMultiSize) {
        loaded.multis.push_back(kc1::parseMulti(bytes));
        loaded.numbers.push_back(0);
    }
    if (loaded.multis.empty()) {
        Q_EMIT statusMessage(tr("%1 holds no Multi this version can read.").arg(toQString(file.filename())),
                             true);
        return false;
    }
    loaded.message = tr("%n Multi(s); Multi reading: %1", nullptr, static_cast<int>(loaded.multis.size()))
                         .arg(toQString(k5000::toString(kc1::support().parsing)));
    multiFiles_.push_back(std::move(loaded));
    Q_EMIT multisChanged();
    return true;
}

void AppController::closeMultiFiles() {
    multiFiles_.clear();
    Q_EMIT multisChanged();
}

QString AppController::sectionTarget(const kc1::Section& section, bool* problem) const {
    const kc1::InstrumentRef& ref = section.instrument;
    const QString label = toQString(ref.label());
    const auto set = [problem](bool value) {
        if (problem != nullptr) {
            *problem = value;
        }
    };
    std::optional<BankId> bank;
    switch (ref.bank) {
    case kc1::InstrumentBank::A:
        bank = BankId::A;
        break;
    case kc1::InstrumentBank::D:
        bank = BankId::D;
        break;
    case kc1::InstrumentBank::E:
        bank = BankId::E;
        break;
    case kc1::InstrumentBank::F:
        bank = BankId::F;
        break;
    case kc1::InstrumentBank::GM:
    case kc1::InstrumentBank::B:
        set(false);
        return tr("%1 - ROM bank, not in the workspace").arg(label);
    case kc1::InstrumentBank::OutOfRange:
        set(true);
        return tr("%1 - not a valid instrument number").arg(label);
    }
    const PresetPtr& preset = workspace_.at({*bank, ref.slot});
    if (!preset) {
        set(true);
        return tr("%1 - empty in the workspace").arg(label);
    }
    set(false);
    return QStringLiteral("%1 %2").arg(label, toQString(preset->single.trimmedName()));
}

int AppController::sectionsReferring(const std::vector<SlotRef>& slots) const {
    int count = 0;
    for (const MultiFile& file : multiFiles_) {
        for (const kc1::Multi& multi : file.multis) {
            for (const kc1::Section& section : multi.sections) {
                for (const SlotRef& slot : slots) {
                    const auto number =
                        kc1::encodeInstrument(slot.bank == BankId::A   ? kc1::InstrumentBank::A
                                              : slot.bank == BankId::D ? kc1::InstrumentBank::D
                                              : slot.bank == BankId::E ? kc1::InstrumentBank::E
                                                                       : kc1::InstrumentBank::F,
                                              slot.slot);
                    if (number && *number == section.instrument.number) {
                        ++count;
                    }
                }
            }
        }
    }
    return count;
}

void AppController::setPresetRenamingEnabled(bool enabled) {
    presetRenamingEnabled_ = enabled;
    Q_EMIT presetRenamingChanged();
}

bool AppController::renamable(const PresetPtr& preset) {
    return preset && preset->usable() && preset->single.validationState == ValidationState::Valid;
}

ExportResult AppController::exportRenamedCopy(const PresetPtr& preset, const QString& newName,
                                              const QString& file) {
    ExportResult result;
    result.target = toPath(file);
    if (!presetRenamingEnabled_) {
        result.outcome = ExportOutcome::NotExportable;
        result.message = "renaming presets is turned off - enable it in the Edit menu first";
    } else if (!renamable(preset)) {
        result.outcome = ExportOutcome::NotExportable;
        result.message = "only a preset that reads as Valid, with its source present, can be renamed";
    } else {
        result = exportRenamedKa1(*preset, newName.toStdString(), toPath(file));
    }
    if (!result.ok()) {
        Q_EMIT statusMessage(tr("Renamed copy not written: %1.").arg(toQString(result.message)), true);
        return result;
    }

    // The copy is a file of its own, so it enters the library like any import:
    // from disk, read back and parsed again. The import report of the last
    // real import is left alone.
    QString added = tr("It could not be added to the library; import it to use it.");
    if (!importRunning()) {
        ImportResult imported = importPaths({result.target}, importOptions());
        if (imported.presets.size() == 1 && imported.presets.front().usable()) {
            const int first = static_cast<int>(library_.size());
            library_.add(std::move(imported.presets));
            Q_EMIT presetsAdded(first, first);
            libraryDirty_ = true;
            Q_EMIT projectStateChanged();
            added = tr("Added to the library.");
        }
    }
    // The level is part of the message, as Q4 asks of every write below
    // GoldenTested.
    Q_EMIT statusMessage(tr("Wrote renamed copy %1 (%2; KA1 writing: %3). %4")
                             .arg(toQString(result.target.filename()), toQString(result.message),
                                  toQString(k5000::toString(ka1::support().writing)), added),
                         false);
    return result;
}

std::vector<ExportResult> AppController::exportToDirectory(const std::vector<ExportItem>& items,
                                                           const QString& directory) {
    std::vector<ExportResult> results = exportBatch(items, toPath(directory));
    const int written = static_cast<int>(
        std::count_if(results.begin(), results.end(), [](const ExportResult& r) { return r.ok(); }));
    const int refused = static_cast<int>(results.size()) - written;
    QString text = tr("%n file(s) exported", nullptr, written);
    if (refused > 0) {
        text += tr(", %n not exported", nullptr, refused);
    }
    Q_EMIT statusMessage(text + QLatin1Char('.'), refused > 0);
    return results;
}

} // namespace k5000::gui
