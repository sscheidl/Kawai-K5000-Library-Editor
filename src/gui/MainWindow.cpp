#include "MainWindow.h"

#include "Convert.h"
#include "k5000/ka1/Parser.h"
#include "k5000/ka1/Writer.h"
#include "k5000/kaa/Bank.h"
#include "k5000/kc1/Multi.h"
#include "k5000/sysex/K5000.h"

#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QResizeEvent>
#include <QSettings>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace k5000::gui {

using namespace k5000::library;

namespace {

/// Mouse 4 / Mouse 5 anywhere in the window walk the navigation history
/// (specification section 14). Nothing else is bound to an auxiliary button,
/// and a press in a dialog is left alone.
class NavigationButtons : public QObject {
public:
    explicit NavigationButtons(MainWindow& window) : QObject(&window), window_(window) {}

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::MouseButtonPress) {
            const Qt::MouseButton button = static_cast<QMouseEvent*>(event)->button();
            const auto* widget = qobject_cast<QWidget*>(watched);
            if ((button == Qt::BackButton || button == Qt::ForwardButton) && widget != nullptr &&
                widget->window() == &window_) {
                if (button == Qt::BackButton) {
                    window_.goBack();
                } else {
                    window_.goForward();
                }
                return true;
            }
        }
        return false;
    }

private:
    MainWindow& window_;
};

} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    resize(1500, 900);
    setMinimumSize(980, 600);

    library_ = new LibraryPanel(controller_, this);
    for (const BankId bank : kAllBanks) {
        banks_[static_cast<std::size_t>(bank)] = new BankPanel(controller_, bank, this);
    }
    inspector_ = new InspectorPanel(this);

    // Bank switch. Hovering a drag over a button brings that bank forward, so
    // a cross-bank drag needs no mode change. E and F appear only with an ME-1.
    bankSwitch_ = new QWidget(this);
    auto* switchLayout = new QHBoxLayout(bankSwitch_);
    switchLayout->setContentsMargins(0, 0, 0, 0);
    switchLayout->setSpacing(5);
    for (const BankId bank : kAllBanks) {
        auto* button = new QPushButton(tr("Bank %1").arg(QLatin1Char(bankLetter(bank))), this);
        button->setObjectName(QStringLiteral("bankSwitch"));
        button->setCheckable(true);
        button->setAcceptDrops(true);
        button->installEventFilter(this);
        connect(button, &QPushButton::clicked, this, [this, bank] { showBank(bank); });
        switches_[static_cast<std::size_t>(bank)] = button;
        switchLayout->addWidget(button);
    }
    switchLayout->addStretch(1);

    auto* banks = new QSplitter(Qt::Horizontal, this);
    banks->setChildrenCollapsible(false);
    for (BankPanel* panel : banks_) {
        banks->addWidget(panel);
    }

    auto* center = new QWidget(this);
    auto* centerLayout = new QVBoxLayout(center);
    centerLayout->setContentsMargins(0, 0, 0, 0);
    centerLayout->setSpacing(6);
    centerLayout->addWidget(bankSwitch_);
    centerLayout->addWidget(banks, 1);

    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);
    splitter->addWidget(library_);
    splitter->addWidget(center);
    splitter->addWidget(inspector_);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setStretchFactor(2, 0);
    splitter->setSizes({500, 700, 300});
    library_->setMinimumWidth(320);
    inspector_->setMinimumWidth(260);

    auto* page = new QWidget(this);
    auto* pageLayout = new QVBoxLayout(page);
    pageLayout->setContentsMargins(0, 0, 0, 0);
    pageLayout->setSpacing(0);
    pageLayout->addWidget(createNavigationBar());
    auto* body = new QWidget(page);
    auto* bodyLayout = new QVBoxLayout(body);
    bodyLayout->setContentsMargins(10, 10, 10, 10);
    diskPanel_ = new DiskImagePanel(controller_, body);
    multisPanel_ = new MultisPanel(controller_, body);
    settingsPanel_ = new SettingsPanel(body);
    stack_ = new QStackedWidget(body);
    stack_->addWidget(splitter);       // Destination::Singles
    stack_->addWidget(diskPanel_);     // Destination::DiskImages
    stack_->addWidget(multisPanel_);   // Destination::Multis
    stack_->addWidget(settingsPanel_); // Destination::Settings
    devicePanel_ = new DevicePanel(device_, controller_, body);
    stack_->addWidget(devicePanel_); // Destination::SysEx
    bodyLayout->addWidget(stack_);
    pageLayout->addWidget(body, 1);
    setCentralWidget(page);

    progress_ = new QProgressBar(this);
    progress_->setFixedWidth(180);
    progress_->hide();
    cancelImport_ = new QPushButton(tr("Cancel"), this);
    cancelImport_->hide();
    statusBar()->addPermanentWidget(progress_);
    statusBar()->addPermanentWidget(cancelImport_);
    connect(cancelImport_, &QPushButton::clicked, &controller_, &AppController::cancelImport);

    createActions();
    createMenus();
    connectViews();

    // The Settings page shows the same switches as the menus: one action each.
    for (QAction* action :
         {enablePresetRenamingAction, enableBankWritingAction, enableImageWritingAction, me1Action}) {
        settingsPanel_->addSwitch(action);
    }
    connect(settingsPanel_, &SettingsPanel::densityChosen, this,
            [this](int density) { setDensity(static_cast<Density>(std::clamp(density, 0, 2))); });
    connect(settingsPanel_, &SettingsPanel::layoutChosen, this,
            [this](int layout) { setBankLayout(static_cast<BankLayout>(std::clamp(layout, 0, 2))); });
    connect(settingsPanel_, &SettingsPanel::channelChosen, this, [this](int channel) {
        controller_.setSysexChannel(static_cast<std::uint8_t>(std::clamp(channel, 1, 16) - 1));
        updateActions();
    });

    // Mouse 4 / Mouse 5 arrive at whichever widget is under the pointer.
    qApp->installEventFilter(new NavigationButtons(*this));

    kaaDropPrompt = [this](const QString& file, SlotRef target) {
        QMessageBox box(
            QMessageBox::Question, tr("Bank File Dropped"),
            tr("%1 is a bank file. What should happen with its presets?").arg(QFileInfo(file).fileName()),
            QMessageBox::NoButton, this);
        box.setInformativeText(
            tr("They are added to the Library in every case. An occupied slot is never overwritten: if one "
               "is in the way, nothing is placed."));
        const QChar letter = QLatin1Char(bankLetter(target.bank));
        QAbstractButton* open =
            box.addButton(tr("Open as Bank %1 (own slot numbers)").arg(letter), QMessageBox::AcceptRole);
        QAbstractButton* insert =
            box.addButton(tr("Insert from %1").arg(toQString(target.label())), QMessageBox::ActionRole);
        QAbstractButton* libraryOnly = box.addButton(tr("Library Only"), QMessageBox::ActionRole);
        box.addButton(QMessageBox::Cancel);
        box.exec();
        return box.clickedButton() == open          ? KaaDropChoice::OpenAsBank
               : box.clickedButton() == insert      ? KaaDropChoice::InsertAtSlot
               : box.clickedButton() == libraryOnly ? KaaDropChoice::LibraryOnly
                                                    : KaaDropChoice::Cancel;
    };
    controller_.kaaDropPrompt = [this](const QString& file, SlotRef target) {
        return kaaDropPrompt(file, target);
    };
    connect(multisPanel_, &MultisPanel::filesDropped, this, &MainWindow::openMultiFiles);
    // Sending a Multi: the page says which, the SysEx page shows what happens.
    const auto updateMultiSending = [this] {
        multisPanel_->setSendPossible(device_.connected() && !device_.busy() && device_.canSend() &&
                                      controller_.bankWritingEnabled());
    };
    connect(&device_, &DeviceController::stateChanged, this, updateMultiSending);
    connect(&controller_, &AppController::bankWritingChanged, this, updateMultiSending);
    connect(multisPanel_, &MultisPanel::sendMultiRequested, this, [this](int file, int index) {
        const auto& files = controller_.multiFiles();
        if (static_cast<std::size_t>(file) >= files.size() ||
            static_cast<std::size_t>(index) >= files[static_cast<std::size_t>(file)].multis.size()) {
            return;
        }
        const AppController::MultiFile& from = files[static_cast<std::size_t>(file)];
        if (device_.sendMulti(from.multis[static_cast<std::size_t>(index)],
                              from.numbers[static_cast<std::size_t>(index)],
                              devicePanel_->waitReplyBox()->isChecked())) {
            showDestination(Destination::SysEx);
        }
    });
    connect(multisPanel_, &MultisPanel::sendBankRequested, this, [this](int file) {
        const auto& files = controller_.multiFiles();
        if (static_cast<std::size_t>(file) >= files.size()) {
            return;
        }
        const AppController::MultiFile& from = files[static_cast<std::size_t>(file)];
        if (device_.sendMultiBank(from.multis, from.numbers, toQString(from.path.filename()),
                                  devicePanel_->waitReplyBox()->isChecked())) {
            showDestination(Destination::SysEx);
        }
    });

    sendConfirmPrompt = [this](const QString& what) {
        QMessageBox box(QMessageBox::Warning, tr("Send to the Instrument"), what, QMessageBox::NoButton,
                        this);
        box.setInformativeText(
            tr("This cannot be undone from here, and sending has not been tried on a K5000 "
               "yet. Save what the instrument holds first if you need it."));
        QAbstractButton* send = box.addButton(tr("Send"), QMessageBox::AcceptRole);
        box.setDefaultButton(box.addButton(QMessageBox::Cancel));
        box.exec();
        return box.clickedButton() == send;
    };
    device_.confirmSend = [this](const QString& what) { return sendConfirmPrompt(what); };
    // Listed on the Multis page; the SysEx page stays in front.
    connect(&device_, &DeviceController::multisReceived, this,
            [this](const QString& file) { controller_.openMultiFile(file); });
    device_.captureFilePrompt = [this](const QString& suggestion) {
        return newFilePrompt(tr("Save the Received Dump"), suggestion, tr("SysEx files (*.syx)"),
                             QStringLiteral("syx"));
    };

    unsavedChangesPrompt = [this] {
        const QString name = controller_.projectPath().isEmpty()
                                 ? tr("Untitled")
                                 : QFileInfo(controller_.projectPath()).fileName();
        const auto answer = QMessageBox::question(
            this, tr("Unsaved Changes"),
            tr("Save the changes to %1?\n\nUnsaved changes are the Library list and the bank arrangement. "
               "Preset files are never changed either way.")
                .arg(name),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
        return answer == QMessageBox::Save      ? UnsavedChoice::Save
               : answer == QMessageBox::Discard ? UnsavedChoice::Discard
                                                : UnsavedChoice::Cancel;
    };
    saveAsPrompt = [this] {
        const QString suggested = controller_.projectPath().isEmpty()
                                      ? tr("Untitled%1").arg(QString::fromLatin1(library::kProjectExtension))
                                      : controller_.projectPath();
        // The dialog adds the extension itself, before it asks whether to
        // replace an existing file - so the confirmation covers the real name.
        QFileDialog dialog(
            this, tr("Save Project As"), suggested,
            tr("K5000 Librarian projects (*%1)").arg(QString::fromLatin1(library::kProjectExtension)));
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setDefaultSuffix(QString::fromLatin1(library::kProjectExtension).mid(1));
        return dialog.exec() == QDialog::Accepted && !dialog.selectedFiles().isEmpty()
                   ? dialog.selectedFiles().first()
                   : QString();
    };
    openProblemsReport = [this](const QString& summary, const QStringList& problems) {
        QMessageBox box(problems.isEmpty() ? QMessageBox::Critical : QMessageBox::Warning, tr("Open Project"),
                        summary, QMessageBox::Ok, this);
        if (!problems.isEmpty()) {
            box.setDetailedText(problems.join(QLatin1Char('\n')));
        }
        box.exec();
    };
    connect(&controller_, &AppController::projectStateChanged, this, &MainWindow::updateWindowTitle);
    extractDirectoryPrompt = [this] {
        return QFileDialog::getExistingDirectory(
            this, tr("Extract into folder (existing files are never replaced)"));
    };
    extractionReport = [this](const QString& summary, const QStringList& details) {
        QMessageBox box(QMessageBox::Warning, tr("Extract from Disk Image"), summary, QMessageBox::Ok, this);
        box.setDetailedText(details.join(QLatin1Char('\n')));
        box.exec();
    };
    connect(&controller_, &AppController::diskImageChanged, this, &MainWindow::updateActions);
    connect(&controller_, &AppController::presetRenamingChanged, this, &MainWindow::updateActions);
    connect(&controller_, &AppController::bankWritingChanged, this, &MainWindow::updateActions);
    connect(&controller_, &AppController::multisChanged, this, &MainWindow::updateActions);
    connect(diskPanel_, &DiskImagePanel::filesDropped, this, &MainWindow::dropOnDiskPage);
    addToImagePrompt = [this] {
        return QFileDialog::getOpenFileNames(
            this, tr("Add Files to the Disk Image"), {},
            tr("K5000 files (*.ka1 *.KA1 *.kaa *.KAA *.kc1 *.KC1 *.kca *.KCA *.kra "
               "*.KRA);;All files (*)"));
    };
    replaceInImagePrompt = [this] { return QFileDialog::getOpenFileName(this, tr("Replace With File")); };
    imageNamePrompt = [this](const QString& suggestion, const QString& reason) {
        bool ok = false;
        const QString name =
            QInputDialog::getText(this, tr("8.3 Name"), reason, QLineEdit::Normal, suggestion, &ok);
        return ok ? name.trimmed() : QString();
    };
    presetNamePrompt = [this](const QString& current, const QString& prompt) -> std::optional<QString> {
        bool ok = false;
        const QString name =
            QInputDialog::getText(this, tr("Rename as New KA1"), prompt, QLineEdit::Normal, current, &ok);
        return ok ? std::optional<QString>(name) : std::nullopt;
    };
    renamedCopyPrompt = [this](const QString& suggestion) {
        QFileDialog dialog(this, tr("Save Renamed Copy (a new file)"), {}, tr("K5000 single (*.KA1)"));
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setDefaultSuffix(QStringLiteral("KA1"));
        dialog.selectFile(suggestion);
        dialog.setOption(QFileDialog::DontConfirmOverwrite, true); // an existing file is refused anyway
        return dialog.exec() == QDialog::Accepted && !dialog.selectedFiles().isEmpty()
                   ? dialog.selectedFiles().first()
                   : QString();
    };
    newFilePrompt = [this](const QString& title, const QString& suggestion, const QString& filter,
                           const QString& suffix) {
        QFileDialog dialog(this, title, {}, filter);
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setDefaultSuffix(suffix);
        dialog.selectFile(suggestion);
        dialog.setOption(QFileDialog::DontConfirmOverwrite, true); // an existing file is refused anyway
        return dialog.exec() == QDialog::Accepted && !dialog.selectedFiles().isEmpty()
                   ? dialog.selectedFiles().first()
                   : QString();
    };
    channelPrompt = [this](int current) -> std::optional<int> {
        bool ok = false;
        const int channel =
            QInputDialog::getInt(this, tr("SysEx Unit Channel"),
                                 tr("The K5000's unit (system) channel, 1 to 16:"), current, 1, 16, 1, &ok);
        return ok ? std::optional<int>(channel) : std::nullopt;
    };
    multiFilesPrompt = [this] {
        return QFileDialog::getOpenFileNames(
            this, tr("Open Multis"), {},
            tr("K5000 Multis (*.kca *.KCA *.kc1 *.KC1 *.syx *.SYX);;All files (*)"));
    };
    saveImageAsPrompt = [this] {
        QFileDialog dialog(this, tr("Save Image As (a new file; existing files are never replaced)"), {},
                           tr("1.44 MB floppy images (*.img)"));
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setDefaultSuffix(QStringLiteral("img"));
        dialog.setOption(QFileDialog::DontConfirmOverwrite, true); // an existing file is refused anyway
        return dialog.exec() == QDialog::Accepted && !dialog.selectedFiles().isEmpty()
                   ? dialog.selectedFiles().first()
                   : QString();
    };
    unsavedImagePrompt = [this] {
        const auto answer = QMessageBox::question(
            this, tr("Unsaved Disk Image"),
            tr("The disk image has changes that are not saved. Save them as a new image file?\n\nThe image "
               "that "
               "was opened is not changed either way."),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
        return answer == QMessageBox::Save      ? UnsavedChoice::Save
               : answer == QMessageBox::Discard ? UnsavedChoice::Discard
                                                : UnsavedChoice::Cancel;
    };
    connect(diskPanel_->table(), &QTableWidget::itemSelectionChanged, this, &MainWindow::updateActions);
    rebuildRecentMenu();
    updateWindowTitle();

    setDensity(Density::Normal);
    updateBankLayout();
    showBank(BankId::A);
    updateActions();
    updateInspector();
    statusBar()->showMessage(
        tr("Import KA1 files, KAA banks or folders to begin. Source files are never modified."));
}

QWidget* MainWindow::createNavigationBar() {
    auto* bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("navBar"));
    bar->setAttribute(Qt::WA_StyledBackground, true);

    auto* mark = new QLabel(QStringLiteral("K5"), bar);
    mark->setObjectName(QStringLiteral("brandMark"));
    mark->setAlignment(Qt::AlignCenter);
    auto* title = new QLabel(tr("K5000 Librarian"), bar);
    title->setObjectName(QStringLiteral("brandTitle"));
    auto* sub = new QLabel(tr("Offline patch library \u00b7 K5000S / K5000R"), bar);
    sub->setObjectName(QStringLiteral("brandSub"));
    auto* brand = new QVBoxLayout;
    brand->setSpacing(1);
    brand->addWidget(title);
    brand->addWidget(sub);

    auto* layout = new QHBoxLayout(bar);
    layout->setContentsMargins(14, 9, 14, 9);
    layout->setSpacing(10);
    layout->addWidget(mark);
    layout->addLayout(brand);
    layout->addSpacing(24);

    // The five destinations of the specification.
    const QStringList destinations{tr("Singles"), tr("Multis"), tr("Disk Images"), tr("SysEx"),
                                   tr("Settings")};
    for (int i = 0; i < destinations.size(); ++i) {
        auto* tab = new QPushButton(destinations[i], bar);
        tab->setObjectName(QStringLiteral("navTab"));
        tab->setCheckable(true);
        tab->setChecked(i == 0);

        navTabs_.push_back(tab);
        layout->addWidget(tab);
    }
    connect(navTabs_[0], &QPushButton::clicked, this, [this] { showDestination(Destination::Singles); });
    connect(navTabs_[1], &QPushButton::clicked, this, [this] { showDestination(Destination::Multis); });
    connect(navTabs_[2], &QPushButton::clicked, this, [this] { showDestination(Destination::DiskImages); });
    connect(navTabs_[3], &QPushButton::clicked, this, [this] { showDestination(Destination::SysEx); });
    connect(navTabs_[4], &QPushButton::clicked, this, [this] { showDestination(Destination::Settings); });
    layout->addStretch(1);
    return bar;
}

void MainWindow::createActions() {
    const auto make = [this](const QString& text, const QKeySequence& shortcut, auto slot) {
        auto* action = new QAction(text, this);
        if (!shortcut.isEmpty()) {
            action->setShortcut(shortcut);
        }
        connect(action, &QAction::triggered, this, slot);
        addAction(action);
        return action;
    };

    // Ctrl+O, Ctrl+S and Ctrl+Shift+S belong to the project (specification
    // section 13). Importing moved to Ctrl+I.
    newProjectAction = make(tr("&New Project"), QKeySequence::New, [this] { newProject(); });
    openProjectAction =
        make(tr("&Open Project..."), QKeySequence::Open, [this] { openProjectInteractive(); });
    saveProjectAction =
        make(tr("&Save Project"), QKeySequence::Save, [this] { saveProjectInteractive(false); });
    saveProjectAsAction = make(tr("Save Project &As..."), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S),
                               [this] { saveProjectInteractive(true); });
    importFilesAction =
        make(tr("&Import Files..."), QKeySequence(Qt::CTRL | Qt::Key_I), [this] { importFiles(); });
    importFolderAction = make(tr("Import &Folder..."), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I),
                              [this] { importFolder(); });
    importReportAction = make(tr("Import &Report..."), {}, [this] { showImportReport(); });
    exportAction =
        make(tr("&Export as KA1..."), QKeySequence(Qt::CTRL | Qt::Key_E), [this] { exportSelection(); });

    undoAction = make(tr("&Undo"), QKeySequence::Undo, [this] { controller_.undo(); });
    redoAction = make(tr("&Redo"), {}, [this] { controller_.redo(); });
    redoAction->setShortcuts(
        {QKeySequence(Qt::CTRL | Qt::Key_Y), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z)});
    cutAction = make(tr("Cu&t"), QKeySequence::Cut, [this] { cutSelection(); });
    copyAction = make(tr("&Copy"), QKeySequence::Copy, [this] { copySelection(); });
    pasteAction = make(tr("&Paste"), QKeySequence::Paste, [this] { pasteClipboard(); });
    // Delete acts on the focused pane: clears bank slots, or takes presets out
    // of the Library list. Neither touches a file; both can be undone.
    clearAction = make(tr("C&lear Slots"), QKeySequence::Delete, [this] { deleteSelection(); });
    swapAction = make(tr("S&wap the Two Selected Slots"), {}, [this] { swapSelection(); });

    // Renaming writes a NEW KA1 with the new name (stage E2b); the preset, its
    // source file and the workspace are left as they are. The writer is
    // GoldenTested but not hardware-tested, so the action still stays off
    // until the user enables it.
    renameAction = make(tr("Re&name as New KA1..."), QKeySequence(Qt::Key_F2), [this] { renameSelection(); });
    enablePresetRenamingAction = make(tr("Enable E&xperimental Preset Renaming"), {}, [this] {
        // For this session only, like image writing (decision Q4).
        controller_.setPresetRenamingEnabled(enablePresetRenamingAction->isChecked());
    });
    enablePresetRenamingAction->setCheckable(true);
    enablePresetRenamingAction->setToolTip(
        tr("Renaming changes only the 8-character name and the checksum and writes a new KA1. It is checked "
           "on the reference corpus (GoldenTested) but not yet on a K5000, so it is off until switched on "
           "here."));

    addToBankAAction = make(tr("Add to Bank &A"), {}, [this] { addSelectionToBank(BankId::A); });
    addToBankDAction = make(tr("Add to Bank &D"), {}, [this] { addSelectionToBank(BankId::D); });
    addToBankEAction = make(tr("Add to Bank &E"), {}, [this] { addSelectionToBank(BankId::E); });
    addToBankFAction = make(tr("Add to Bank &F"), {}, [this] { addSelectionToBank(BankId::F); });
    me1Action = make(tr("ME-1 Memory Expansion Installed (Banks E/F)"), {},
                     [this] { setMe1Enabled(me1Action->isChecked()); });
    me1Action->setCheckable(true);

    // Writing banks and SysEx (stages E2c, E4): Experimental, so behind a
    // switch that every session starts with off (decision Q4).
    enableBankWritingAction = make(tr("Enable Experimental &Bank and SysEx Writing"), {}, [this] {
        controller_.setBankWritingEnabled(enableBankWritingAction->isChecked());
    });
    enableBankWritingAction->setCheckable(true);
    enableBankWritingAction->setToolTip(
        tr("Writes banks as KAA or SysEx and presets as SysEx. Checked against the reader and third-party "
           "captures, not yet loaded on a K5000. Keep backups of your banks."));
    saveBankKaaAction = make(tr("Save Bank as &KAA..."), {}, [this] {
        const BankId bank = focusedBank();
        const QString file =
            newFilePrompt(tr("Save Bank %1 as KAA (a new file)").arg(QLatin1Char(bankLetter(bank))),
                          QStringLiteral("BANK%1.KAA").arg(QLatin1Char(bankLetter(bank))),
                          tr("K5000 single bank (*.KAA)"), QStringLiteral("KAA"));
        if (!file.isEmpty()) {
            (void)controller_.saveBankAsKaa(bank, file);
        }
    });
    saveBankSyxAction = make(tr("Save Bank as &SysEx..."), {}, [this] {
        const BankId bank = focusedBank();
        const QString file =
            newFilePrompt(tr("Save Bank %1 as SysEx (a new file)").arg(QLatin1Char(bankLetter(bank))),
                          QStringLiteral("BANK%1.SYX").arg(QLatin1Char(bankLetter(bank))),
                          tr("SysEx (*.SYX)"), QStringLiteral("SYX"));
        if (!file.isEmpty()) {
            (void)controller_.saveBankAsSyx(bank, file);
        }
    });
    exportSlotSyxAction = make(tr("Export Slot as S&ysEx..."), {}, [this] {
        const BankPanel* panel = activeBankPanel();
        if (panel == nullptr || panel->view()->selectedSlots().size() != 1) {
            return;
        }
        const SlotRef slot = panel->view()->selectedSlots().front();
        const PresetPtr& preset = controller_.workspace().at(slot);
        if (!preset) {
            return;
        }
        const QString file = newFilePrompt(
            tr("Export %1 as SysEx (a new file)").arg(toQString(slot.label())),
            toQString(slot.label() + "_" + sanitizeFileName(preset->single.trimmedName()) + ".SYX"),
            tr("SysEx (*.SYX)"), QStringLiteral("SYX"));
        if (!file.isEmpty()) {
            (void)controller_.exportSlotAsSyx(slot, file);
        }
    });
    sysexChannelAction = make(tr("SysEx &Unit Channel..."), {}, [this] {
        if (const auto channel = channelPrompt(controller_.sysexChannel() + 1)) {
            controller_.setSysexChannel(static_cast<std::uint8_t>(*channel - 1));
            updateActions();
        }
    });
    imageFromWorkspaceAction = make(tr("New Image from &Workspace Banks"), {}, [this] {
        if (maybeSaveImage() && controller_.newImageFromWorkspace()) {
            showDestination(Destination::DiskImages);
        }
    });
    imageFromWorkspaceAction->setToolTip(
        tr("Builds one KAA per non-empty workspace bank (BANKA.KAA ...) into a new image in memory. Needs "
           "experimental bank writing; saving the image needs experimental image writing."));
    openMultisAction =
        make(tr("Open &Multis (KCA, KC1, SysEx)..."), {}, [this] { openMultiFiles(multiFilesPrompt()); });
    closeMultisAction = make(tr("Close Multis"), {}, [this] { controller_.closeMultiFiles(); });
    me1Action->setToolTip(tr("Shows banks E and F. Only a K5000 with the ME-1 expansion has them; this "
                             "application cannot detect it."));
    sortBankAction = make(tr("&Sort Slots by Name..."), {}, [this] { sortFocusedBank(); });
    compactBankAction = make(tr("Close &Gaps"), {}, [this] { controller_.compactBank(focusedBank()); });

    openImageAction = make(tr("Open &Disk Image..."), {}, [this] {
        const QString path = QFileDialog::getOpenFileName(
            this, tr("Open Disk Image"), {},
            tr("1.44 MB floppy images (*.img *.IMG *.ima *.IMA);;All files (*)"));
        if (!path.isEmpty() && maybeSaveImage() && controller_.openDiskImage(path)) {
            showDestination(Destination::DiskImages);
        }
    });
    closeImageAction = make(tr("Close Disk Image"), {}, [this] {
        if (maybeSaveImage()) {
            controller_.closeDiskImage();
        }
    });
    newImageAction = make(tr("&New Disk Image"), {}, [this] {
        if (maybeSaveImage()) {
            controller_.newDiskImage();
            showDestination(Destination::DiskImages);
        }
    });
    addToImageAction =
        make(tr("Add &Files to Image..."), {}, [this] { addFilesToImage(addToImagePrompt()); });
    replaceInImageAction = make(tr("&Replace Selected File..."), {}, [this] {
        const auto indexes = diskPanel_->selectedIndexes();
        if (indexes.size() == 1) {
            const QString path = replaceInImagePrompt();
            if (!path.isEmpty()) {
                controller_.replaceImageFile(indexes.front(), path);
            }
        }
    });
    renameInImageAction = make(tr("Re&name Selected File..."), {}, [this] {
        const auto indexes = diskPanel_->selectedIndexes();
        const library::OpenedImage* opened = controller_.diskImage();
        if (indexes.size() == 1 && opened != nullptr) {
            const QString current = toQString(opened->image.files[indexes.front()].name);
            const QString name = imageNamePrompt(current, tr("New 8.3 name for %1").arg(current));
            if (!name.isEmpty()) {
                controller_.renameImageFile(indexes.front(), name);
            }
        }
    });
    removeFromImageAction = make(tr("Re&move Selected Files"), {}, [this] {
        const auto indexes = diskPanel_->selectedIndexes();
        if (!indexes.empty()) {
            controller_.removeImageFiles(indexes);
        }
    });
    enableImageWritingAction = make(tr("Enable &Experimental Image Writing"), {}, [this] {
        // For this session only: every start begins with writing off, so the
        // choice is made again knowingly (decision Q4).
        controller_.setImageWritingEnabled(enableImageWritingAction->isChecked());
    });
    enableImageWritingAction->setCheckable(true);
    enableImageWritingAction->setToolTip(
        tr("Writing 1.44 MB images is checked against independent FAT tools but has not yet been tested on a "
           "Gotek with a K5000. Keep the original disk images as backups."));
    saveImageAsAction = make(tr("&Save Image As..."), {}, [this] {
        const QString path = saveImageAsPrompt();
        if (!path.isEmpty()) {
            const library::ExportResult saved = controller_.saveDiskImageAs(path);
            if (!saved.ok()) {
                extractionReport(tr("The image was not saved: %1.").arg(toQString(saved.message)), {});
            }
        }
    });
    extractSelectedAction = make(tr("E&xtract Selected Files..."), {}, [this] {
        const QString directory = extractDirectoryPrompt();
        if (!directory.isEmpty()) {
            extractImageFilesTo(directory, false);
        }
    });
    extractAllAction = make(tr("Extract &All Files..."), {}, [this] {
        const QString directory = extractDirectoryPrompt();
        if (!directory.isEmpty()) {
            extractImageFilesTo(directory, true);
        }
    });
    // Deep Extract: the image's K5000 singles and banks are copied out as
    // files first and then imported from there, so every Library entry - and
    // every project reference to it - points at a real file, not into an image.
    deepExtractAction = make(tr("Extract All into the &Library..."), {}, [this] {
        const QString directory = extractDirectoryPrompt();
        if (directory.isEmpty()) {
            return;
        }
        QStringList importable;
        for (const library::ExportResult& result : extractImageFilesTo(directory, true)) {
            const QString suffix = toQString(result.target.extension()).toLower();
            if (result.ok() && (suffix == QStringLiteral(".ka1") || suffix == QStringLiteral(".kaa"))) {
                importable << toQString(result.target);
            }
        }
        if (importable.isEmpty()) {
            statusBar()->showMessage(tr("No K5000 single or bank was extracted, so nothing was imported."));
            return;
        }
        controller_.startImport(importable);
    });
    deepExtractAction->setToolTip(tr("Copies every file out of the image into a folder and imports the K5000 "
                                     "singles and banks from there."));

    backAction = make(tr("&Back"), QKeySequence(Qt::ALT | Qt::Key_Left), [this] { goBack(); });
    forwardAction = make(tr("&Forward"), QKeySequence(Qt::ALT | Qt::Key_Right), [this] { goForward(); });

    findAction = make(tr("&Find in Library"), QKeySequence::Find, [this] {
        library_->searchField()->setFocus(Qt::ShortcutFocusReason);
        library_->searchField()->selectAll();
    });
}

void MainWindow::createMenus() {
    QMenu* file = menuBar()->addMenu(tr("&File"));
    file->addAction(newProjectAction);
    file->addAction(openProjectAction);
    recentMenu = file->addMenu(tr("Open &Recent"));
    file->addAction(saveProjectAction);
    file->addAction(saveProjectAsAction);
    file->addSeparator();
    file->addAction(importFilesAction);
    file->addAction(importFolderAction);
    file->addAction(importReportAction);
    file->addSeparator();
    file->addAction(openMultisAction);
    file->addAction(closeMultisAction);
    file->addSeparator();
    file->addAction(exportAction);
    file->addSeparator();
    QAction* quit = file->addAction(tr("E&xit"));
    quit->setShortcut(QKeySequence::Quit);
    connect(quit, &QAction::triggered, this, &QWidget::close);

    QMenu* edit = menuBar()->addMenu(tr("&Edit"));
    edit->addAction(undoAction);
    edit->addAction(redoAction);
    edit->addSeparator();
    edit->addAction(cutAction);
    edit->addAction(copyAction);
    edit->addAction(pasteAction);
    edit->addAction(clearAction);
    edit->addAction(swapAction);
    edit->addAction(renameAction);
    edit->addAction(enablePresetRenamingAction);
    edit->addSeparator();
    edit->addAction(findAction);
    edit->setToolTipsVisible(true);

    QMenu* disk = menuBar()->addMenu(tr("&Disk"));
    disk->addAction(newImageAction);
    disk->addAction(imageFromWorkspaceAction);
    disk->addAction(openImageAction);
    disk->addAction(saveImageAsAction);
    disk->addAction(closeImageAction);
    disk->addSeparator();
    disk->addAction(enableImageWritingAction);
    disk->setToolTipsVisible(true);
    disk->addSeparator();
    disk->addAction(addToImageAction);
    disk->addAction(replaceInImageAction);
    disk->addAction(renameInImageAction);
    disk->addAction(removeFromImageAction);
    disk->addSeparator();
    disk->addAction(extractSelectedAction);
    disk->addAction(extractAllAction);
    disk->addAction(deepExtractAction);

    QMenu* bank = menuBar()->addMenu(tr("&Bank"));
    bank->addAction(addToBankAAction);
    bank->addAction(addToBankDAction);
    bank->addAction(addToBankEAction);
    bank->addAction(addToBankFAction);
    bank->addSeparator();
    bank->addAction(me1Action);
    bank->addSeparator();
    bank->addAction(enableBankWritingAction);
    bank->addAction(saveBankKaaAction);
    bank->addAction(saveBankSyxAction);
    bank->addAction(exportSlotSyxAction);
    bank->addAction(sysexChannelAction);
    bank->setToolTipsVisible(true);
    bank->addSeparator();
    bank->addAction(sortBankAction);
    bank->addAction(compactBankAction);

    QMenu* view = menuBar()->addMenu(tr("&View"));
    auto* densityGroup = new QActionGroup(this);
    const QStringList densityNames{tr("&Compact Cards"), tr("&Normal Cards"), tr("&Detailed Cards")};
    for (int i = 0; i < densityNames.size(); ++i) {
        QAction* action = view->addAction(densityNames[i]);
        action->setCheckable(true);
        action->setChecked(i == static_cast<int>(density_));
        action->setData(i);
        densityGroup->addAction(action);
        connect(action, &QAction::triggered, this, [this, i] { setDensity(static_cast<Density>(i)); });
    }
    view->addSeparator();
    auto* layoutGroup = new QActionGroup(this);
    const QStringList layoutNames{tr("Bank Layout: &Automatic"), tr("Bank Layout: A and D &Side by Side"),
                                  tr("Bank Layout: &One Bank")};
    for (int i = 0; i < layoutNames.size(); ++i) {
        QAction* action = view->addAction(layoutNames[i]);
        action->setCheckable(true);
        action->setChecked(i == 0);
        layoutGroup->addAction(action);
        connect(action, &QAction::triggered, this, [this, i] { setBankLayout(static_cast<BankLayout>(i)); });
    }
    densityGroup->setObjectName(QStringLiteral("densityGroup"));
    layoutGroup->setObjectName(QStringLiteral("layoutGroup"));
    for (int i = 0; i < layoutGroup->actions().size(); ++i) {
        layoutGroup->actions()[i]->setData(i);
    }
    view->addSeparator();
    view->addAction(backAction);
    view->addAction(forwardAction);

    QMenu* help = menuBar()->addMenu(tr("&Help"));
    QAction* support = help->addAction(tr("&Format Support..."));
    connect(support, &QAction::triggered, this, [this] { showFormatSupport(); });
}

void MainWindow::connectViews() {
    connect(&controller_, &AppController::statusMessage, this, [this](const QString& text, bool warning) {
        statusBar()->showMessage(warning ? tr("\u26a0 %1").arg(text) : text);
    });
    connect(&controller_, &AppController::undoStateChanged, this, &MainWindow::updateActions);
    connect(&controller_, &AppController::clipboardChanged, this, &MainWindow::updateActions);
    connect(&controller_, &AppController::workspaceChanged, this, [this] {
        // An Undo can put presets back into E or F after the ME-1 banks were
        // hidden; they must never sit there unseen.
        if (!me1_ && (controller_.workspace().occupiedCount(BankId::E) > 0 ||
                      controller_.workspace().occupiedCount(BankId::F) > 0)) {
            setMe1Enabled(true);
        }
        updateActions();
        updateInspector();
    });

    connect(&controller_, &AppController::importStarted, this, [this] {
        progress_->setRange(0, 0);
        progress_->show();
        cancelImport_->show();
        updateActions();
    });
    connect(&controller_, &AppController::importProgress, this,
            [this](int done, int total, const QString& file) {
                if (total == 0) {
                    // Still scanning folders: the file count is not known yet.
                    progress_->setRange(0, 0);
                    statusBar()->showMessage(tr("Scanning folders..."));
                    return;
                }
                progress_->setRange(0, total);
                progress_->setValue(done);
                if (!file.isEmpty()) {
                    statusBar()->showMessage(tr("Reading %1 (%2 of %3)").arg(file).arg(done + 1).arg(total));
                }
            });
    connect(&controller_, &AppController::importFinished, this, [this](const ImportSummary& summary) {
        lastSummary_ = summary;
        progress_->hide();
        cancelImport_->hide();
        updateActions();
    });

    connect(library_->view(), &LibraryView::pathsDropped, &controller_, &AppController::startImport);

    std::vector<QAbstractItemView*> views{library_->view()};
    for (BankPanel* panel : banks_) {
        views.push_back(panel->view());
    }
    for (QAbstractItemView* view : views) {
        view->installEventFilter(this);
        connect(view->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
            updateActions();
            updateInspector();
        });
        connect(view->selectionModel(), &QItemSelectionModel::currentChanged, this,
                [this] { updateInspector(); });
        connect(view, &QWidget::customContextMenuRequested, this,
                [this, view](const QPoint& position) { showContextMenu(view, position); });
    }
    for (BankPanel* panel : banks_) {
        connect(panel->view(), &BankView::densityStepRequested, this, [this](int step) {
            const int next = std::clamp(static_cast<int>(density_) + step, 0, 2);
            setDensity(static_cast<Density>(next));
        });
    }
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::FocusIn) {
        if (watched == library_->view()) {
            setActivePane(Pane::Library);
        } else {
            for (BankPanel* panel : banks_) {
                if (watched == panel->view()) {
                    activeBank_ = panel->bank();
                    activePane_ = Pane::Library; // force the refresh below
                    setActivePane(Pane::Bank);
                }
            }
        }
    } else if (event->type() == QEvent::DragEnter &&
               std::find(switches_.begin(), switches_.end(), watched) != switches_.end()) {
        const auto index = static_cast<std::size_t>(std::find(switches_.begin(), switches_.end(), watched) -
                                                    switches_.begin());
        showBank(kAllBanks[index]);
        event->ignore();
        return true;
    } else if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
        // Esc drops a pending cut and the selection; it changes no slot.
        controller_.clearClipboard();
        if (auto* view = qobject_cast<QAbstractItemView*>(watched)) {
            view->clearSelection();
        }
        return true;
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::resizeEvent(QResizeEvent* event) {
    QMainWindow::resizeEvent(event);
    updateBankLayout();
}

void MainWindow::setBankLayout(BankLayout layout) {
    bankLayout_ = layout;
    if (const auto* group = findChild<QActionGroup*>(QStringLiteral("layoutGroup"))) {
        for (QAction* action : group->actions()) {
            action->setChecked(action->data().toInt() == static_cast<int>(layout));
        }
    }
    updateBankLayout();
}

void MainWindow::setDensity(Density density) {
    density_ = density;
    for (BankPanel* panel : banks_) {
        panel->view()->setDensity(density);
    }
    if (const auto* group = findChild<QActionGroup*>(QStringLiteral("densityGroup"))) {
        for (QAction* action : group->actions()) {
            action->setChecked(action->data().toInt() == static_cast<int>(density));
        }
    }
    updateBankLayout();
}

void MainWindow::updateBankLayout() {
    // docs/UI_SPEC.md: dual-bank from 1920 px at Compact or Normal density,
    // otherwise one bank with an A/D switch. The user can override either way.
    bool dual = false;
    switch (bankLayout_) {
    case BankLayout::Automatic:
        dual = width() >= kDualBankMinimumWidth && density_ != Density::Detailed;
        break;
    case BankLayout::Dual:
        dual = true;
        break;
    case BankLayout::Single:
        dual = false;
        break;
    }
    dualShown_ = dual;
    if (settingsPanel_ != nullptr) {
        settingsPanel_->showValues(static_cast<int>(density_), static_cast<int>(bankLayout_),
                                   controller_.sysexChannel() + 1);
    }
    // The switch is needed in the single layout, and with an ME-1 also in the
    // dual one, which shows a pair: A with D, or E with F.
    bankSwitch_->setVisible(!dual || me1_);
    const bool upperPair = needsMe1(shownBank_);
    for (const BankId bank : kAllBanks) {
        const bool available = me1_ || !needsMe1(bank);
        const bool shown = available && (dual ? needsMe1(bank) == upperPair : bank == shownBank_);
        banks_[static_cast<std::size_t>(bank)]->setVisible(shown);
        switches_[static_cast<std::size_t>(bank)]->setVisible(available);
    }
}

void MainWindow::showBank(BankId bank) {
    if (needsMe1(bank) && !me1_) {
        bank = BankId::A;
    }
    shownBank_ = bank;
    for (const BankId b : kAllBanks) {
        switches_[static_cast<std::size_t>(b)]->setChecked(b == bank);
    }
    updateBankLayout();
    updateActions();
}

void MainWindow::setMe1Enabled(bool enabled) {
    if (!enabled) {
        // Hiding E and F would hide presets placed there; they stay until the
        // banks are emptied.
        for (const BankId bank : {BankId::E, BankId::F}) {
            if (controller_.workspace().occupiedCount(bank) > 0) {
                enabled = true;
                statusBar()->showMessage(
                    tr("Banks E and F stay visible while they hold presets. Clear them first."));
            }
        }
    }
    me1_ = enabled;
    me1Action->setChecked(enabled);
    if (!enabled && activePane_ == Pane::Bank && needsMe1(activeBank_)) {
        setActivePane(Pane::Library);
    }
    showBank(needsMe1(shownBank_) && !enabled ? BankId::A : shownBank_);
}

void MainWindow::setActivePane(Pane pane) {
    if (activePane_ != pane) {
        activePane_ = pane;
        updateActions();
        updateInspector();
    }
}

BankPanel* MainWindow::activeBankPanel() const {
    return activePane_ == Pane::Bank ? banks_[static_cast<std::size_t>(activeBank_)] : nullptr;
}

BankId MainWindow::focusedBank() const {
    if (const BankPanel* panel = activeBankPanel()) {
        return panel->bank();
    }
    return shownBank_;
}

void MainWindow::updateActions() {
    const CommandStack& stack = controller_.undoStack();
    undoAction->setEnabled(stack.canUndo());
    undoAction->setText(stack.canUndo() ? tr("&Undo %1").arg(toQString(stack.undoText())) : tr("&Undo"));
    redoAction->setEnabled(stack.canRedo());
    redoAction->setText(stack.canRedo() ? tr("&Redo %1").arg(toQString(stack.redoText())) : tr("&Redo"));

    const BankPanel* panel = activeBankPanel();
    const Workspace& workspace = controller_.workspace();
    int occupiedSelected = 0;
    int selectedSlots = 0;
    if (panel != nullptr) {
        const auto slots = panel->view()->selectedSlots();
        selectedSlots = static_cast<int>(slots.size());
        for (const SlotRef& ref : slots) {
            occupiedSelected += workspace.occupied(ref) ? 1 : 0;
        }
    }
    const auto libraryPresets =
        activePane_ == Pane::Library ? library_->selectedPresets() : std::vector<PresetPtr>{};
    const bool usableInLibrary = std::any_of(libraryPresets.begin(), libraryPresets.end(),
                                             [](const PresetPtr& p) { return p->usable(); });

    cutAction->setEnabled(occupiedSelected > 0);
    copyAction->setEnabled(occupiedSelected > 0 || usableInLibrary);
    pasteAction->setEnabled(panel != nullptr && controller_.canPaste() &&
                            panel->view()->targetSlot().has_value());
    if (activePane_ == Pane::Library) {
        clearAction->setText(tr("Remove from &Library"));
        clearAction->setEnabled(!libraryPresets.empty());
    } else {
        clearAction->setText(tr("C&lear Slots"));
        clearAction->setEnabled(occupiedSelected > 0);
    }
    swapAction->setEnabled(panel != nullptr && selectedSlots == 2);
    exportAction->setEnabled(occupiedSelected > 0 || usableInLibrary);
    const bool renamingOn = controller_.presetRenamingEnabled();
    const PresetPtr renameCandidate = singleSelectedPreset();
    renameAction->setEnabled(renamingOn && AppController::renamable(renameCandidate));
    if (!renamingOn) {
        renameAction->setToolTip(
            tr("Renaming writes a modified KA1 and is off at the start of every session: "
               "turn it on with Edit \u2192 Enable Experimental Preset Renaming."));
    } else if (renameCandidate && !AppController::renamable(renameCandidate)) {
        renameAction->setToolTip(
            tr("Only a preset that reads as Valid can be renamed; a damaged one is never "
               "re-checksummed."));
    } else {
        renameAction->setToolTip(tr("Write a copy with a new name to a new KA1 file and add it to the "
                                    "library. The original is not changed."));
    }
    enablePresetRenamingAction->setChecked(renamingOn);
    addToBankAAction->setEnabled(usableInLibrary);
    addToBankDAction->setEnabled(usableInLibrary);
    addToBankEAction->setEnabled(usableInLibrary && me1_);
    addToBankFAction->setEnabled(usableInLibrary && me1_);
    addToBankEAction->setVisible(me1_);
    addToBankFAction->setVisible(me1_);

    const BankId bank = focusedBank();
    const QChar letter = QLatin1Char(bankLetter(bank));
    sortBankAction->setText(tr("&Sort Bank %1 Slots by Name...").arg(letter));
    sortBankAction->setEnabled(workspace.occupiedCount(bank) >= 2);
    compactBankAction->setText(tr("Close &Gaps in Bank %1").arg(letter));
    compactBankAction->setEnabled(workspace.occupiedCount(bank) >= 1);

    const bool imageOpen = controller_.diskImage() != nullptr;
    closeImageAction->setEnabled(imageOpen);
    extractAllAction->setEnabled(imageOpen);
    deepExtractAction->setEnabled(imageOpen && !controller_.importRunning());

    const bool bankWriting = controller_.bankWritingEnabled();
    const BankId writeBank = focusedBank();
    enableBankWritingAction->setChecked(bankWriting);
    saveBankKaaAction->setText(tr("Save Bank %1 as &KAA...").arg(QLatin1Char(bankLetter(writeBank))));
    saveBankSyxAction->setText(tr("Save Bank %1 as &SysEx...").arg(QLatin1Char(bankLetter(writeBank))));
    saveBankKaaAction->setEnabled(bankWriting && workspace.occupiedCount(writeBank) > 0);
    saveBankSyxAction->setEnabled(bankWriting && workspace.occupiedCount(writeBank) > 0);
    exportSlotSyxAction->setEnabled(bankWriting && occupiedSelected == 1 && selectedSlots == 1);
    sysexChannelAction->setText(tr("SysEx &Unit Channel (%1)...").arg(controller_.sysexChannel() + 1));
    bool anyOccupied = false;
    for (const BankId b : kAllBanks) {
        anyOccupied = anyOccupied || workspace.occupiedCount(b) > 0;
    }
    imageFromWorkspaceAction->setEnabled(bankWriting && anyOccupied);
    closeMultisAction->setEnabled(!controller_.multiFiles().empty());
    extractSelectedAction->setEnabled(imageOpen && destination_ == Destination::DiskImages &&
                                      !diskPanel_->selectedFiles().empty());
    const bool editable = imageOpen && controller_.imageEditable();
    const std::size_t selectedInImage =
        destination_ == Destination::DiskImages ? diskPanel_->selectedIndexes().size() : 0;
    addToImageAction->setEnabled(editable);
    replaceInImageAction->setEnabled(editable && selectedInImage == 1);
    renameInImageAction->setEnabled(editable && selectedInImage == 1);
    removeFromImageAction->setEnabled(editable && selectedInImage >= 1);
    saveImageAsAction->setEnabled(editable && controller_.imageWritingEnabled());
    enableImageWritingAction->setChecked(controller_.imageWritingEnabled());

    backAction->setEnabled(historyAt_ > 0);
    forwardAction->setEnabled(historyAt_ + 1 < history_.size());
    settingsPanel_->showValues(static_cast<int>(density_), static_cast<int>(bankLayout_),
                               controller_.sysexChannel() + 1);

    const bool importing = controller_.importRunning();
    importFilesAction->setEnabled(!importing);
    importFolderAction->setEnabled(!importing);
    importReportAction->setEnabled(!controller_.lastImportReport().empty());
}

void MainWindow::updateInspector() {
    if (const BankPanel* panel = activeBankPanel()) {
        const QModelIndex current = panel->view()->currentIndex();
        if (!current.isValid()) {
            inspector_->clear();
            return;
        }
        const SlotRef ref = panel->model()->slotRef(current.row());
        if (const PresetPtr preset = controller_.workspace().at(ref)) {
            inspector_->showPreset(preset, ref);
        } else {
            inspector_->showEmptySlot(ref);
        }
        return;
    }
    if (const PresetPtr preset = library_->currentPreset()) {
        inspector_->showPreset(preset, std::nullopt);
    } else {
        inspector_->clear();
    }
}

void MainWindow::showContextMenu(QWidget* view, const QPoint& position) {
    view->setFocus(Qt::MouseFocusReason);
    QMenu menu(this);
    menu.setToolTipsVisible(true);
    if (view == library_->view()) {
        menu.addAction(addToBankAAction);
        menu.addAction(addToBankDAction);
        if (me1_) {
            menu.addAction(addToBankEAction);
            menu.addAction(addToBankFAction);
        }
        menu.addSeparator();
        menu.addAction(copyAction);
        menu.addAction(exportAction);
        menu.addAction(renameAction);
        menu.addSeparator();
        menu.addAction(clearAction);
    } else {
        menu.addAction(cutAction);
        menu.addAction(copyAction);
        menu.addAction(pasteAction);
        menu.addAction(clearAction);
        menu.addAction(swapAction);
        menu.addAction(renameAction);
        menu.addSeparator();
        menu.addAction(exportAction);
        menu.addSeparator();
        menu.addAction(sortBankAction);
        menu.addAction(compactBankAction);
    }
    menu.exec(view->mapToGlobal(position));
}

void MainWindow::importFiles() {
    const QStringList files = QFileDialog::getOpenFileNames(
        this, tr("Import K5000 Singles"), {},
        tr("K5000 singles (*.ka1 *.KA1 *.kaa *.KAA *.syx *.SYX);;All files (*)"));
    if (!files.isEmpty()) {
        controller_.startImport(files);
    }
}

void MainWindow::importFolder() {
    const QString folder =
        QFileDialog::getExistingDirectory(this, tr("Import Folder (including subfolders)"));
    if (!folder.isEmpty()) {
        controller_.startImport({folder});
    }
}

void MainWindow::showImportReport() {
    ImportReportDialog dialog(controller_.lastImportReport(), lastSummary_, this);
    dialog.exec();
}

PresetPtr MainWindow::singleSelectedPreset(std::optional<SlotRef>* slot) const {
    if (const BankPanel* panel = activeBankPanel()) {
        const auto refs = panel->view()->selectedSlots();
        if (refs.size() != 1) {
            return nullptr;
        }
        if (slot != nullptr) {
            *slot = refs.front();
        }
        return controller_.workspace().at(refs.front());
    }
    if (activePane_ != Pane::Library) {
        return nullptr;
    }
    const auto presets = library_->selectedPresets();
    return presets.size() == 1 ? presets.front() : nullptr;
}

void MainWindow::renameSelection() {
    std::optional<SlotRef> slot;
    const PresetPtr preset = singleSelectedPreset(&slot);
    if (!controller_.presetRenamingEnabled() || !AppController::renamable(preset)) {
        return;
    }
    const QString current = toQString(preset->single.trimmedName());
    QString prompt = tr("New name for \"%1\" (up to 8 characters, plain ASCII). A new KA1 file is written; "
                        "the original stays as it is.")
                         .arg(current);
    const auto& raw = preset->single.rawName;
    QString name = current;
    if (std::any_of(raw.begin(), raw.end(), [](std::uint8_t b) { return b < 0x20 || b > 0x7E; })) {
        prompt += tr("\n\nThe current name holds a K5000 display character shown here as \"?\". It cannot be "
                     "written back; the new name replaces it.");
        // Not pre-filled: accepting it would store a literal "?" in its place.
        name.clear();
    }
    for (;;) {
        const std::optional<QString> answer = presetNamePrompt(name, prompt);
        if (!answer) {
            return;
        }
        name = *answer;
        std::string why;
        if (ka1::encodeName(name.toStdString(), &why)) {
            break;
        }
        prompt = tr("That name cannot be stored: %1.\n\nNew name for \"%2\":").arg(toQString(why), current);
    }

    Preset renamed;
    renamed.single.name = name.toStdString();
    const QString file = renamedCopyPrompt(toQString(suggestedFileName(renamed, slot)));
    if (file.isEmpty()) {
        return;
    }
    (void)controller_.exportRenamedCopy(preset, name, file);
}

void MainWindow::exportSelection() {
    std::vector<ExportItem> items;
    if (const BankPanel* panel = activeBankPanel()) {
        for (const SlotRef& ref : panel->view()->selectedSlots()) {
            if (const PresetPtr preset = controller_.workspace().at(ref)) {
                items.push_back({preset, suggestedFileName(*preset, ref)});
            }
        }
    } else {
        for (const PresetPtr& preset : library_->selectedPresets()) {
            if (preset->usable()) {
                items.push_back({preset, suggestedFileName(*preset)});
            }
        }
    }
    if (items.empty()) {
        return;
    }

    const QString note =
        tr("The preset is written exactly as it was imported, byte for byte. Existing files are "
           "never overwritten.");
    if (items.size() == 1) {
        // No overwrite prompt from the dialog: an existing file is refused by
        // the exporter, and offering to replace it would be a false promise.
        const QString file = QFileDialog::getSaveFileName(
            this, tr("Export as KA1"), toQString(items.front().fileName), tr("K5000 single (*.KA1)"), nullptr,
            QFileDialog::DontConfirmOverwrite);
        if (file.isEmpty()) {
            return;
        }
        const ExportResult result = controller_.exportToFile(items.front().preset, file);
        if (!result.ok()) {
            QMessageBox::warning(this, tr("Export as KA1"),
                                 tr("%1 was not exported:\n%2\n\n%3")
                                     .arg(toQString(result.target), toQString(result.message), note));
        }
        return;
    }

    const QString directory =
        QFileDialog::getExistingDirectory(this, tr("Export %1 presets as KA1 into...").arg(items.size()));
    if (directory.isEmpty()) {
        return;
    }
    const auto results = controller_.exportToDirectory(items, directory);
    QStringList refused;
    for (const ExportResult& result : results) {
        if (!result.ok()) {
            refused << tr("%1: %2").arg(toQString(result.target.filename()), toQString(result.message));
        }
    }
    if (!refused.isEmpty()) {
        QMessageBox box(QMessageBox::Warning, tr("Export as KA1"),
                        tr("%1 of %2 presets were exported. %3 were not.\n\n%4")
                            .arg(results.size() - static_cast<std::size_t>(refused.size()))
                            .arg(results.size())
                            .arg(refused.size())
                            .arg(note),
                        QMessageBox::Ok, this);
        box.setDetailedText(refused.join(QLatin1Char('\n')));
        box.exec();
    }
}

void MainWindow::addSelectionToBank(BankId bank) {
    if (controller_.addToBank(library_->selectedPresets(), bank) && !dualShown_) {
        showBank(bank);
    }
}

void MainWindow::cutSelection() {
    if (const BankPanel* panel = activeBankPanel()) {
        controller_.cutSlots(panel->view()->selectedSlots());
    }
}

void MainWindow::copySelection() {
    if (const BankPanel* panel = activeBankPanel()) {
        controller_.copySlots(panel->view()->selectedSlots());
        return;
    }
    std::vector<PresetPtr> usable;
    for (const PresetPtr& preset : library_->selectedPresets()) {
        if (preset->usable()) {
            usable.push_back(preset);
        }
    }
    controller_.copyPresets(usable);
}

void MainWindow::pasteClipboard() {
    if (const BankPanel* panel = activeBankPanel()) {
        if (const auto target = panel->view()->targetSlot()) {
            controller_.paste(*target);
        }
    }
}

void MainWindow::showDestination(Destination destination) {
    if (destination != history_[historyAt_]) {
        // A new step: whatever lay ahead is dropped, as in a browser.
        history_.resize(historyAt_ + 1);
        history_.push_back(destination);
        ++historyAt_;
    }
    presentDestination(destination);
}

void MainWindow::presentDestination(Destination destination) {
    destination_ = destination;
    stack_->setCurrentIndex(static_cast<int>(destination));
    navTabs_[0]->setChecked(destination == Destination::Singles);
    navTabs_[1]->setChecked(destination == Destination::Multis);
    navTabs_[2]->setChecked(destination == Destination::DiskImages);
    navTabs_[3]->setChecked(destination == Destination::SysEx);
    navTabs_[4]->setChecked(destination == Destination::Settings);
    updateActions();
}

void MainWindow::goBack() {
    if (historyAt_ > 0) {
        presentDestination(history_[--historyAt_]);
    }
}

void MainWindow::goForward() {
    if (historyAt_ + 1 < history_.size()) {
        presentDestination(history_[++historyAt_]);
    }
}

void MainWindow::openMultiFiles(const QStringList& paths) {
    bool any = false;
    for (const QString& path : paths) {
        any = controller_.openMultiFile(path) || any;
    }
    if (any) {
        showDestination(Destination::Multis);
    }
}

void MainWindow::dropOnDiskPage(const QStringList& paths) {
    static const QStringList imageSuffixes{QStringLiteral("img"), QStringLiteral("ima")};
    if (paths.size() == 1 && imageSuffixes.contains(QFileInfo(paths.front()).suffix().toLower())) {
        // One image file is opened, like Disk > Open Disk Image. It could not
        // be added to an image anyway: it is as large as the whole disk.
        if (maybeSaveImage() && controller_.openDiskImage(paths.front())) {
            showDestination(Destination::DiskImages);
        }
        return;
    }
    if (controller_.imageEditable()) {
        addFilesToImage(paths);
    } else if (controller_.diskImage() == nullptr) {
        statusBar()->showMessage(tr("\u26a0 Open or create a disk image first."));
    } else {
        statusBar()->showMessage(
            tr("\u26a0 This image cannot be edited: %1.").arg(controller_.imageEditBlocker()));
    }
}

std::vector<library::ExportResult> MainWindow::extractImageFilesTo(const QString& directory, bool all) {
    const library::OpenedImage* opened = controller_.diskImage();
    if (opened == nullptr) {
        return {};
    }
    std::vector<const fat12::FileEntry*> files;
    if (all) {
        for (const fat12::FileEntry& file : opened->image.files) {
            if (!file.directory) {
                files.push_back(&file);
            }
        }
    } else {
        files = diskPanel_->selectedFiles();
    }
    auto results = controller_.extractFromImage(files, directory, true);
    QStringList refused;
    for (const library::ExportResult& result : results) {
        if (!result.ok()) {
            refused << tr("%1: %2").arg(toQString(result.target.filename()), toQString(result.message));
        }
    }
    if (!refused.isEmpty()) {
        extractionReport(tr("%1 of %2 files were extracted. %3 were not.")
                             .arg(results.size() - static_cast<std::size_t>(refused.size()))
                             .arg(results.size())
                             .arg(refused.size()),
                         refused);
    }
    return results;
}

bool MainWindow::maybeSaveImage() {
    if (!controller_.imageModified()) {
        return true;
    }
    switch (unsavedImagePrompt()) {
    case UnsavedChoice::Save: {
        if (!controller_.imageWritingEnabled()) {
            extractionReport(
                tr("Image writing is turned off (Disk \u2192 Enable Experimental Image Writing), so the "
                   "changes cannot be saved. Nothing was discarded."),
                {});
            return false;
        }
        const QString path = saveImageAsPrompt();
        return !path.isEmpty() && controller_.saveDiskImageAs(path).ok();
    }
    case UnsavedChoice::Discard:
        return true;
    case UnsavedChoice::Cancel:
        break;
    }
    return false;
}

int MainWindow::addFilesToImage(const QStringList& paths) {
    int added = 0;
    QStringList refused;
    for (const QString& path : paths) {
        const QString fileName = QFileInfo(path).fileName();
        QString name = fileName;
        std::string why;
        // A file whose own name is a valid 8.3 name keeps it (upper-cased).
        // Otherwise the user picks one - nothing is shortened silently.
        if (!fat12::makeShortName(name.toStdString(), why)) {
            name = imageNamePrompt(fileName,
                                   tr("\"%1\" is not a valid DOS 8.3 name (%2). Enter the name it should "
                                      "have on the disk:")
                                       .arg(fileName, toQString(why)));
            if (name.isEmpty()) {
                refused << tr("%1: skipped - no 8.3 name given").arg(fileName);
                continue;
            }
        }
        if (controller_.addFileToImage(path, name)) {
            ++added;
        } else {
            refused << tr("%1: %2").arg(fileName, controller_.lastImageEditError());
        }
    }
    // One message per file would overwrite the last in the status bar; with
    // anything refused, all of it is shown together.
    if (!refused.isEmpty()) {
        extractionReport(tr("%1 of %2 files were added to the image. %3 were not.")
                             .arg(added)
                             .arg(paths.size())
                             .arg(refused.size()),
                         refused);
    }
    return added;
}

void MainWindow::deleteSelection() {
    if (activePane_ == Pane::Library) {
        removeSelectionFromLibrary();
    } else {
        clearSelection();
    }
}

void MainWindow::removeSelectionFromLibrary() {
    controller_.removeFromLibrary(library_->selectedPresets());
}

library::ViewSettings MainWindow::viewSettings() const {
    static const char* const densities[] = {"compact", "normal", "detailed"};
    static const char* const layouts[] = {"automatic", "dual", "single"};
    return {{"density", densities[static_cast<int>(density_)]},
            {"bankLayout", layouts[static_cast<int>(bankLayout_)]},
            {"shownBank", std::string(1, bankLetter(shownBank_))},
            {"me1", me1_ ? "installed" : "absent"}};
}

void MainWindow::applyViewSettings(const library::ViewSettings& view) {
    // Unknown values are ignored: view settings never stop a project opening.
    const auto value = [&view](const char* key) {
        const auto it = view.find(key);
        return it == view.end() ? std::string() : it->second;
    };
    const std::string density = value("density");
    if (density == "compact") {
        setDensity(Density::Compact);
    } else if (density == "normal") {
        setDensity(Density::Normal);
    } else if (density == "detailed") {
        setDensity(Density::Detailed);
    }
    const std::string layout = value("bankLayout");
    if (layout == "automatic") {
        setBankLayout(BankLayout::Automatic);
    } else if (layout == "dual") {
        setBankLayout(BankLayout::Dual);
    } else if (layout == "single") {
        setBankLayout(BankLayout::Single);
    }
    // A project with presets in E or F turns the ME-1 banks on, whatever it
    // says: hiding placed presets would lose them from view.
    bool me1 = value("me1") == "installed";
    for (const BankId b : {BankId::E, BankId::F}) {
        me1 = me1 || controller_.workspace().occupiedCount(b) > 0;
    }
    setMe1Enabled(me1);
    const std::string bank = value("shownBank");
    if (bank.size() == 1) {
        if (const auto id = bankFromLetter(bank[0])) {
            showBank(*id);
        }
    }
}

void MainWindow::updateWindowTitle() {
    const QString path = controller_.projectPath();
    const QString name = path.isEmpty() ? tr("Untitled") : QFileInfo(path).fileName();
    setWindowTitle(tr("%1[*] - K5000 Librarian").arg(name));
    setWindowModified(controller_.isModified());
}

bool MainWindow::maybeSave() {
    if (!controller_.isModified()) {
        return true;
    }
    switch (unsavedChangesPrompt()) {
    case UnsavedChoice::Save:
        return saveProjectInteractive(false);
    case UnsavedChoice::Discard:
        return true;
    case UnsavedChoice::Cancel:
        break;
    }
    return false;
}

bool MainWindow::saveProjectTo(const QString& path) {
    QString target = path;
    if (QFileInfo(target).suffix().isEmpty()) {
        target += QString::fromLatin1(library::kProjectExtension);
    }
    if (!controller_.saveProject(target, viewSettings())) {
        return false;
    }
    rememberRecent(target);
    return true;
}

bool MainWindow::saveProjectInteractive(bool askForName) {
    if (!askForName && !controller_.projectPath().isEmpty()) {
        return saveProjectTo(controller_.projectPath());
    }
    const QString path = saveAsPrompt();
    if (path.isEmpty()) {
        return false;
    }
    const bool saved = saveProjectTo(path);
    if (!saved) {
        QMessageBox::warning(this, tr("Save Project"), statusBar()->currentMessage());
    }
    return saved;
}

bool MainWindow::newProject() {
    if (controller_.importRunning()) {
        statusBar()->showMessage(tr("\u26a0 Wait for the import to finish first."));
        return false;
    }
    if (!maybeSave()) {
        return false;
    }
    return controller_.newProject();
}

bool MainWindow::openProjectFile(const QString& path) {
    if (controller_.importRunning()) {
        openProblemsReport(tr("Wait for the import to finish before opening a project."), {});
        return false;
    }
    if (!maybeSave()) {
        return false;
    }
    library::LoadedProject loaded;
    if (!controller_.openProject(path, &loaded)) {
        openProblemsReport(tr("The project %1 was not opened: %2.")
                               .arg(QDir::toNativeSeparators(path), toQString(loaded.message)),
                           {});
        return false;
    }
    applyViewSettings(loaded.view);
    rememberRecent(path);
    if (!loaded.problems.empty()) {
        QStringList problems;
        for (const std::string& line : loaded.problems) {
            problems << toQString(line);
        }
        openProblemsReport(
            tr("%1 of %2 presets could not be found as they were saved: %3 missing, %4 changed. "
               "They are kept as placeholders in the Library and in their bank slots, and cannot "
               "be placed again or exported until the files are back.")
                .arg(loaded.missing + loaded.changed)
                .arg(loaded.present + loaded.missing + loaded.changed)
                .arg(loaded.missing)
                .arg(loaded.changed),
            problems);
    }
    return true;
}

void MainWindow::openProjectInteractive() {
    const QString path =
        QFileDialog::getOpenFileName(this, tr("Open Project"), {},
                                     tr("K5000 Librarian projects (*%1);;All files (*)")
                                         .arg(QString::fromLatin1(library::kProjectExtension)));
    if (!path.isEmpty()) {
        openProjectFile(path);
    }
}

QStringList MainWindow::recentProjects() const {
    return QSettings().value(QStringLiteral("recentProjects")).toStringList();
}

void MainWindow::rememberRecent(const QString& path) {
    const QString absolute = QFileInfo(path).absoluteFilePath();
    QStringList recent = recentProjects();
    recent.removeAll(absolute);
    recent.prepend(absolute);
    while (recent.size() > kMaxRecentProjects) {
        recent.removeLast();
    }
    QSettings().setValue(QStringLiteral("recentProjects"), recent);
    rebuildRecentMenu();
}

void MainWindow::rebuildRecentMenu() {
    recentMenu->clear();
    const QStringList recent = recentProjects();
    for (const QString& path : recent) {
        QAction* action = recentMenu->addAction(QDir::toNativeSeparators(path));
        connect(action, &QAction::triggered, this, [this, path] { openProjectFile(path); });
    }
    recentMenu->setEnabled(!recent.isEmpty());
}

void MainWindow::closeEvent(QCloseEvent* event) {
    // Ask first: if the user cancels, the running import must go on.
    if (!closingWhenIdle_ && (!maybeSave() || !maybeSaveImage())) {
        event->ignore();
        return;
    }
    if (controller_.importRunning()) {
        controller_.cancelImport();
    }
    if (device_.busy()) {
        // A dump the port has taken cannot be stopped and may run for a minute.
        // The window stays usable and closes when the exchange has ended,
        // instead of freezing until then.
        device_.cancel();
        if (!closingWhenIdle_) {
            closingWhenIdle_ = true;
            connect(&device_, &DeviceController::finished, this, [this] { close(); }, Qt::QueuedConnection);
        }
        statusBar()->showMessage(tr("Closing when the exchange with the instrument has ended..."));
        event->ignore();
        return;
    }
    event->accept();
}

void MainWindow::clearSelection() {
    // Removes presets from the workspace only. The Library entry and the
    // source file are untouched, and the step can be undone.
    if (const BankPanel* panel = activeBankPanel()) {
        controller_.clearSlots(panel->view()->selectedSlots());
    }
}

void MainWindow::swapSelection() {
    if (const BankPanel* panel = activeBankPanel()) {
        const auto slots = panel->view()->selectedSlots();
        if (slots.size() == 2) {
            controller_.swapSlots(slots[0], slots[1]);
        }
    }
}

void MainWindow::sortFocusedBank() {
    const BankId bank = focusedBank();
    // Unlike sorting the Library list, this renumbers presets. Say so first.
    const auto answer = QMessageBox::question(
        this, tr("Sort Slots by Name"),
        tr("This changes slot numbers: the presets in Bank %1 are reassigned, in name order, to the slots "
           "that "
           "are occupied now.\n\nIt is not the same as sorting the Library list, which changes no slot. "
           "The step can be undone.")
            .arg(QLatin1Char(bankLetter(bank))),
        QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Cancel);
    if (answer == QMessageBox::Ok) {
        controller_.sortBankByName(bank);
    }
}

void MainWindow::showFormatSupport() {
    // Generated from the format descriptors, the same source `k5000cli
    // formats` prints (decision Q4). Nothing here is hand-written status.
    QString text =
        tr("<p>Verification levels per format. Write paths below <b>GoldenTested</b> are off unless you turn "
           "them on for the session.</p>"
           "<table cellpadding='4'><tr><th align='left'>Format</th><th align='left'>Reading</th>"
           "<th align='left'>Writing</th><th align='left'>Conversion</th></tr>");
    for (const FormatSupport* support :
         {&ka1::support(), &kaa::support(), &sysex::support(), &kc1::support(), &fat12::support()}) {
        text += QStringLiteral("<tr><td>%1</td><td>%2</td><td>%3</td><td>%4</td></tr>")
                    .arg(toQString(support->format), toQString(k5000::toString(support->parsing)),
                         toQString(k5000::toString(support->writing)),
                         toQString(k5000::toString(support->conversion)));
    }
    text +=
        tr("</table><p>Exporting a KA1 is a byte-exact copy of the imported payload. Renaming (Edit menu) "
           "writes a new KA1 in which only the name and the checksum differ; a damaged preset is never "
           "renamed, repaired or re-checksummed. It is GoldenTested and still needs its switch in the Edit "
           "menu.</p><p>No MIDI port is opened by this version. Nothing has been verified on a real K5000 "
           "yet.</p>");
    QMessageBox::information(this, tr("Format Support"), text);
}

} // namespace k5000::gui
