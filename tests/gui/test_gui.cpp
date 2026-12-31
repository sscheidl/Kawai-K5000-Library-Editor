// GUI tests on the offscreen platform. They drive the same QActions, models
// and drop handler that the mouse and keyboard reach, and assert on the
// workspace underneath - not on pixels.

#include "Fixtures.h"
#include "ImageFixtures.h"
#include "MainWindow.h"
#include "TempDir.h"
#include "Theme.h"
#include "k5000/device/MidiPort.h"
#include "k5000/fat12/Writer.h"
#include "k5000/ka1/Layout.h"
#include "k5000/kaa/Bank.h"
#include "k5000/kc1/Multi.h"
#include "k5000/sysex/K5000.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDataStream>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStatusBar>
#include <QTableWidget>
#include <atomic>

#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <QWheelEvent>
#include <optional>

#include <map>
#include <mutex>
using namespace k5000;
using namespace k5000::gui;
using namespace k5000::library;
using k5000::test::makeBank;
using k5000::test::makeSingle;
using k5000::test::TempDir;

namespace {

QString qpath(const std::filesystem::path& path) {
    return QString::fromStdU16String(path.u16string());
}

/// A small, mixed library: one bank with three slots, three loose singles (one
/// additive), one with a wrong checksum and one with trailing bytes.
struct Corpus {
    TempDir dir;
    std::vector<std::uint8_t> padPayload;

    Corpus() {
        const auto bank = makeBank({{0, makeSingle("Organ", {{false}}), 0, {}},
                                    {41, makeSingle("Bass", {{true}, {false}}), 0, {}},
                                    {127, makeSingle("Zither", {{false}}), 0, {}}});
        dir.write("BANK.KAA", bank.bytes);
        padPayload = makeSingle("WarmPad", {{true}, {true}});
        dir.write("WarmPad.KA1", padPayload);
        dir.write("Lead.KA1", makeSingle("Lead", {{false}}));
        dir.write("Choir.KA1", makeSingle("Choir", {{false}}));
        auto badSum = makeSingle("BadSum", {{false}});
        badSum[0] ^= 0x01;
        dir.write("BadSum.KA1", badSum);
        auto trailing = makeSingle("Extra", {{false}});
        trailing.push_back(0);
        dir.write("Extra.KA1", trailing);
    }

    [[nodiscard]] QStringList inputs() const { return {qpath(dir.path())}; }
};

int rowOf(const LibraryPanel* panel, const QString& name) {
    for (int row = 0; row < panel->proxy()->rowCount(); ++row) {
        if (panel->proxy()->index(row, LibraryModel::NameColumn).data().toString() == name) {
            return row;
        }
    }
    return -1;
}

void selectLibraryRows(LibraryPanel* panel, const QStringList& names) {
    panel->view()->setFocus();
    panel->view()->clearSelection();
    for (const QString& name : names) {
        const int row = rowOf(panel, name);
        QVERIFY2(row >= 0, qPrintable(name));
        const QModelIndex index = panel->proxy()->index(row, 0);
        panel->view()->selectionModel()->select(index,
                                                QItemSelectionModel::Select | QItemSelectionModel::Rows);
        panel->view()->selectionModel()->setCurrentIndex(index, QItemSelectionModel::NoUpdate);
    }
}

void selectSlots(BankPanel* panel, const QList<int>& rows) {
    panel->view()->setFocus();
    panel->view()->clearSelection();
    for (const int row : rows) {
        const QModelIndex index = panel->model()->index(row);
        panel->view()->selectionModel()->select(index, QItemSelectionModel::Select);
        panel->view()->selectionModel()->setCurrentIndex(index, QItemSelectionModel::NoUpdate);
    }
}

/// Deliver a drop the way Qt does: the target must first accept a drag-enter,
/// otherwise the application never routes the drop to it.
struct DropOutcome {
    bool accepted = false;
    Qt::DropAction action = Qt::IgnoreAction;
};

DropOutcome sendDrop(QWidget* target, const QPoint& position, const QMimeData* mime,
                     Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    const Qt::DropActions actions = Qt::CopyAction | Qt::MoveAction;
    QDragEnterEvent enter(position, actions, mime, Qt::LeftButton, modifiers);
    QCoreApplication::sendEvent(target, &enter);
    QDragMoveEvent move(position, actions, mime, Qt::LeftButton, modifiers);
    QCoreApplication::sendEvent(target, &move);
    QDropEvent drop(QPointF(position), actions, mime, Qt::LeftButton, modifiers);
    QCoreApplication::sendEvent(target, &drop);
    return {drop.isAccepted(), drop.dropAction()};
}

QString nameAt(MainWindow& window, BankId bank, int slot) {
    const PresetPtr& preset = window.controller().workspace().at({bank, slot});
    return preset ? QString::fromStdString(preset->single.trimmedName()) : QString();
}

/// A window that is shown and active, so focus-dependent actions behave as
/// they do for a user.
/// A scripted K5000 behind a MIDI port: it answers requests from its memory on
/// its unit channel and records everything sent to it. No real port is opened.
class FakeK5000Port final : public k5000::device::MidiPort {
public:
    using SingleBank = k5000::sysex::SingleBank;
    using Frame = k5000::sysex::Frame;

    std::uint8_t channel = 0;
    std::map<std::pair<SingleBank, int>, std::vector<std::uint8_t>> singles;
    bool repliesToWrites = false;
    /// The 64 Multis (a KCA's bytes); empty: no answer to a Multi bank request.
    /// Multi dumps that arrive are written into it, as the instrument would.
    std::vector<std::uint8_t> multis;
    /// A real K5000 never marks slots 127 and 128 in the dump it sends.
    bool leavesLastSlotsUnmarked = false;
    std::uint8_t writeReplyCode = 0x40;
    bool openFails = false;
    /// Answers a one-Single request with a dump cut off inside its patch.
    bool cutsSinglesShort = false;
    /// What send() answers; anything but Ok takes nothing.
    std::atomic<k5000::device::PortStatus> sendStatus{k5000::device::PortStatus::Ok};
    /// How often the port was asked for bytes.
    std::atomic<int> polls{0};

    [[nodiscard]] std::vector<Frame> received() {
        const std::lock_guard lock(mutex_);
        return received_;
    }
    /// As if a dump were started at the instrument's panel.
    void push(const Frame& frame) {
        const std::lock_guard lock(mutex_);
        inbox_.insert(inbox_.end(), frame.begin(), frame.end());
    }

    std::string backendName() const override { return "scripted K5000"; }
    bool refresh() override { return true; }
    const std::vector<std::string>& inputs() const override { return inputs_; }
    const std::vector<std::string>& outputs() const override { return outputs_; }
    bool open(std::optional<std::size_t> input, std::optional<std::size_t> output) override {
        open_ = !openFails;
        in_ = open_ && input.has_value();
        out_ = open_ && output.has_value();
        return open_;
    }
    void close() override { open_ = in_ = out_ = false; }
    bool isOpen() const override { return open_; }
    bool canSend() const override { return out_; }
    bool canReceive() const override { return in_; }
    std::string lastError() const override { return "the port is in use"; }

    k5000::device::PortStatus send(std::span<const std::uint8_t> bytes) override {
        if (sendStatus != k5000::device::PortStatus::Ok) {
            return sendStatus;
        }
        const std::lock_guard lock(mutex_);
        const Frame f(bytes.begin(), bytes.end());
        received_.push_back(f);
        const auto reply = [this](const Frame& r) { inbox_.insert(inbox_.end(), r.begin(), r.end()); };
        if (f.size() == 6 && f[1] == 0x7E) {
            if (f[2] != channel && f[2] != 0x7F) {
                return k5000::device::PortStatus::Ok; // another unit: silence
            }
            reply({0xF0, 0x7E, channel, 0x06, 0x02, 0x40, 0x00, 0x00, 0x0A, 0x02, 0x01, 0x00, 0x00, 0x01,
                   0xF7});
            return k5000::device::PortStatus::Ok;
        }
        const k5000::sysex::Classified c = k5000::sysex::classify(f);
        if (c.channel != channel) {
            return k5000::device::PortStatus::Ok; // another unit: silence
        }
        using k5000::sysex::MessageType;
        if (c.type == MessageType::OneSingleRequest) {
            const auto bank = *k5000::sysex::singleBankFromByte(f[7]);
            if (const auto it = singles.find({bank, f[8]}); it != singles.end()) {
                Frame dump = k5000::sysex::encodeOneSingle(channel, bank, f[8], it->second).frame;
                if (cutsSinglesShort) {
                    dump.resize(40);
                    dump.push_back(0xF7);
                }
                reply(dump);
            }
        } else if (c.type == MessageType::SingleBlockRequest) {
            const auto bank = *k5000::sysex::singleBankFromByte(f[7]);
            std::vector<k5000::sysex::BlockEntry> entries;
            for (const auto& [key, patch] : singles) {
                if (key.first == bank) {
                    entries.push_back({key.second, patch});
                }
            }
            if (!entries.empty()) {
                Frame dump = k5000::sysex::encodeSingleBlock(channel, bank, entries).frame;
                if (leavesLastSlotsUnmarked) {
                    dump[8 + 18] = 0;
                }
                reply(dump);
            }
        } else if (c.type == MessageType::MultiBlockRequest) {
            if (!multis.empty()) {
                reply(k5000::sysex::encodeMultiBlock(channel, multis).frame);
            }
        } else if (c.type == MessageType::OneMultiDump || c.type == MessageType::MultiBlockDump) {
            const k5000::sysex::DecodedMultis in = k5000::sysex::decodeMultis(f);
            if (multis.size() == k5000::kc1::kBankSize) {
                for (const auto& m : in.multis) {
                    std::copy(m.multi.rawPayload.begin(), m.multi.rawPayload.end(),
                              multis.begin() +
                                  static_cast<std::ptrdiff_t>(m.number * k5000::kc1::kMultiSize));
                }
            }
            if (repliesToWrites) {
                reply({0xF0, 0x40, channel, writeReplyCode, 0x00, 0x0A, 0xF7});
            }
        } else if ((c.type == MessageType::OneSingleDump || c.type == MessageType::SingleBlockDump) &&
                   repliesToWrites) {
            reply({0xF0, 0x40, channel, writeReplyCode, 0x00, 0x0A, 0xF7});
        }
        return k5000::device::PortStatus::Ok;
    }
    k5000::device::PortStatus poll(std::vector<std::uint8_t>& into) override {
        ++polls;
        const std::lock_guard lock(mutex_);
        into.insert(into.end(), inbox_.begin(), inbox_.end());
        inbox_.clear();
        return k5000::device::PortStatus::Ok;
    }

private:
    std::mutex mutex_;
    std::vector<std::uint8_t> inbox_;
    std::vector<Frame> received_;
    std::vector<std::string> inputs_{"K5000 In"};
    std::vector<std::string> outputs_{"K5000 Out"};
    bool open_ = false;
    bool in_ = false;
    bool out_ = false;
};

/// Put a scripted K5000 on the window's SysEx page, with short timeouts, and connect it.
FakeK5000Port* plugInFakeK5000(MainWindow& window, bool connect = true) {
    auto port = std::make_unique<FakeK5000Port>();
    FakeK5000Port* k = port.get();
    window.device().setPort(std::move(port));
    window.device().options.oneDump = {250, 250, 2, 16 * 1024, 64};
    window.device().options.bankDump = {400, 400, 2, 256 * 1024, 64};
    window.device().options.writeReply = {250, 250, 2, 64, 64};
    window.showDestination(MainWindow::Destination::SysEx);
    if (connect) {
        window.devicePanel()->connectButton()->click();
    }
    return k;
}

struct Session {
    Corpus corpus;
    MainWindow window;

    explicit Session(bool import = true) {
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.activateWindow();
        if (import) {
            window.controller().importBlocking(corpus.inputs());
        }
    }
};

} // namespace

class GuiTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void importListsPresetsWithProvenance();
    void looseKa1ShowsNoSlot();
    void searchFiltersTheList();
    void viewSortingNeverChangesSlots();
    void asynchronousImportFinishesAndReports();
    void importReportListsEveryFile();
    void filesDroppedOnLibraryAreImported();
    void addToBankFollowsTheViewOrderAndUndoes();
    void unusablePresetsCannotBePlacedOrDragged();
    void droppingLibraryPresetsPlacesThemAtTheSlot();
    void dropOnOccupiedSlotIsRefused();
    void draggingSlotsMovesOrCopies();
    void cutMovesOnlyWhenPasted();
    void escapeCancelsACut();
    void aCutIsWithdrawnWhenItsSlotsChange();
    void damagedOrForeignDragDataIsRefusedWhole();
    void copyPasteDuplicates();
    void deleteClearsSlotsAndUndoRestores();
    void swapNeedsExactlyTwoSlots();
    void inspectorShowsTheSelectedPreset();
    void renameIsOffUntilEnabledAndOnlyForHealthyPresets();
    void renameWritesANewKa1AndAddsItToTheLibrary();
    void renameFromABankSlotSuggestsTheSlotPrefix();
    void renameOfAGlyphNameIsNotPrefilled();
    void bankLayoutFollowsWidthAndDensity();
    void controlWheelChangesDensityOnly();
    void capacityWarningAppearsOverBudget();
    void exportWritesExactBytesAndNeverOverwrites();
    void projectSavesAndReopensTheSession();
    void banksEAndFNeedTheMe1AndSurviveAProject();
    void multisShowWhatEachSectionPlays();
    void bankWritingIsOffUntilEnabledAndWritesNewFiles();
    void anImageIsBuiltFromTheWorkspaceBanks();
    void unsavedChangesAreOfferedBeforeTheyAreLost();
    void undoBackToTheSavedPointIsUnmodified();
    void missingSourcesOpenAsPlaceholders();
    void aProjectThatCannotBeReadLeavesTheSessionAlone();
    void deleteInTheLibraryRemovesFromTheListOnly();
    void aProjectIsNotSavedOverAPresetFile();
    void aCopyCannotOutliveItsLibraryEntry();
    void cancellingCloseKeepsAnImportRunning();
    void diskImageOpensReadOnlyAndExtracts();
    void aDamagedImageIsShownAndKeepsThePreviousOne();
    void deepExtractImportsTheImagesPresetsFromExtractedFiles();
    void aNewImageIsBuiltEditedAndSavedAsANewFile();
    void aDamagedImageIsReadOnly();
    void unsavedImageEditsAreOfferedBeforeTheyAreLost();
    void filesDroppedOnASlotAreImportedAndPlacedThere();
    void aDroppedBankFileOffersItsChoices();
    void draggedPresetsCarryKa1FilesForTheFileManager();
    void backAndForwardWalkTheDestinations();
    void theSettingsPageDrivesTheMenuSwitches();
    void filesDroppedOnTheMultisAndDiskPagesOpen();
    void theSysExPageListsAndOpensPorts();
    void presetsAreReceivedFromTheInstrument();
    void aBankDumpThatLeavesItsLastPatchOpenIsCompletedByAsking();
    void aDumpStartedAtTheInstrumentIsReceivedAndWaitingCanBeCancelled();
    void sendingNeedsTheSwitchAndAConfirmation();
    void disablingWritingWhileConfirmingRefusesSend();
    void cancellingBeforeTheWorkerStartsSendsNoDump();
    void switchingProjectsDuringReceiveDoesNotPlaceInTheNewProject();
    void closingDuringAnExchangeWaitsWithoutBlocking();
    void theMultisAreReceivedAndListed();
    void identifyTellsWhyNobodyAnswered();
    void anUnreadableDumpIsKeptForDiagnosisOnly();
    void multisAreSentOnlyWithSwitchAndConsent();
    void screenshot();
};

void GuiTest::importListsPresetsWithProvenance() {
    Session s;
    const LibraryPanel* library = s.window.libraryPanel();
    // 3 bank slots + WarmPad, Lead, Choir, BadSum, Extra.
    QCOMPARE(library->model()->rowCount(), 8);

    const int bass = rowOf(library, QStringLiteral("Bass"));
    QVERIFY(bass >= 0);
    const auto cell = [&](int column) { return library->proxy()->index(bass, column).data().toString(); };
    QCOMPARE(cell(LibraryModel::SlotColumn), QStringLiteral("042"));
    QCOMPARE(cell(LibraryModel::SourceColumn), QStringLiteral("BANK.KAA"));
    QCOMPARE(cell(LibraryModel::CompositionColumn), QStringLiteral("1 ADD + 1 PCM"));
    QCOMPARE(cell(LibraryModel::StatusColumn), QStringLiteral("Valid"));
    QCOMPARE(library->proxy()->presetAt(library->proxy()->index(bass, 0))->size(), ka1::patchSize(2, 1));

    QCOMPARE(library->proxy()
                 ->index(rowOf(library, QStringLiteral("BadSum")), LibraryModel::StatusColumn)
                 .data()
                 .toString(),
             QStringLiteral("Checksum mismatch"));
    QCOMPARE(library->proxy()
                 ->index(rowOf(library, QStringLiteral("Extra")), LibraryModel::StatusColumn)
                 .data()
                 .toString(),
             QStringLiteral("Malformed"));
}

void GuiTest::looseKa1ShowsNoSlot() {
    Session s;
    const LibraryPanel* library = s.window.libraryPanel();
    const int row = rowOf(library, QStringLiteral("Lead"));
    // An em dash, not a made-up slot number.
    QCOMPARE(library->proxy()->index(row, LibraryModel::SlotColumn).data().toString(),
             QStringLiteral("\u2014"));
    QVERIFY(!library->proxy()->presetAt(library->proxy()->index(row, 0))->sourceSlot.has_value());
}

void GuiTest::searchFiltersTheList() {
    Session s;
    LibraryPanel* library = s.window.libraryPanel();

    s.window.findAction->trigger();
    QVERIFY(library->searchField()->hasFocus());

    QTest::keyClicks(library->searchField(), QStringLiteral("bank.kaa"));
    QCOMPARE(library->proxy()->rowCount(), 3); // matched on the source file name

    library->searchField()->setText(QStringLiteral("PAD"));
    QCOMPARE(library->proxy()->rowCount(), 1);
    QCOMPARE(library->proxy()->index(0, 0).data().toString(), QStringLiteral("WarmPad"));

    library->searchField()->clear();
    QCOMPARE(library->proxy()->rowCount(), 8);
}

void GuiTest::viewSortingNeverChangesSlots() {
    Session s;
    LibraryPanel* library = s.window.libraryPanel();
    const auto names = [&] {
        QStringList out;
        for (int row = 0; row < library->proxy()->rowCount(); ++row) {
            out << library->proxy()->index(row, 0).data().toString();
        }
        return out;
    };

    library->view()->sortByColumn(LibraryModel::NameColumn, Qt::AscendingOrder);
    QCOMPARE(names(),
             QStringList({"BadSum", "Bass", "Choir", "Extra", "Lead", "Organ", "WarmPad", "Zither"}));

    // By slot: the three bank presets in slot order, then the loose files.
    library->view()->sortByColumn(LibraryModel::SlotColumn, Qt::AscendingOrder);
    QCOMPARE(names().mid(0, 3), QStringList({"Organ", "Bass", "Zither"}));

    library->view()->sortByColumn(LibraryModel::SizeColumn, Qt::DescendingOrder);
    QCOMPARE(names().first(), QStringLiteral("WarmPad"));

    // However the list is ordered, each preset still reports the slot it was
    // imported from, and no workspace slot was touched.
    QCOMPARE(library->proxy()->index(rowOf(library, "Zither"), LibraryModel::SlotColumn).data().toString(),
             QStringLiteral("128"));
    QCOMPARE(s.window.controller().workspace().occupiedCount(BankId::A), 0);
    QCOMPARE(s.window.controller().undoStack().size(), std::size_t{0});
}

void GuiTest::asynchronousImportFinishesAndReports() {
    Session s(false);
    QSignalSpy finished(&s.window.controller(), &AppController::importFinished);
    QSignalSpy progress(&s.window.controller(), &AppController::importProgress);

    s.window.controller().startImport(s.corpus.inputs());
    QVERIFY(s.window.controller().importRunning());
    QVERIFY(!s.window.importFilesAction->isEnabled());
    QVERIFY(finished.wait(10000));

    QVERIFY(!s.window.controller().importRunning());
    QVERIFY(s.window.importFilesAction->isEnabled());
    QVERIFY(progress.count() >= 1);
    const auto summary = finished.first().first().value<ImportSummary>();
    QCOMPARE(summary.presetsAdded, 8);
    QCOMPARE(summary.presetsUsable, 7);
    QCOMPARE(summary.problems, 2); // BadSum and Extra
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 8);

    // Importing the same folder again adds nothing.
    s.window.controller().startImport(s.corpus.inputs());
    QVERIFY(finished.wait(10000));
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 8);
}

void GuiTest::importReportListsEveryFile() {
    Session s;
    ImportSummary summary;
    summary.problems = 2;
    ImportReportDialog dialog(s.window.controller().lastImportReport(), summary);
    QCOMPARE(dialog.table()->rowCount(), 6);
    int hidden = 0;
    QStringList problemFiles;
    for (int row = 0; row < dialog.table()->rowCount(); ++row) {
        if (dialog.table()->isRowHidden(row)) {
            ++hidden;
        } else {
            problemFiles << dialog.table()->item(row, 0)->text();
        }
    }
    // With problems present the dialog opens on them.
    QCOMPARE(hidden, 4);
    problemFiles.sort();
    QCOMPARE(problemFiles, QStringList({"BadSum.KA1", "Extra.KA1"}));
    QVERIFY(s.window.importReportAction->isEnabled());
}

void GuiTest::filesDroppedOnLibraryAreImported() {
    Session s(false);
    QSignalSpy finished(&s.window.controller(), &AppController::importFinished);

    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(qpath(s.corpus.dir.path() / "Lead.KA1")),
                  QUrl::fromLocalFile(qpath(s.corpus.dir.path() / "BANK.KAA"))});
    QWidget* viewport = s.window.libraryPanel()->view()->viewport();
    const DropOutcome drop = sendDrop(viewport, QPoint(20, 20), &mime);

    QVERIFY(drop.accepted);
    QCOMPARE(drop.action, Qt::CopyAction); // never a move of the user's files
    QVERIFY(finished.wait(10000));
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 4);
}

void GuiTest::addToBankFollowsTheViewOrderAndUndoes() {
    Session s;
    LibraryPanel* library = s.window.libraryPanel();
    library->view()->sortByColumn(LibraryModel::NameColumn, Qt::AscendingOrder);
    selectLibraryRows(library, {"Zither", "Bass", "Lead"});

    QVERIFY(s.window.addToBankAAction->isEnabled());
    s.window.addToBankAAction->trigger();

    // Top-to-bottom as shown, into the first free slots.
    QCOMPARE(nameAt(s.window, BankId::A, 0), QStringLiteral("Bass"));
    QCOMPARE(nameAt(s.window, BankId::A, 1), QStringLiteral("Lead"));
    QCOMPARE(nameAt(s.window, BankId::A, 2), QStringLiteral("Zither"));
    QCOMPARE(s.window.bankPanel(BankId::A)->model()->index(0).data(BankModel::SlotLabelRole).toString(),
             QStringLiteral("A001"));
    QVERIFY(s.window.bankPanel(BankId::A)->stats()->text().startsWith(QStringLiteral("3 / 128 slots")));

    QVERIFY(s.window.undoAction->isEnabled());
    QVERIFY(s.window.undoAction->text().contains(QStringLiteral("Add 3 presets to Bank A")));
    s.window.undoAction->trigger();
    QCOMPARE(s.window.controller().workspace().occupiedCount(BankId::A), 0);
    QVERIFY(!s.window.undoAction->isEnabled());

    s.window.redoAction->trigger();
    QCOMPARE(nameAt(s.window, BankId::A, 2), QStringLiteral("Zither"));
    QCOMPARE(library->model()->rowCount(), 8); // the Library is unchanged by any of this
}

void GuiTest::unusablePresetsCannotBePlacedOrDragged() {
    Session s;
    LibraryPanel* library = s.window.libraryPanel();
    selectLibraryRows(library, {"Extra"});

    QVERIFY(!s.window.addToBankAAction->isEnabled());
    QVERIFY(!s.window.exportAction->isEnabled());
    const QModelIndex index = library->proxy()->index(rowOf(library, "Extra"), 0);
    QVERIFY(!index.flags().testFlag(Qt::ItemIsDragEnabled));
    QVERIFY(library->proxy()->mimeData({index}) == nullptr);

    // A wrong checksum is preserved as-is and is still usable.
    selectLibraryRows(library, {"BadSum"});
    QVERIFY(s.window.addToBankAAction->isEnabled());
}

void GuiTest::droppingLibraryPresetsPlacesThemAtTheSlot() {
    Session s;
    LibraryPanel* library = s.window.libraryPanel();
    BankModel* bankD = s.window.bankPanel(BankId::D)->model();

    const QModelIndexList dragged{library->proxy()->index(rowOf(library, "Organ"), 0),
                                  library->proxy()->index(rowOf(library, "Choir"), 0)};
    std::unique_ptr<QMimeData> mime(library->proxy()->mimeData(dragged));
    QVERIFY(mime != nullptr);

    QVERIFY(bankD->handleDrop(mime.get(), 30, false));
    QCOMPARE(nameAt(s.window, BankId::D, 30), QStringLiteral("Organ"));
    QCOMPARE(nameAt(s.window, BankId::D, 31), QStringLiteral("Choir"));

    s.window.undoAction->trigger();
    QCOMPARE(s.window.controller().workspace().occupiedCount(BankId::D), 0);
}

void GuiTest::dropOnOccupiedSlotIsRefused() {
    Session s;
    LibraryPanel* library = s.window.libraryPanel();
    BankModel* bankA = s.window.bankPanel(BankId::A)->model();
    QSignalSpy messages(&s.window.controller(), &AppController::statusMessage);

    std::unique_ptr<QMimeData> organ(
        library->proxy()->mimeData({library->proxy()->index(rowOf(library, "Organ"), 0)}));
    std::unique_ptr<QMimeData> lead(
        library->proxy()->mimeData({library->proxy()->index(rowOf(library, "Lead"), 0)}));
    QVERIFY(bankA->handleDrop(organ.get(), 5, false));

    QVERIFY(!bankA->handleDrop(lead.get(), 5, false));
    QCOMPARE(nameAt(s.window, BankId::A, 5), QStringLiteral("Organ"));
    QCOMPARE(s.window.controller().undoStack().size(), std::size_t{1});
    QVERIFY(messages.last().first().toString().contains(QStringLiteral("A006 is occupied")));
    QVERIFY(messages.last().at(1).toBool()); // flagged as a warning
}

void GuiTest::draggingSlotsMovesOrCopies() {
    Session s;
    LibraryPanel* library = s.window.libraryPanel();
    selectLibraryRows(library, {"Bass", "Choir"});
    s.window.addToBankAAction->trigger(); // A001 Bass, A002 Choir

    BankModel* bankA = s.window.bankPanel(BankId::A)->model();
    BankModel* bankD = s.window.bankPanel(BankId::D)->model();

    std::unique_ptr<QMimeData> both(bankA->mimeData({bankA->index(0), bankA->index(1)}));
    QVERIFY(both != nullptr);
    QVERIFY(bankA->mimeData({bankA->index(50)}) == nullptr); // an empty slot is not draggable

    // Move across banks.
    QVERIFY(bankD->handleDrop(both.get(), 10, false));
    QCOMPARE(s.window.controller().workspace().occupiedCount(BankId::A), 0);
    QCOMPARE(nameAt(s.window, BankId::D, 10), QStringLiteral("Bass"));
    QCOMPARE(nameAt(s.window, BankId::D, 11), QStringLiteral("Choir"));

    // Ctrl-drag copies back; the originals stay.
    std::unique_ptr<QMimeData> one(bankD->mimeData({bankD->index(11)}));
    QVERIFY(bankA->handleDrop(one.get(), 3, true));
    QCOMPARE(nameAt(s.window, BankId::A, 3), QStringLiteral("Choir"));
    QCOMPARE(nameAt(s.window, BankId::D, 11), QStringLiteral("Choir"));

    // A real drop event on the view goes through the same handler.
    BankView* viewA = s.window.bankPanel(BankId::A)->view();
    const QPoint target = viewA->visualRect(bankA->index(0)).center();
    std::unique_ptr<QMimeData> bass(bankD->mimeData({bankD->index(10)}));
    const DropOutcome drop = sendDrop(viewA->viewport(), target, bass.get());
    QVERIFY(drop.accepted);
    QCOMPARE(nameAt(s.window, BankId::A, 0), QStringLiteral("Bass"));
    QVERIFY(nameAt(s.window, BankId::D, 10).isEmpty());

    // Three steps, three undos, back to the two presets in Bank A.
    s.window.undoAction->trigger();
    s.window.undoAction->trigger();
    s.window.undoAction->trigger();
    QCOMPARE(nameAt(s.window, BankId::A, 0), QStringLiteral("Bass"));
    QCOMPARE(nameAt(s.window, BankId::A, 1), QStringLiteral("Choir"));
    QCOMPARE(s.window.controller().workspace().occupiedCount(BankId::D), 0);
}

void GuiTest::cutMovesOnlyWhenPasted() {
    Session s;
    selectLibraryRows(s.window.libraryPanel(), {"Bass", "Choir"});
    s.window.addToBankAAction->trigger();
    BankPanel* bankA = s.window.bankPanel(BankId::A);

    selectSlots(bankA, {0, 1});
    QVERIFY(s.window.cutAction->isEnabled());
    s.window.cutAction->trigger();

    // Cut marks; nothing has moved or been removed.
    QCOMPARE(nameAt(s.window, BankId::A, 0), QStringLiteral("Bass"));
    QVERIFY(bankA->model()->index(0).data(BankModel::CutRole).toBool());
    QCOMPARE(s.window.controller().undoStack().size(), std::size_t{1});

    selectSlots(bankA, {20});
    QVERIFY(s.window.pasteAction->isEnabled());
    s.window.pasteAction->trigger();
    QVERIFY(nameAt(s.window, BankId::A, 0).isEmpty());
    QCOMPARE(nameAt(s.window, BankId::A, 20), QStringLiteral("Bass"));
    QCOMPARE(nameAt(s.window, BankId::A, 21), QStringLiteral("Choir"));
    QVERIFY(!s.window.controller().canPaste()); // a cut pastes once

    s.window.undoAction->trigger();
    QCOMPARE(nameAt(s.window, BankId::A, 0), QStringLiteral("Bass"));
    QVERIFY(nameAt(s.window, BankId::A, 20).isEmpty());
}

void GuiTest::escapeCancelsACut() {
    Session s;
    selectLibraryRows(s.window.libraryPanel(), {"Bass"});
    s.window.addToBankAAction->trigger();
    BankPanel* bankA = s.window.bankPanel(BankId::A);
    selectSlots(bankA, {0});
    s.window.cutAction->trigger();
    QVERIFY(s.window.controller().canPaste());

    QTest::keyClick(bankA->view(), Qt::Key_Escape);
    QVERIFY(!s.window.controller().canPaste());
    QVERIFY(!bankA->model()->index(0).data(BankModel::CutRole).toBool());
    QCOMPARE(nameAt(s.window, BankId::A, 0), QStringLiteral("Bass"));
}

void GuiTest::aCutIsWithdrawnWhenItsSlotsChange() {
    // Regression (review of PR 4): a cut remembered slot addresses only, so
    // after a sort the paste moved whatever had landed in the cut slot.
    Session s;
    LibraryPanel* library = s.window.libraryPanel();
    library->view()->sortByColumn(LibraryModel::NameColumn, Qt::DescendingOrder);
    selectLibraryRows(library, {"Zither", "Bass"});
    s.window.addToBankAAction->trigger(); // A001 Zither, A002 Bass
    QCOMPARE(nameAt(s.window, BankId::A, 0), QStringLiteral("Zither"));
    BankPanel* bankA = s.window.bankPanel(BankId::A);
    BankPanel* bankD = s.window.bankPanel(BankId::D);
    s.window.setBankLayout(BankLayout::Dual);

    selectSlots(bankA, {0});
    s.window.cutAction->trigger();                            // Zither is marked
    QVERIFY(s.window.controller().sortBankByName(BankId::A)); // A001 Bass, A002 Zither

    // The mark is gone rather than now pointing at Bass.
    QVERIFY(!s.window.controller().canPaste());
    QVERIFY(!bankA->model()->index(0).data(BankModel::CutRole).toBool());
    selectSlots(bankD, {0});
    QVERIFY(!s.window.pasteAction->isEnabled());
    QVERIFY(!s.window.controller().paste({BankId::D, 0}));
    QCOMPARE(nameAt(s.window, BankId::A, 0), QStringLiteral("Bass"));
    QCOMPARE(nameAt(s.window, BankId::A, 1), QStringLiteral("Zither"));
    QCOMPARE(s.window.controller().workspace().occupiedCount(BankId::D), 0);

    // Undoing the sort does not bring a withdrawn mark back.
    s.window.undoAction->trigger();
    QVERIFY(!s.window.controller().canPaste());

    // An untouched cut still pastes the preset that was cut.
    selectSlots(bankA, {0});
    s.window.cutAction->trigger();
    QVERIFY(s.window.controller().paste({BankId::D, 0}));
    QCOMPARE(nameAt(s.window, BankId::D, 0), QStringLiteral("Zither"));
}

void GuiTest::damagedOrForeignDragDataIsRefusedWhole() {
    // Regression (review of PR 4): a truncated payload was applied up to the
    // point of damage, and a payload from another instance was read as ids and
    // slots of this one.
    Session s;
    selectLibraryRows(s.window.libraryPanel(), {"Bass", "Choir"});
    s.window.addToBankAAction->trigger(); // A001 Bass, A002 Choir
    BankModel* bankA = s.window.bankPanel(BankId::A)->model();
    AppController& controller = s.window.controller();
    const quint64 token = controller.instanceToken();
    const std::size_t steps = controller.undoStack().size();
    QSignalSpy messages(&controller, &AppController::statusMessage);

    const auto dropSlots = [&](const QByteArray& payload) {
        QMimeData mime;
        mime.setData(QString::fromLatin1(kSlotMime), payload);
        return bankA->handleDrop(&mime, 10, false);
    };
    const auto dropPresets = [&](const QByteArray& payload) {
        QMimeData mime;
        mime.setData(QString::fromLatin1(kPresetMime), payload);
        return bankA->handleDrop(&mime, 10, false);
    };
    const std::vector<SlotRef> both{{BankId::A, 0}, {BankId::A, 1}};
    const QByteArray good = encodeSlots(both, token);

    QByteArray truncated = good;
    truncated.chop(1);
    QVERIFY(!dropSlots(truncated));                 // not "move the first one anyway"
    QVERIFY(!dropSlots(good + QByteArray(1, 'x'))); // trailing bytes
    QVERIFY(!dropSlots(QByteArray()));
    QVERIFY(!dropSlots(encodeSlots(both, token + 1)));                           // another instance
    QVERIFY(!dropSlots(encodeSlots({{BankId::A, 0}, {BankId::A, 500}}, token))); // one invalid entry
    QVERIFY(decodeSlots(encodeSlots({}, token), token).empty());

    const std::vector<PresetPtr> presets{controller.library().presets()[0],
                                         controller.library().presets()[1]};
    QByteArray shortIds = encodePresetIds(presets, token);
    shortIds.chop(1);
    QVERIFY(!dropPresets(shortIds));
    QVERIFY(!dropPresets(encodePresetIds(presets, token + 1)));
    // An id this library does not have invalidates the whole payload.
    QByteArray unknownId;
    {
        QDataStream stream(&unknownId, QIODevice::WriteOnly);
        stream << token << quint32{2} << quint64{presets[0]->id} << quint64{9999};
    }
    QVERIFY(!dropPresets(unknownId));

    // Nothing moved, nothing was placed, nothing entered the undo history.
    QCOMPARE(nameAt(s.window, BankId::A, 0), QStringLiteral("Bass"));
    QCOMPARE(nameAt(s.window, BankId::A, 1), QStringLiteral("Choir"));
    QVERIFY(nameAt(s.window, BankId::A, 10).isEmpty());
    QCOMPARE(controller.undoStack().size(), steps);
    QVERIFY(messages.count() >= 1);
    QVERIFY(messages.last().at(1).toBool());

    // The intact payloads still work.
    QVERIFY(dropSlots(good));
    QCOMPARE(nameAt(s.window, BankId::A, 10), QStringLiteral("Bass"));
    QCOMPARE(nameAt(s.window, BankId::A, 11), QStringLiteral("Choir"));
    controller.undo(); // free A011/A012 again
    QVERIFY(dropPresets(encodePresetIds(presets, token)));
    QCOMPARE(controller.workspace().occupiedCount(BankId::A), 4);
}

void GuiTest::copyPasteDuplicates() {
    Session s;
    selectLibraryRows(s.window.libraryPanel(), {"Lead"});
    s.window.addToBankAAction->trigger();
    BankPanel* bankA = s.window.bankPanel(BankId::A);
    BankPanel* bankD = s.window.bankPanel(BankId::D);
    s.window.setBankLayout(BankLayout::Dual);

    selectSlots(bankA, {0});
    s.window.copyAction->trigger();
    selectSlots(bankD, {7});
    s.window.pasteAction->trigger();
    QCOMPARE(nameAt(s.window, BankId::D, 7), QStringLiteral("Lead"));
    QCOMPARE(nameAt(s.window, BankId::A, 0), QStringLiteral("Lead"));

    // Pasting onto the now-occupied slot is refused; nothing is overwritten.
    const std::size_t steps = s.window.controller().undoStack().size();
    s.window.pasteAction->trigger();
    QCOMPARE(s.window.controller().undoStack().size(), steps);

    // Copy straight from the Library works the same way.
    selectLibraryRows(s.window.libraryPanel(), {"Organ"});
    s.window.copyAction->trigger();
    selectSlots(bankD, {8});
    s.window.pasteAction->trigger();
    QCOMPARE(nameAt(s.window, BankId::D, 8), QStringLiteral("Organ"));
}

void GuiTest::deleteClearsSlotsAndUndoRestores() {
    Session s;
    selectLibraryRows(s.window.libraryPanel(), {"Bass", "Choir", "Lead"});
    s.window.addToBankAAction->trigger();
    BankPanel* bankA = s.window.bankPanel(BankId::A);

    selectSlots(bankA, {0, 2});
    QTest::keyClick(bankA->view(), Qt::Key_Delete);
    QVERIFY(nameAt(s.window, BankId::A, 0).isEmpty());
    QCOMPARE(nameAt(s.window, BankId::A, 1), QStringLiteral("Choir"));
    QVERIFY(nameAt(s.window, BankId::A, 2).isEmpty());
    // Clearing a slot removes nothing from the Library and no file.
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 8);
    QVERIFY(std::filesystem::exists(s.corpus.dir.path() / "BANK.KAA"));

    QTest::keyClick(&s.window, Qt::Key_Z, Qt::ControlModifier);
    QCOMPARE(nameAt(s.window, BankId::A, 0), QStringLiteral("Bass"));
    QCOMPARE(nameAt(s.window, BankId::A, 2), QStringLiteral("Lead"));

    QTest::keyClick(&s.window, Qt::Key_Y, Qt::ControlModifier);
    QVERIFY(nameAt(s.window, BankId::A, 0).isEmpty());
    QTest::keyClick(&s.window, Qt::Key_Z, Qt::ControlModifier);
    QTest::keyClick(&s.window, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
    QVERIFY(nameAt(s.window, BankId::A, 0).isEmpty());
}

void GuiTest::swapNeedsExactlyTwoSlots() {
    Session s;
    selectLibraryRows(s.window.libraryPanel(), {"Bass", "Choir"});
    s.window.addToBankAAction->trigger();
    BankPanel* bankA = s.window.bankPanel(BankId::A);

    selectSlots(bankA, {0});
    QVERIFY(!s.window.swapAction->isEnabled());
    selectSlots(bankA, {0, 1});
    QVERIFY(s.window.swapAction->isEnabled());
    s.window.swapAction->trigger();
    QCOMPARE(nameAt(s.window, BankId::A, 0), QStringLiteral("Choir"));
    QCOMPARE(nameAt(s.window, BankId::A, 1), QStringLiteral("Bass"));
}

void GuiTest::inspectorShowsTheSelectedPreset() {
    Session s;
    const InspectorPanel* inspector = s.window.inspector();
    selectLibraryRows(s.window.libraryPanel(), {"Bass"});

    QVERIFY(inspector->value(QStringLiteral("Name")).contains(QStringLiteral("Bass")));
    QVERIFY(inspector->value(QStringLiteral("Source file")).endsWith(QStringLiteral("BANK.KAA")));
    QCOMPARE(inspector->value(QStringLiteral("Container")), QStringLiteral("KAA bank"));
    QVERIFY(inspector->value(QStringLiteral("Source slot")).startsWith(QStringLiteral("042")));
    QVERIFY(inspector->value(QStringLiteral("Sources")).contains(QStringLiteral("1 ADD + 1 PCM")));
    QVERIFY(inspector->value(QStringLiteral("Wave kits")).contains(QStringLiteral("S1 ADD (512)")));
    QCOMPARE(inspector->value(QStringLiteral("Size")), QStringLiteral("1060 bytes"));
    QVERIFY(inspector->value(QStringLiteral("Checksum")).endsWith(QStringLiteral("match")));
    QCOMPARE(inspector->value(QStringLiteral("Workspace slot")), QStringLiteral("not placed (Library)"));
    // Derived from the format descriptor, not typed into the GUI.
    QCOMPARE(inspector->value(QStringLiteral("Format support")),
             QStringLiteral("KAA: reading GoldenTested, writing Experimental"));

    selectLibraryRows(s.window.libraryPanel(), {"BadSum"});
    QVERIFY(inspector->value(QStringLiteral("Checksum")).endsWith(QStringLiteral("MISMATCH")));
    QVERIFY(inspector->value(QStringLiteral("Source slot")).startsWith(QStringLiteral("none")));

    s.window.addToBankAAction->trigger();
    selectSlots(s.window.bankPanel(BankId::A), {0});
    QCOMPARE(inspector->value(QStringLiteral("Workspace slot")), QStringLiteral("A001"));
    selectSlots(s.window.bankPanel(BankId::A), {64});
    QCOMPARE(inspector->value(QStringLiteral("Workspace slot")), QStringLiteral("A065"));
    QCOMPARE(inspector->value(QStringLiteral("Name")), QStringLiteral("\u2014"));
}

void GuiTest::renameIsOffUntilEnabledAndOnlyForHealthyPresets() {
    Session s;
    selectLibraryRows(s.window.libraryPanel(), {"WarmPad"});
    // KA1 writing is GoldenTested but still behind its switch: off at the start of every session.
    QVERIFY(!s.window.controller().presetRenamingEnabled());
    QVERIFY(!s.window.enablePresetRenamingAction->isChecked());
    QVERIFY(!s.window.renameAction->isEnabled());
    QVERIFY(s.window.renameAction->toolTip().contains(QStringLiteral("Enable Experimental Preset Renaming")));

    s.window.enablePresetRenamingAction->trigger();
    QVERIFY(s.window.controller().presetRenamingEnabled());
    QVERIFY(s.window.renameAction->isEnabled());

    // A damaged preset is never renamed: re-checksumming would hide the damage.
    selectLibraryRows(s.window.libraryPanel(), {"BadSum"});
    QVERIFY(!s.window.renameAction->isEnabled());
    QVERIFY(s.window.renameAction->toolTip().contains(QStringLiteral("Valid")));
    selectLibraryRows(s.window.libraryPanel(), {"Extra"});
    QVERIFY(!s.window.renameAction->isEnabled());
    // One preset at a time.
    selectLibraryRows(s.window.libraryPanel(), {"WarmPad", "Lead"});
    QVERIFY(!s.window.renameAction->isEnabled());

    // The controller refuses on its own as well, whatever the menu shows.
    const LibraryPanel* library = s.window.libraryPanel();
    const PresetPtr bad = library->proxy()->presetAt(library->proxy()->index(rowOf(library, "BadSum"), 0));
    TempDir out;
    QVERIFY(!s.window.controller()
                 .exportRenamedCopy(bad, QStringLiteral("Fixed"), qpath(out.path() / "F.KA1"))
                 .ok());
    s.window.enablePresetRenamingAction->trigger();
    QVERIFY(!s.window.controller().presetRenamingEnabled());
    const PresetPtr pad = library->proxy()->presetAt(library->proxy()->index(rowOf(library, "WarmPad"), 0));
    QVERIFY(!s.window.controller()
                 .exportRenamedCopy(pad, QStringLiteral("New"), qpath(out.path() / "N.KA1"))
                 .ok());
    QVERIFY(std::filesystem::is_empty(out.path()));
}

void GuiTest::renameWritesANewKa1AndAddsItToTheLibrary() {
    Session s;
    TempDir out;
    const LibraryPanel* library = s.window.libraryPanel();
    const int before = library->model()->rowCount();
    const auto reportBefore = s.window.controller().lastImportReport().size();

    QStringList prompts;
    QList<std::optional<QString>> names{QStringLiteral("Too Long Name"), QStringLiteral("Pad 2")};
    s.window.presetNamePrompt = [&](const QString& current, const QString& prompt) {
        prompts << current + QLatin1Char('|') + prompt;
        return names.isEmpty() ? std::optional<QString>() : names.takeFirst();
    };
    QString suggestion;
    s.window.renamedCopyPrompt = [&](const QString& suggested) {
        suggestion = suggested;
        return qpath(out.path() / "Pad 2.KA1");
    };

    s.window.enablePresetRenamingAction->trigger();
    selectLibraryRows(s.window.libraryPanel(), {"WarmPad"});
    QVERIFY(s.window.renameAction->isEnabled());
    s.window.renameAction->trigger();

    // The over-long name was refused with the reason and asked for again.
    QCOMPARE(prompts.size(), 2);
    QVERIFY(prompts[0].startsWith(QStringLiteral("WarmPad|")));
    QVERIFY(prompts[1].startsWith(QStringLiteral("Too Long Name|")));
    QVERIFY(prompts[1].contains(QStringLiteral("at most 8")));
    QCOMPARE(suggestion, QStringLiteral("Pad 2.KA1"));

    // Exactly the name and the checksum differ from the original.
    QCOMPARE(k5000::test::readAll(out.path() / "Pad 2.KA1"), makeSingle("Pad 2", {{true}, {true}}));
    QCOMPARE(k5000::test::readAll(s.corpus.dir.path() / "WarmPad.KA1"), s.corpus.padPayload);

    // The copy is in the library, healthy, from its own file; the original
    // entry and the last import report are unchanged.
    QCOMPARE(library->model()->rowCount(), before + 1);
    const int row = rowOf(library, QStringLiteral("Pad 2"));
    QVERIFY(row >= 0);
    const PresetPtr copy = library->proxy()->presetAt(library->proxy()->index(row, 0));
    QVERIFY(copy->single.validationState == ValidationState::Valid);
    QCOMPARE(qpath(copy->sourceFile), qpath(out.path() / "Pad 2.KA1"));
    QVERIFY(rowOf(library, QStringLiteral("WarmPad")) >= 0);
    QCOMPARE(s.window.controller().lastImportReport().size(), reportBefore);
    QVERIFY(s.window.statusBar()->currentMessage().contains(QStringLiteral("KA1 writing: GoldenTested")));

    // The same target again is refused; nothing is overwritten or added.
    names = {QStringLiteral("Other")};
    selectLibraryRows(s.window.libraryPanel(), {"WarmPad"});
    s.window.renameAction->trigger();
    QCOMPARE(k5000::test::readAll(out.path() / "Pad 2.KA1"), makeSingle("Pad 2", {{true}, {true}}));
    QCOMPARE(library->model()->rowCount(), before + 1);
    QVERIFY(s.window.statusBar()->currentMessage().contains(QStringLiteral("not overwritten")));

    // Cancelling the name prompt writes nothing.
    names.clear();
    int asked = 0;
    s.window.renamedCopyPrompt = [&](const QString&) {
        ++asked;
        return qpath(out.path() / "Never.KA1");
    };
    s.window.renameAction->trigger();
    QCOMPARE(asked, 0);
    QVERIFY(!std::filesystem::exists(out.path() / "Never.KA1"));
}

void GuiTest::renameFromABankSlotSuggestsTheSlotPrefix() {
    Session s;
    TempDir out;
    selectLibraryRows(s.window.libraryPanel(), {"Bass"});
    s.window.addToBankAAction->trigger();
    s.window.enablePresetRenamingAction->trigger();
    selectSlots(s.window.bankPanel(BankId::A), {0});
    QVERIFY(s.window.renameAction->isEnabled());

    s.window.presetNamePrompt = [](const QString&, const QString&) {
        return std::optional<QString>(QStringLiteral("Sub Bass"));
    };
    QString suggestion;
    s.window.renamedCopyPrompt = [&](const QString& suggested) {
        suggestion = suggested;
        return qpath(out.path() / suggested.toStdString());
    };
    s.window.renameAction->trigger();
    QCOMPARE(suggestion, QStringLiteral("A001_Sub Bass.KA1"));
    QCOMPARE(k5000::test::readAll(out.path() / "A001_Sub Bass.KA1"),
             makeSingle("Sub Bass", {{true}, {false}}));
    // The workspace slot still holds the original preset.
    QCOMPARE(nameAt(s.window, BankId::A, 0), QStringLiteral("Bass"));
}

void GuiTest::renameOfAGlyphNameIsNotPrefilled() {
    Session s;
    TempDir extra;
    auto glyph = makeSingle("Gly", {{false}});
    glyph[ka1::kNameOffset + 3] = 0x7F; // a K5000 display glyph, shown as '?'
    k5000::test::refreshChecksum(glyph);
    extra.write("Glyph.KA1", glyph);
    s.window.controller().importBlocking({qpath(extra.path())});

    s.window.enablePresetRenamingAction->trigger();
    selectLibraryRows(s.window.libraryPanel(), {"Gly?"});
    QVERIFY(s.window.renameAction->isEnabled());
    QString offered = QStringLiteral("unset");
    QString asked;
    s.window.presetNamePrompt = [&](const QString& current, const QString& prompt) {
        offered = current;
        asked = prompt;
        return std::optional<QString>();
    };
    s.window.renameAction->trigger();
    // Accepting a pre-filled "Gly?" would store a literal '?' for the glyph.
    QVERIFY(offered.isEmpty());
    QVERIFY(asked.contains(QStringLiteral("display character")));
}

void GuiTest::bankLayoutFollowsWidthAndDensity() {
    Session s(false);
    s.window.resize(1500, 900);
    QVERIFY(!s.window.dualBankShown());
    QVERIFY(s.window.bankPanel(BankId::A)->isVisible());
    QVERIFY(!s.window.bankPanel(BankId::D)->isVisible());

    s.window.showBank(BankId::D);
    QVERIFY(!s.window.bankPanel(BankId::A)->isVisible());
    QVERIFY(s.window.bankPanel(BankId::D)->isVisible());

    // From 1920 px both banks are shown side by side.
    s.window.resize(MainWindow::kDualBankMinimumWidth, 1080);
    QVERIFY(s.window.dualBankShown());
    QVERIFY(s.window.bankPanel(BankId::A)->isVisible());
    QVERIFY(s.window.bankPanel(BankId::D)->isVisible());

    // Detailed cards force the single-bank layout even at that width.
    s.window.setDensity(Density::Detailed);
    QVERIFY(!s.window.dualBankShown());
    s.window.setDensity(Density::Compact);
    QVERIFY(s.window.dualBankShown());

    // The user can override in both directions.
    s.window.setBankLayout(BankLayout::Single);
    QVERIFY(!s.window.dualBankShown());
    s.window.resize(1500, 900);
    s.window.setBankLayout(BankLayout::Dual);
    QVERIFY(s.window.dualBankShown());
}

void GuiTest::controlWheelChangesDensityOnly() {
    Session s;
    selectLibraryRows(s.window.libraryPanel(), {"Bass"});
    s.window.addToBankAAction->trigger();
    BankView* view = s.window.bankPanel(BankId::A)->view();
    QVERIFY(s.window.density() == Density::Normal);

    const auto wheel = [&](int delta, Qt::KeyboardModifiers modifiers) {
        const QPointF position(40, 40);
        QWheelEvent event(position, view->viewport()->mapToGlobal(position), QPoint(), QPoint(0, delta),
                          Qt::NoButton, modifiers, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(view->viewport(), &event);
    };

    wheel(120, Qt::ControlModifier);
    QVERIFY(s.window.density() == Density::Detailed);
    wheel(120, Qt::ControlModifier); // clamps at the most detailed level
    QVERIFY(s.window.density() == Density::Detailed);
    wheel(-120, Qt::ControlModifier);
    wheel(-120, Qt::ControlModifier);
    QVERIFY(s.window.density() == Density::Compact);

    wheel(-120, Qt::NoModifier); // plain wheel scrolls; density stays
    QVERIFY(s.window.density() == Density::Compact);

    // No wheel movement touched stored data.
    QCOMPARE(nameAt(s.window, BankId::A, 0), QStringLiteral("Bass"));
    QCOMPARE(s.window.controller().undoStack().size(), std::size_t{1});
}

void GuiTest::capacityWarningAppearsOverBudget() {
    Session s(false);
    TempDir dir;
    for (int i = 0; i < 25; ++i) {
        const std::string name = "Big" + std::to_string(i);
        dir.write(name + ".KA1", makeSingle(name, {{true}, {true}, {true}, {true}, {true}, {true}}));
    }
    s.window.controller().importBlocking({qpath(dir.path())});
    BankPanel* bankA = s.window.bankPanel(BankId::A);
    QVERIFY(bankA->capacityWarning()->isHidden());

    s.window.libraryPanel()->view()->setFocus();
    s.window.libraryPanel()->view()->selectAll();
    s.window.addToBankAAction->trigger();

    // 25 x 5434 bytes exceed 131072. Allowed, and flagged as a warning (Q3).
    QCOMPARE(s.window.controller().workspace().occupiedCount(BankId::A), 25);
    QVERIFY(!bankA->capacityWarning()->isHidden());
    QVERIFY(bankA->capacityWarning()->text().contains(QStringLiteral("not been verified")));

    s.window.undoAction->trigger();
    QVERIFY(bankA->capacityWarning()->isHidden());
}

void GuiTest::exportWritesExactBytesAndNeverOverwrites() {
    Session s;
    TempDir out;
    const LibraryPanel* library = s.window.libraryPanel();
    const PresetPtr pad = library->proxy()->presetAt(library->proxy()->index(rowOf(library, "WarmPad"), 0));
    const QString target = qpath(out.path() / "WarmPad.KA1");

    QVERIFY(s.window.controller().exportToFile(pad, target).ok());
    QCOMPARE(k5000::test::readAll(out.path() / "WarmPad.KA1"), s.corpus.padPayload);

    // A second export to the same name is refused and the file is unchanged.
    const ExportResult second = s.window.controller().exportToFile(pad, target);
    QVERIFY(second.outcome == ExportOutcome::TargetExists);
    QCOMPARE(k5000::test::readAll(out.path() / "WarmPad.KA1"), s.corpus.padPayload);

    // Batch export from bank slots uses the A001_ prefix.
    selectLibraryRows(s.window.libraryPanel(), {"Bass", "Choir"});
    s.window.addToBankAAction->trigger();
    std::vector<ExportItem> items;
    for (int slot = 0; slot < 2; ++slot) {
        const PresetPtr& preset = s.window.controller().workspace().at({BankId::A, slot});
        items.push_back({preset, suggestedFileName(*preset, SlotRef{BankId::A, slot})});
    }
    const auto results = s.window.controller().exportToDirectory(items, qpath(out.path()));
    QVERIFY(results[0].ok() && results[1].ok());
    QVERIFY(std::filesystem::exists(out.path() / "A001_Bass.KA1"));
    QVERIFY(std::filesystem::exists(out.path() / "A002_Choir.KA1"));
    // The sources were only read.
    QCOMPARE(k5000::test::readAll(s.corpus.dir.path() / "WarmPad.KA1"), s.corpus.padPayload);
}

namespace {

/// Answers the window's questions instead of a user, and records them.
struct ScriptedPrompts {
    QList<UnsavedChoice> unsavedAnswers;
    QString saveAsAnswer;
    int unsavedAsked = 0;
    QString reportSummary;
    QStringList reportProblems;
    int reports = 0;

    void attach(MainWindow& window) {
        window.unsavedChangesPrompt = [this] {
            ++unsavedAsked;
            return unsavedAnswers.isEmpty() ? UnsavedChoice::Cancel : unsavedAnswers.takeFirst();
        };
        window.saveAsPrompt = [this] { return saveAsAnswer; };
        window.openProblemsReport = [this](const QString& summary, const QStringList& problems) {
            ++reports;
            reportSummary = summary;
            reportProblems = problems;
        };
    }
};

} // namespace

void GuiTest::banksEAndFNeedTheMe1AndSurviveAProject() {
    Session s(false);
    s.window.controller().importBlocking(s.corpus.inputs());
    s.window.setBankLayout(BankLayout::Single);
    QVERIFY(!s.window.me1Enabled());
    QVERIFY(!s.window.addToBankEAction->isVisible());
    s.window.showBank(BankId::E); // not available: falls back to A
    QVERIFY(s.window.bankPanel(BankId::A)->isVisible());
    QVERIFY(!s.window.bankPanel(BankId::E)->isVisible());

    s.window.me1Action->trigger();
    QVERIFY(s.window.me1Enabled());
    selectLibraryRows(s.window.libraryPanel(), {"Bass"});
    QVERIFY(s.window.addToBankEAction->isEnabled());
    s.window.addToBankEAction->trigger();
    QCOMPARE(nameAt(s.window, BankId::E, 0), QStringLiteral("Bass"));
    s.window.showBank(BankId::E);
    QVERIFY(s.window.bankPanel(BankId::E)->isVisible());
    QVERIFY(!s.window.bankPanel(BankId::A)->isVisible());

    // Dual layout shows the pair the bank belongs to.
    s.window.setBankLayout(BankLayout::Dual);
    QVERIFY(s.window.bankPanel(BankId::E)->isVisible());
    QVERIFY(s.window.bankPanel(BankId::F)->isVisible());
    QVERIFY(!s.window.bankPanel(BankId::A)->isVisible());

    // E and F cannot be hidden while they hold a preset.
    s.window.me1Action->trigger();
    QVERIFY(s.window.me1Enabled());

    // A saved project reopens with the ME-1 banks on and the preset in E.
    ScriptedPrompts prompts;
    prompts.attach(s.window);
    const QString file = qpath(s.corpus.dir.path() / "me1.k5kproj");
    QVERIFY(s.window.saveProjectTo(file));
    MainWindow other;
    ScriptedPrompts otherPrompts;
    otherPrompts.attach(other);
    QVERIFY(other.openProjectFile(file));
    QVERIFY(other.me1Enabled());
    QCOMPARE(nameAt(other, BankId::E, 0), QStringLiteral("Bass"));

    // Emptied, the banks can be switched off again.
    selectSlots(s.window.bankPanel(BankId::E), {0});
    s.window.clearAction->trigger();
    s.window.me1Action->trigger();
    QVERIFY(!s.window.me1Enabled());
    QVERIFY(!s.window.bankPanel(BankId::E)->isVisible());

    // An Undo that puts the preset back into E brings the banks back too.
    s.window.undoAction->trigger();
    QCOMPARE(nameAt(s.window, BankId::E, 0), QStringLiteral("Bass"));
    QVERIFY(s.window.me1Enabled());
}

namespace {

std::vector<std::uint8_t> makeKca(int firstInstrument) {
    std::vector<std::uint8_t> bank;
    for (int i = 0; i < 64; ++i) {
        std::vector<std::uint8_t> m(103, 0x10);
        const std::string name = "Multi" + std::to_string(i);
        for (std::size_t c = 0; c < 8; ++c) {
            m[39 + c] = c < name.size() ? static_cast<std::uint8_t>(name[c]) : ' ';
        }
        m[48] = 0x0F;
        for (std::size_t sec = 0; sec < 4; ++sec) {
            const int number = firstInstrument + static_cast<int>(sec);
            m[55 + 12 * sec] = static_cast<std::uint8_t>(number >> 7);
            m[56 + 12 * sec] = static_cast<std::uint8_t>(number & 0x7F);
        }
        m[0] = kc1::computeChecksum(m).value();
        bank.insert(bank.end(), m.begin(), m.end());
    }
    return bank;
}

} // namespace

void GuiTest::multisShowWhatEachSectionPlays() {
    Session s;
    TempDir dir;
    // Sections 1..4 of every Multi refer to A001..A004.
    const auto kca = dir.write("MULTI.KCA", makeKca(256));
    s.window.multiFilesPrompt = [&] { return QStringList{qpath(kca)}; };
    QVERIFY(!s.window.closeMultisAction->isEnabled());
    s.window.openMultisAction->trigger();
    QVERIFY(s.window.destination() == MainWindow::Destination::Multis);
    QTableWidget* table = s.window.multisPanel()->table();
    QCOMPARE(table->rowCount(), 64);
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("Multi0"));
    QVERIFY(table->item(0, 4)->text().startsWith(QStringLiteral("A001")));
    QVERIFY(table->item(0, 4)->text().contains(QStringLiteral("empty")));

    // Placing presets changes what the sections play, and says so.
    selectLibraryRows(s.window.libraryPanel(), {"Bass"});
    s.window.addToBankAAction->trigger();
    QCOMPARE(table->item(0, 4)->text(), QStringLiteral("A001 Bass"));
    QVERIFY(s.window.statusBar()->currentMessage().contains(QStringLiteral("Multi")));
    QVERIFY(s.window.multisPanel()->summary()->text().contains(QStringLiteral("192 active section")));

    s.window.closeMultisAction->trigger();
    QCOMPARE(table->rowCount(), 0);
}

void GuiTest::bankWritingIsOffUntilEnabledAndWritesNewFiles() {
    Session s;
    TempDir out;
    selectLibraryRows(s.window.libraryPanel(), {"Bass", "Lead"});
    s.window.addToBankAAction->trigger();
    selectSlots(s.window.bankPanel(BankId::A), {0});
    QVERIFY(!s.window.controller().bankWritingEnabled());
    QVERIFY(!s.window.saveBankKaaAction->isEnabled());
    QVERIFY(!s.window.exportSlotSyxAction->isEnabled());
    QVERIFY(!s.window.controller().saveBankAsKaa(BankId::A, qpath(out.path() / "X.KAA")).ok());

    s.window.enableBankWritingAction->trigger();
    QVERIFY(s.window.saveBankKaaAction->isEnabled());
    QVERIFY(s.window.exportSlotSyxAction->isEnabled());
    QStringList suggestions;
    s.window.newFilePrompt = [&](const QString&, const QString& suggestion, const QString&, const QString&) {
        suggestions << suggestion;
        return qpath(out.path() / suggestion.toStdString());
    };
    s.window.saveBankKaaAction->trigger();
    s.window.channelPrompt = [](int) { return std::optional<int>(5); };
    s.window.sysexChannelAction->trigger();
    QCOMPARE(int{s.window.controller().sysexChannel()}, 4);
    s.window.saveBankSyxAction->trigger();
    s.window.exportSlotSyxAction->trigger();
    QCOMPARE(suggestions, (QStringList{QStringLiteral("BANKA.KAA"), QStringLiteral("BANKA.SYX"),
                                       QStringLiteral("A001_Bass.SYX")}));

    const auto kaaBytes = k5000::test::readAll(out.path() / "BANKA.KAA");
    const auto parsed = kaa::parseBank(kaaBytes);
    QCOMPARE(parsed.bank.occupiedSlotCount(), 2);
    const auto syx = k5000::test::readAll(out.path() / "BANKA.SYX");
    QCOMPARE(int{syx[2]}, 4); // unit channel 5
    QCOMPARE(sysex::decodeSingles(syx).singles.size(), std::size_t{2});
    const auto one = sysex::decodeSingles(k5000::test::readAll(out.path() / "A001_Bass.SYX"));
    QCOMPARE(one.singles.size(), std::size_t{1});
    QCOMPARE(one.singles[0].single.trimmedName(), std::string("Bass"));
    QVERIFY(s.window.statusBar()->currentMessage().contains(QStringLiteral("Experimental")));

    // A bank holding a damaged preset is not written.
    selectLibraryRows(s.window.libraryPanel(), {"BadSum"});
    s.window.addToBankDAction->trigger();
    QVERIFY(!s.window.controller().saveBankAsKaa(BankId::D, qpath(out.path() / "D.KAA")).ok());
    QVERIFY(!std::filesystem::exists(out.path() / "D.KAA"));
}

void GuiTest::anImageIsBuiltFromTheWorkspaceBanks() {
    Session s;
    selectLibraryRows(s.window.libraryPanel(), {"Bass"});
    s.window.addToBankAAction->trigger();
    selectLibraryRows(s.window.libraryPanel(), {"Lead"});
    s.window.addToBankDAction->trigger();
    QVERIFY(!s.window.imageFromWorkspaceAction->isEnabled());
    s.window.enableBankWritingAction->trigger();
    QVERIFY(s.window.imageFromWorkspaceAction->isEnabled());
    s.window.imageFromWorkspaceAction->trigger();
    QVERIFY(s.window.destination() == MainWindow::Destination::DiskImages);
    const library::OpenedImage* image = s.window.controller().diskImage();
    QVERIFY(image != nullptr);
    QStringList names;
    for (const auto& file : image->image.files) {
        names << QString::fromStdString(file.name);
    }
    QCOMPARE(names, (QStringList{QStringLiteral("BANKA.KAA"), QStringLiteral("BANKD.KAA")}));
    QVERIFY(s.window.controller().imageModified());
    // Each file is a bank holding the workspace's preset.
    const auto bytes = fat12::readFile(image->bytes, image->image.files[1]);
    QVERIFY(bytes.has_value());
    const auto bank = kaa::parseBank(*bytes);
    const auto x = kaa::extractAll(bank.bank, *bytes);
    QCOMPARE(x.patches.size(), std::size_t{1});
    QCOMPARE(x.patches[0].single.trimmedName(), std::string("Lead"));
}

void GuiTest::projectSavesAndReopensTheSession() {
    Session s;
    ScriptedPrompts prompts;
    prompts.attach(s.window);
    QVERIFY(s.window.controller().isModified()); // the import is unsaved work
    QVERIFY(s.window.isWindowModified());
    QVERIFY(s.window.windowTitle().startsWith(QStringLiteral("Untitled")));

    selectLibraryRows(s.window.libraryPanel(), {"Bass", "Lead"});
    s.window.addToBankAAction->trigger();
    selectLibraryRows(s.window.libraryPanel(), {"Organ"});
    s.window.addToBankDAction->trigger();
    s.window.setDensity(Density::Compact);

    const QString file = qpath(s.corpus.dir.path() / "session.k5kproj");
    QVERIFY(s.window.saveProjectTo(file));
    QVERIFY(!s.window.controller().isModified());
    QVERIFY(!s.window.isWindowModified());
    QVERIFY(s.window.windowTitle().startsWith(QStringLiteral("session.k5kproj")));
    QCOMPARE(s.window.recentProjects().first(), QFileInfo(file).absoluteFilePath());

    // A fresh window opens it into the same state.
    MainWindow other;
    ScriptedPrompts otherPrompts;
    otherPrompts.attach(other);
    QVERIFY(other.openProjectFile(file));
    QCOMPARE(otherPrompts.reports, 0); // nothing missing
    QCOMPARE(other.libraryPanel()->model()->rowCount(), 8);
    QCOMPARE(nameAt(other, BankId::A, 0), QStringLiteral("Bass"));
    QCOMPARE(nameAt(other, BankId::A, 1), QStringLiteral("Lead"));
    QCOMPARE(nameAt(other, BankId::D, 0), QStringLiteral("Organ"));
    QVERIFY(other.density() == Density::Compact);
    QVERIFY(!other.controller().isModified());
    QVERIFY(!other.controller().undoStack().canUndo()); // history starts afresh
    QCOMPARE(other.controller().projectPath(), file);

    // Ctrl+S saves to the same file without asking where.
    selectLibraryRows(other.libraryPanel(), {"Choir"});
    other.addToBankAAction->trigger();
    QVERIFY(other.controller().isModified());
    prompts.saveAsAnswer.clear();
    other.saveProjectAction->trigger();
    QVERIFY(!other.controller().isModified());
}

void GuiTest::unsavedChangesAreOfferedBeforeTheyAreLost() {
    Session s;
    ScriptedPrompts prompts;
    prompts.attach(s.window);
    QVERIFY(s.window.controller().isModified());

    // Cancel: nothing happens.
    prompts.unsavedAnswers = {UnsavedChoice::Cancel};
    QVERIFY(!s.window.newProject());
    QCOMPARE(prompts.unsavedAsked, 1);
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 8);

    // Save, but the save dialog is cancelled: still nothing happens.
    prompts.unsavedAnswers = {UnsavedChoice::Save};
    prompts.saveAsAnswer.clear();
    QVERIFY(!s.window.newProject());
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 8);

    // Save with a name: saved, then a new empty session.
    TempDir out;
    prompts.unsavedAnswers = {UnsavedChoice::Save};
    prompts.saveAsAnswer = qpath(out.path() / "kept"); // the extension is added
    QVERIFY(s.window.newProject());
    QVERIFY(std::filesystem::exists(out.path() / "kept.k5kproj"));
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 0);
    QVERIFY(s.window.controller().projectPath().isEmpty());
    QVERIFY(!s.window.controller().isModified());

    // Nothing to lose: no question at all.
    const int asked = prompts.unsavedAsked;
    QVERIFY(s.window.newProject());
    QCOMPARE(prompts.unsavedAsked, asked);

    // Discard: work is dropped, files are not touched.
    s.window.controller().importBlocking(s.corpus.inputs());
    prompts.unsavedAnswers = {UnsavedChoice::Discard};
    QVERIFY(s.window.newProject());
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 0);
    QVERIFY(std::filesystem::exists(s.corpus.dir.path() / "BANK.KAA"));

    // Closing the window asks the same question.
    s.window.controller().importBlocking(s.corpus.inputs());
    prompts.unsavedAnswers = {UnsavedChoice::Cancel};
    QVERIFY(!s.window.close());
    QVERIFY(s.window.isVisible());
    prompts.unsavedAnswers = {UnsavedChoice::Discard};
    QVERIFY(s.window.close());
}

void GuiTest::undoBackToTheSavedPointIsUnmodified() {
    Session s;
    ScriptedPrompts prompts;
    prompts.attach(s.window);
    TempDir out;
    QVERIFY(s.window.saveProjectTo(qpath(out.path() / "p.k5kproj")));

    selectLibraryRows(s.window.libraryPanel(), {"Bass"});
    s.window.addToBankAAction->trigger();
    QVERIFY(s.window.isWindowModified());
    s.window.undoAction->trigger();
    QVERIFY(!s.window.isWindowModified());
    s.window.redoAction->trigger();
    QVERIFY(s.window.isWindowModified());
}

void GuiTest::missingSourcesOpenAsPlaceholders() {
    Session s;
    ScriptedPrompts prompts;
    prompts.attach(s.window);
    selectLibraryRows(s.window.libraryPanel(), {"Lead", "Bass"});
    s.window.addToBankAAction->trigger(); // A001 Bass, A002 Lead (name order)
    const QString file = qpath(s.corpus.dir.path() / "p.k5kproj");
    QVERIFY(s.window.saveProjectTo(file));
    std::filesystem::remove(s.corpus.dir.path() / "Lead.KA1");

    MainWindow other;
    ScriptedPrompts otherPrompts;
    otherPrompts.attach(other);
    QVERIFY(other.openProjectFile(file)); // opens despite the missing file
    QCOMPARE(otherPrompts.reports, 1);
    QVERIFY(otherPrompts.reportSummary.contains(QStringLiteral("1 missing")));
    QCOMPARE(otherPrompts.reportProblems.size(), 1);
    QVERIFY(otherPrompts.reportProblems.first().contains(QStringLiteral("Lead.KA1")));

    // Still in its slot, marked, and not usable.
    QCOMPARE(nameAt(other, BankId::A, 1), QStringLiteral("Lead"));
    BankModel* bankA = other.bankPanel(BankId::A)->model();
    QVERIFY(
        bankA->index(1).data(BankModel::SourceRole).toString().startsWith(QStringLiteral("SOURCE MISSING")));
    QVERIFY(bankA->index(1).data(BankModel::ProblemRole).toBool());
    LibraryPanel* library = other.libraryPanel();
    const int row = rowOf(library, QStringLiteral("Lead"));
    QCOMPARE(library->proxy()->index(row, LibraryModel::StatusColumn).data().toString(),
             QStringLiteral("Source missing"));
    selectLibraryRows(library, {"Lead"});
    QVERIFY(!other.addToBankDAction->isEnabled());
    QVERIFY(!other.exportAction->isEnabled());
    QVERIFY(other.inspector()
                ->value(QStringLiteral("Source state"))
                .startsWith(QStringLiteral("source missing")));
    QCOMPARE(other.inspector()->value(QStringLiteral("Checksum")), QStringLiteral("\u2014"));

    // Exporting it from the bank is refused with a reason.
    TempDir out;
    const ExportResult result = other.controller().exportToFile(
        other.controller().workspace().at({BankId::A, 1}), qpath(out.path() / "L.KA1"));
    QVERIFY(result.outcome == ExportOutcome::NotExportable);
    QVERIFY(!std::filesystem::exists(out.path() / "L.KA1"));

    // It can still be moved within the bank, and the move is undoable.
    QVERIFY(other.controller().moveSlots({{BankId::A, 1}}, {BankId::A, 50}));
    QCOMPARE(nameAt(other, BankId::A, 50), QStringLiteral("Lead"));
}

void GuiTest::aProjectThatCannotBeReadLeavesTheSessionAlone() {
    Session s;
    ScriptedPrompts prompts;
    prompts.attach(s.window);
    selectLibraryRows(s.window.libraryPanel(), {"Bass"});
    s.window.addToBankAAction->trigger();
    TempDir dir;
    const auto bad = dir.write("broken.k5kproj", {'{', '"', 'f'});

    prompts.unsavedAnswers = {UnsavedChoice::Discard};
    QVERIFY(!s.window.openProjectFile(qpath(bad)));
    QCOMPARE(prompts.reports, 1);
    QVERIFY(prompts.reportSummary.contains(QStringLiteral("not valid JSON")));
    // The session that was there is still there.
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 8);
    QCOMPARE(nameAt(s.window, BankId::A, 0), QStringLiteral("Bass"));
    QVERIFY(s.window.controller().undoStack().canUndo());
}

void GuiTest::deleteInTheLibraryRemovesFromTheListOnly() {
    Session s;
    LibraryPanel* library = s.window.libraryPanel();
    selectLibraryRows(library, {"Lead", "Choir"});
    QCOMPARE(s.window.clearAction->text(), QStringLiteral("Remove from &Library"));
    QTest::keyClick(library->view(), Qt::Key_Delete);
    QCOMPARE(library->model()->rowCount(), 6);
    QCOMPARE(rowOf(library, QStringLiteral("Lead")), -1);
    QVERIFY(std::filesystem::exists(s.corpus.dir.path() / "Lead.KA1")); // never the file

    s.window.undoAction->trigger();
    QCOMPARE(library->model()->rowCount(), 8);
    QVERIFY(rowOf(library, QStringLiteral("Lead")) >= 0);

    // A preset that is placed in a bank stays, and so does the rest of the request.
    selectLibraryRows(library, {"Bass"});
    s.window.addToBankAAction->trigger();
    selectLibraryRows(library, {"Bass", "Lead"});
    QSignalSpy messages(&s.window.controller(), &AppController::statusMessage);
    s.window.clearAction->trigger();
    QCOMPARE(library->model()->rowCount(), 8);
    QVERIFY(messages.last().first().toString().contains(QStringLiteral("A001")));

    // In a bank, Delete still clears slots.
    selectSlots(s.window.bankPanel(BankId::A), {0});
    QCOMPARE(s.window.clearAction->text(), QStringLiteral("C&lear Slots"));
}

void GuiTest::aProjectIsNotSavedOverAPresetFile() {
    Session s;
    const auto lead = s.corpus.dir.path() / "Lead.KA1";
    const auto before = k5000::test::readAll(lead);
    QVERIFY(!s.window.saveProjectTo(qpath(lead)));
    QCOMPARE(k5000::test::readAll(lead), before);
    QVERIFY(s.window.controller().projectPath().isEmpty());
    QVERIFY(s.window.controller().isModified());
}

void GuiTest::aCopyCannotOutliveItsLibraryEntry() {
    // Review P1: remove -> undo -> copy -> redo -> paste put a preset in a bank
    // that the Library no longer had, and the next save silently lost it.
    Session s;
    LibraryPanel* library = s.window.libraryPanel();
    selectLibraryRows(library, {"Lead"});
    s.window.clearAction->trigger(); // remove from the Library
    s.window.undoAction->trigger();
    selectLibraryRows(library, {"Lead"});
    s.window.copyAction->trigger();
    QVERIFY(s.window.controller().canPaste());
    s.window.redoAction->trigger(); // Lead leaves the Library again
    QVERIFY(!s.window.controller().canPaste());

    QVERIFY(!s.window.controller().paste({BankId::A, 0}));
    QVERIFY(nameAt(s.window, BankId::A, 0).isEmpty());
    // And placing a preset the Library does not hold is refused as such.
    const PresetPtr lead = std::make_shared<const Preset>(*s.window.controller().library().presets().front());
    QVERIFY(!s.window.controller().placeAt({lead}, {BankId::A, 1}));
}

void GuiTest::cancellingCloseKeepsAnImportRunning() {
    // Review P3: the import was cancelled before the user was asked, so
    // answering Cancel kept the window but lost the import.
    Session s(false);
    ScriptedPrompts prompts;
    prompts.attach(s.window);
    s.window.controller().importBlocking({qpath(s.corpus.dir.path() / "Lead.KA1")}); // something unsaved
    QSignalSpy finished(&s.window.controller(), &AppController::importFinished);
    s.window.controller().startImport(s.corpus.inputs());
    prompts.unsavedAnswers = {UnsavedChoice::Cancel};
    QVERIFY(!s.window.close());
    QVERIFY(finished.wait(10000));
    const auto summary = finished.first().first().value<ImportSummary>();
    QVERIFY(!summary.cancelled);
    QCOMPARE(summary.presetsAdded, 7); // everything except Lead, which was already there

    // Opening or starting anew during an import says why it cannot.
    s.window.controller().startImport({qpath(s.corpus.dir.path())});
    QVERIFY(!s.window.openProjectFile(qpath(s.corpus.dir.path() / "none.k5kproj")));
    QVERIFY(prompts.reportSummary.contains(QStringLiteral("import")));
    QVERIFY(finished.wait(10000));
}

void GuiTest::diskImageOpensReadOnlyAndExtracts() {
    Session s(false);
    TempDir dir;
    const auto bank = k5000::test::patternBytes(134660, 1);
    const auto single = k5000::test::patternBytes(1060, 2);
    auto built =
        k5000::test::makeImage({{"BANKA.KAA", bank, {}}, {"BASS.KA1", single, {}}, {"BAD.KA1", single, {}}});
    const auto badStart = static_cast<std::uint16_t>(built.bytes[built.entryOffsets[2] + 26] |
                                                     (built.bytes[built.entryOffsets[2] + 27] << 8));
    k5000::test::setFat(built.bytes, badStart, badStart); // a loop
    const auto img = dir.write("DISK.IMG", built.bytes);

    QVERIFY(!s.window.extractAllAction->isEnabled());
    QVERIFY(s.window.controller().openDiskImage(qpath(img)));
    s.window.showDestination(MainWindow::Destination::DiskImages);
    DiskImagePanel* panel = s.window.diskImagePanel();
    QCOMPARE(panel->table()->rowCount(), 3);
    QCOMPARE(panel->table()->item(0, 0)->text(), QStringLiteral("BANKA.KAA"));
    QCOMPARE(panel->table()->item(0, 2)->text(), QStringLiteral("264"));
    QCOMPARE(panel->table()->item(2, 5)->text(), QStringLiteral("Malformed"));
    QVERIFY(panel->summary()->text().contains(QStringLiteral("K5000")));
    QVERIFY(s.window.extractAllAction->isEnabled());
    QVERIFY(!s.window.extractSelectedAction->isEnabled()); // nothing selected yet

    // Selected files only.
    TempDir out;
    panel->table()->selectRow(1);
    QVERIFY(s.window.extractSelectedAction->isEnabled());
    s.window.extractDirectoryPrompt = [&out] { return qpath(out.path()); };
    QStringList refused;
    s.window.extractionReport = [&refused](const QString&, const QStringList& details) { refused = details; };
    s.window.extractSelectedAction->trigger();
    QCOMPARE(k5000::test::readAll(out.path() / "BASS.KA1"), single);
    QVERIFY(!std::filesystem::exists(out.path() / "BANKA.KAA"));
    QVERIFY(refused.isEmpty());

    // Extract All: the broken file is reported, the existing one is not replaced.
    s.window.extractAllAction->trigger();
    QCOMPARE(k5000::test::readAll(out.path() / "BANKA.KAA"), bank);
    QCOMPARE(refused.size(), 2);
    QVERIFY(refused.join(QLatin1Char('\n'))
                .contains(QStringLiteral("BASS.KA1: a file with this name already exists")));
    QVERIFY(refused.join(QLatin1Char('\n')).contains(QStringLiteral("BAD.KA1")));
    QVERIFY(!std::filesystem::exists(out.path() / "BAD.KA1"));

    // The image file was only read.
    QCOMPARE(k5000::test::readAll(img), built.bytes);

    s.window.closeImageAction->trigger();
    QCOMPARE(panel->table()->rowCount(), 0);
    QVERIFY(!s.window.extractAllAction->isEnabled());
}

void GuiTest::deepExtractImportsTheImagesPresetsFromExtractedFiles() {
    Session s(false);
    TempDir dir;
    const auto bank =
        makeBank({{0, makeSingle("Organ", {{false}}), 0, {}}, {5, makeSingle("Bell", {{true}}), 0, {}}});
    const auto single = makeSingle("Solo", {{false}});
    const auto other = k5000::test::patternBytes(300, 7);
    const auto built = k5000::test::makeImage(
        {{"BANKA.KAA", bank.bytes, {}}, {"SOLO.KA1", single, {}}, {"README.TXT", other, {}}});
    const auto img = dir.write("DISK.IMG", built.bytes);
    const auto imageBefore = k5000::test::readAll(img);

    QVERIFY(!s.window.deepExtractAction->isEnabled());
    QVERIFY(s.window.controller().openDiskImage(qpath(img)));
    QVERIFY(s.window.deepExtractAction->isEnabled());

    TempDir out;
    s.window.extractDirectoryPrompt = [&out] { return qpath(out.path()); };
    s.window.extractionReport = [](const QString&, const QStringList&) {};
    QSignalSpy finished(&s.window.controller(), &AppController::importFinished);
    s.window.deepExtractAction->trigger();
    QVERIFY(finished.wait(5000));

    // Every file was copied out; only the K5000 files were imported.
    QCOMPARE(k5000::test::readAll(out.path() / "BANKA.KAA"), bank.bytes);
    QCOMPARE(k5000::test::readAll(out.path() / "SOLO.KA1"), single);
    QVERIFY(std::filesystem::exists(out.path() / "README.TXT"));
    const LibraryPanel* library = s.window.libraryPanel();
    QCOMPARE(library->model()->rowCount(), 3);
    for (const char* name : {"Organ", "Bell", "Solo"}) {
        const int row = rowOf(library, QString::fromLatin1(name));
        QVERIFY2(row >= 0, name);
        const PresetPtr preset = library->proxy()->presetAt(library->proxy()->index(row, 0));
        // The Library refers to the extracted file, not into the image.
        QCOMPARE(qpath(preset->sourceFile.parent_path()), qpath(out.path()));
    }
    // The image itself was only read.
    QCOMPARE(k5000::test::readAll(img), imageBefore);
}

void GuiTest::aDamagedImageIsShownAndKeepsThePreviousOne() {
    Session s(false);
    TempDir dir;
    const auto good = dir.write(
        "GOOD.IMG", k5000::test::makeImage({{"A.KA1", k5000::test::patternBytes(10, 1), {}}}).bytes);
    const auto bad = dir.write("BAD.IMG", std::vector<std::uint8_t>(1000, 0));
    QVERIFY(s.window.controller().openDiskImage(qpath(good)));
    QSignalSpy messages(&s.window.controller(), &AppController::statusMessage);
    QVERIFY(!s.window.controller().openDiskImage(qpath(bad)));
    QVERIFY(messages.last().first().toString().contains(QStringLiteral("1.44 MB")));
    QCOMPARE(s.window.diskImagePanel()->table()->rowCount(), 1); // GOOD.IMG is still shown
}

namespace {

struct ImagePrompts {
    QStringList addAnswer;
    QString replaceAnswer;
    QStringList nameAnswers;
    QStringList nameReasons;
    QString saveAnswer;
    QList<UnsavedChoice> unsavedAnswers;
    int unsavedAsked = 0;
    QString report;

    void attach(MainWindow& window) {
        window.addToImagePrompt = [this] { return addAnswer; };
        window.replaceInImagePrompt = [this] { return replaceAnswer; };
        window.imageNamePrompt = [this](const QString&, const QString& reason) {
            nameReasons << reason;
            return nameAnswers.isEmpty() ? QString() : nameAnswers.takeFirst();
        };
        window.saveImageAsPrompt = [this] { return saveAnswer; };
        window.unsavedImagePrompt = [this] {
            ++unsavedAsked;
            return unsavedAnswers.isEmpty() ? UnsavedChoice::Cancel : unsavedAnswers.takeFirst();
        };
        window.extractionReport = [this](const QString& summary, const QStringList&) { report = summary; };
    }
};

QStringList imageNames(MainWindow& window) {
    QStringList names;
    if (const library::OpenedImage* opened = window.controller().diskImage()) {
        for (const fat12::FileEntry& f : opened->image.files) {
            names << QString::fromStdString(f.name);
        }
    }
    return names;
}

void selectImageRows(MainWindow& window, const QList<int>& rows) {
    QTableWidget* table = window.diskImagePanel()->table();
    table->clearSelection();
    for (const int row : rows) {
        table->selectionModel()->select(table->model()->index(row, 0),
                                        QItemSelectionModel::Select | QItemSelectionModel::Rows);
    }
}

} // namespace

void GuiTest::aNewImageIsBuiltEditedAndSavedAsANewFile() {
    Session s(false);
    ImagePrompts prompts;
    prompts.attach(s.window);
    TempDir dir;
    const auto bank = k5000::test::patternBytes(134660, 1);
    const auto bankFile = dir.write("Bank A.kaa", bank); // not a valid 8.3 name
    const auto lead = dir.write("lead.ka1", k5000::test::patternBytes(168, 2));
    const auto other = dir.write("other.ka1", k5000::test::patternBytes(300, 3));

    QVERIFY(!s.window.addToImageAction->isEnabled());
    s.window.newImageAction->trigger();
    QVERIFY(s.window.destination() == MainWindow::Destination::DiskImages);
    QVERIFY(s.window.addToImageAction->isEnabled());
    QCOMPARE(imageNames(s.window).size(), 0);

    // The bank file's name needs an 8.3 replacement; the user gives BANKA.KAA.
    prompts.addAnswer = {qpath(bankFile), qpath(lead)};
    prompts.nameAnswers = {QStringLiteral("banka.kaa")};
    s.window.addToImageAction->trigger();
    QCOMPARE(prompts.nameReasons.size(), 1);
    QVERIFY(prompts.nameReasons.first().contains(QStringLiteral("Bank A.kaa")));
    QCOMPARE(imageNames(s.window), QStringList({"BANKA.KAA", "LEAD.KA1"}));
    QVERIFY(s.window.controller().imageModified());
    QVERIFY(s.window.diskImagePanel()->findChild<QLabel*>()->text().contains(QStringLiteral("unsaved")));

    // Adding a second file with a taken name is refused, nothing replaced -
    // and when several are added, every refusal is reported together.
    s.window.controller().addFileToImage(qpath(other), QStringLiteral("LEAD.KA1"));
    QCOMPARE(imageNames(s.window).size(), 2);
    const auto lead2 = dir.write("again/lead.ka1", k5000::test::patternBytes(10, 5));
    prompts.report.clear();
    QCOMPARE(s.window.addFilesToImage({qpath(lead2), qpath(dir.path() / "missing.ka1")}), 0);
    QVERIFY(prompts.report.contains(QStringLiteral("0 of 2 files")));

    // Rename, replace and remove act on the selected row.
    selectImageRows(s.window, {1});
    QVERIFY(s.window.renameInImageAction->isEnabled());
    prompts.nameAnswers = {QStringLiteral("SOLO.KA1")};
    s.window.renameInImageAction->trigger();
    QCOMPARE(imageNames(s.window), QStringList({"BANKA.KAA", "SOLO.KA1"}));
    selectImageRows(s.window, {1});
    prompts.replaceAnswer = qpath(other);
    s.window.replaceInImageAction->trigger();
    selectImageRows(s.window, {0, 1});
    QVERIFY(!s.window.renameInImageAction->isEnabled()); // two selected
    QVERIFY(s.window.removeFromImageAction->isEnabled());

    // Writing images is experimental: off until switched on (decision Q4).
    QVERIFY(!s.window.saveImageAsAction->isEnabled());
    QVERIFY(!s.window.controller().saveDiskImageAs(qpath(dir.path() / "OFF.IMG")).ok());
    QVERIFY(!std::filesystem::exists(dir.path() / "OFF.IMG"));
    s.window.enableImageWritingAction->trigger();
    QVERIFY(s.window.controller().imageWritingEnabled());
    QVERIFY(s.window.saveImageAsAction->isEnabled());

    // Save As: a new file, refused onto an existing one.
    const auto taken = dir.write("TAKEN.IMG", {'x'});
    prompts.saveAnswer = qpath(taken);
    s.window.saveImageAsAction->trigger();
    QVERIFY(prompts.report.contains(QStringLiteral("already exists")));
    QCOMPARE(k5000::test::readAll(taken), std::vector<std::uint8_t>{'x'});
    QVERIFY(s.window.controller().imageModified());

    prompts.saveAnswer = qpath(dir.path() / "GOTEK.IMG");
    s.window.saveImageAsAction->trigger();
    QVERIFY(!s.window.controller().imageModified());

    // What was saved reads back exactly, including the bank file's bytes.
    const library::OpenedImage reopened = library::openImage(dir.path() / "GOTEK.IMG");
    QVERIFY(reopened.usable);
    QVERIFY(reopened.image.validationState == ValidationState::Valid);
    QCOMPARE(reopened.image.files.size(), std::size_t{2});
    QVERIFY(*fat12::readFile(reopened.bytes, reopened.image.files[0]) == bank);
    QVERIFY(*fat12::readFile(reopened.bytes, reopened.image.files[1]) == k5000::test::patternBytes(300, 3));

    // Removing works too, and marks the image modified again.
    selectImageRows(s.window, {0});
    s.window.removeFromImageAction->trigger();
    QCOMPARE(imageNames(s.window), QStringList({"SOLO.KA1"}));
    QVERIFY(s.window.controller().imageModified());

    // Files dropped from the file manager are added the same way.
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(qpath(lead))});
    sendDrop(s.window.diskImagePanel()->table()->viewport(), QPoint(10, 10), &mime);
    QCOMPARE(imageNames(s.window), QStringList({"SOLO.KA1", "LEAD.KA1"}));
}

void GuiTest::aDamagedImageIsReadOnly() {
    Session s(false);
    TempDir dir;
    auto built = k5000::test::makeImage({{"A.KA1", k5000::test::patternBytes(1500, 1), {}}});
    k5000::test::setFat(built.bytes, 3, 0x000);
    const auto img = dir.write("BAD.IMG", built.bytes);
    QVERIFY(s.window.controller().openDiskImage(qpath(img)));
    s.window.showDestination(MainWindow::Destination::DiskImages);
    QVERIFY(!s.window.controller().imageEditable());
    QVERIFY(s.window.controller().imageEditBlocker().contains(QStringLiteral("not edited")));
    QVERIFY(!s.window.addToImageAction->isEnabled());
    QVERIFY(!s.window.saveImageAsAction->isEnabled());
    QVERIFY(s.window.extractAllAction->isEnabled()); // reading still works
    QVERIFY(!s.window.controller().addFileToImage(qpath(img), QStringLiteral("X.KA1")));
    QCOMPARE(k5000::test::readAll(img), built.bytes);
}

void GuiTest::unsavedImageEditsAreOfferedBeforeTheyAreLost() {
    Session s(false);
    ImagePrompts prompts;
    prompts.attach(s.window);
    TempDir dir;
    const auto lead = dir.write("LEAD.KA1", k5000::test::patternBytes(168, 2));
    s.window.newImageAction->trigger();
    QVERIFY(s.window.controller().addFileToImage(qpath(lead), QStringLiteral("LEAD.KA1")));

    prompts.unsavedAnswers = {UnsavedChoice::Cancel};
    s.window.newImageAction->trigger();
    QCOMPARE(prompts.unsavedAsked, 1);
    QCOMPARE(imageNames(s.window), QStringList({"LEAD.KA1"}));

    prompts.unsavedAnswers = {UnsavedChoice::Cancel};
    QVERIFY(!s.window.close());

    // "Save" while writing is off cannot save - and so discards nothing.
    prompts.unsavedAnswers = {UnsavedChoice::Save};
    s.window.newImageAction->trigger();
    QCOMPARE(imageNames(s.window), QStringList({"LEAD.KA1"}));
    QVERIFY(prompts.report.contains(QStringLiteral("turned off")));

    // Save from the question: written as a new file, then the new image.
    s.window.enableImageWritingAction->trigger();
    prompts.unsavedAnswers = {UnsavedChoice::Save};
    prompts.saveAnswer = qpath(dir.path() / "KEPT.IMG");
    s.window.newImageAction->trigger();
    QVERIFY(std::filesystem::exists(dir.path() / "KEPT.IMG"));
    QCOMPARE(imageNames(s.window).size(), 0);

    // Closing an image with unsaved edits asks, and Cancel keeps it
    // (independent review of PR 8: this path was untested).
    QVERIFY(s.window.controller().addFileToImage(qpath(lead), QStringLiteral("LEAD.KA1")));
    prompts.unsavedAnswers = {UnsavedChoice::Cancel};
    s.window.closeImageAction->trigger();
    QVERIFY(s.window.controller().diskImage() != nullptr);
    QCOMPARE(imageNames(s.window), QStringList({"LEAD.KA1"}));
    prompts.unsavedAnswers = {UnsavedChoice::Discard};
    s.window.closeImageAction->trigger();
    QVERIFY(s.window.controller().diskImage() == nullptr);
    s.window.newImageAction->trigger();

    // Nothing unsaved: no question.
    const int asked = prompts.unsavedAsked;
    s.window.closeImageAction->trigger();
    QCOMPARE(prompts.unsavedAsked, asked);
    QVERIFY(s.window.controller().diskImage() == nullptr);
}

void GuiTest::filesDroppedOnASlotAreImportedAndPlacedThere() {
    Session s(false);
    AppController& controller = s.window.controller();
    BankModel* bankA = s.window.bankPanel(BankId::A)->model();
    QSignalSpy finished(&controller, &AppController::importFinished);
    const auto urlsOf = [&](const QStringList& names) {
        QList<QUrl> urls;
        for (const QString& name : names) {
            urls << QUrl::fromLocalFile(qpath(s.corpus.dir.path() / name.toStdString()));
        }
        return urls;
    };

    // Two loose files on A011: imported, then placed from that slot on, as one step.
    QMimeData two;
    two.setUrls(urlsOf({"Lead.KA1", "Choir.KA1"}));
    BankView* viewA = s.window.bankPanel(BankId::A)->view();
    const QPoint onA011 = viewA->visualRect(bankA->index(10)).center();
    const DropOutcome drop = sendDrop(viewA->viewport(), onA011, &two);
    QVERIFY(drop.accepted);
    QCOMPARE(drop.action, Qt::CopyAction); // never a move of the user's files
    QVERIFY(finished.wait(10000));
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 2);
    QCOMPARE(nameAt(s.window, BankId::A, 10), QStringLiteral("Lead"));
    QCOMPARE(nameAt(s.window, BankId::A, 11), QStringLiteral("Choir"));
    s.window.undoAction->trigger();
    QCOMPARE(controller.workspace().occupiedCount(BankId::A), 0);
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 2); // the import is not undone
    s.window.redoAction->trigger();

    // On an occupied slot: imported, but nothing placed and nothing overwritten.
    QMimeData pad;
    pad.setUrls(urlsOf({"WarmPad.KA1"}));
    QVERIFY(bankA->handleDrop(&pad, 11, false));
    QVERIFY(finished.wait(10000));
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 3);
    QCOMPARE(nameAt(s.window, BankId::A, 11), QStringLiteral("Choir"));
    QCOMPARE(controller.workspace().occupiedCount(BankId::A), 2);
    QVERIFY(s.window.statusBar()->currentMessage().contains(QStringLiteral("occupied")));

    // A file the Library already holds is not imported twice; it is placed from there.
    QVERIFY(bankA->handleDrop(&pad, 40, false));
    QVERIFY(finished.wait(10000));
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 3);
    QCOMPARE(nameAt(s.window, BankId::A, 40), QStringLiteral("WarmPad"));

    // A file that cannot be placed stays in the Library for inspection.
    QMimeData extra;
    extra.setUrls(urlsOf({"Extra.KA1"}));
    QVERIFY(bankA->handleDrop(&extra, 60, false));
    QVERIFY(finished.wait(10000));
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 4);
    QVERIFY(nameAt(s.window, BankId::A, 60).isEmpty());

    // Between the cards (no slot): imported only.
    QMimeData organ;
    organ.setUrls(urlsOf({"BadSum.KA1"}));
    QVERIFY(bankA->handleDrop(&organ, -1, false));
    QVERIFY(finished.wait(10000));
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 5);
    QCOMPARE(controller.workspace().occupiedCount(BankId::A), 3);
}

void GuiTest::aDroppedBankFileOffersItsChoices() {
    const auto dropBank = [](Session& s, KaaDropChoice choice, int row, int* asked = nullptr) {
        s.window.kaaDropPrompt = [choice, asked](const QString& file, SlotRef) {
            if (asked != nullptr) {
                ++*asked;
            }
            return file.endsWith(QStringLiteral("BANK.KAA")) ? choice : KaaDropChoice::Cancel;
        };
        QSignalSpy finished(&s.window.controller(), &AppController::importFinished);
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(qpath(s.corpus.dir.path() / "BANK.KAA"))});
        s.window.bankPanel(BankId::D)->model()->handleDrop(&mime, row, false);
        if (choice == KaaDropChoice::Cancel) {
            QCoreApplication::processEvents();
            QTest::qWait(50);
            return finished.count() == 0;
        }
        return finished.wait(10000);
    };

    {
        // Open as bank: every preset in the slot it has in the file.
        Session s(false);
        int asked = 0;
        QVERIFY(dropBank(s, KaaDropChoice::OpenAsBank, 77, &asked));
        QCOMPARE(asked, 1);
        QCOMPARE(nameAt(s.window, BankId::D, 0), QStringLiteral("Organ"));
        QCOMPARE(nameAt(s.window, BankId::D, 41), QStringLiteral("Bass"));
        QCOMPARE(nameAt(s.window, BankId::D, 127), QStringLiteral("Zither"));
        QCOMPARE(s.window.controller().workspace().occupiedCount(BankId::D), 3);
        s.window.undoAction->trigger(); // one step
        QCOMPARE(s.window.controller().workspace().occupiedCount(BankId::D), 0);

        // A slot in the way refuses the whole bank.
        selectLibraryRows(s.window.libraryPanel(), {"Zither"});
        QVERIFY(s.window.controller().placeAt(s.window.libraryPanel()->selectedPresets(), {BankId::D, 41}));
        QVERIFY(dropBank(s, KaaDropChoice::OpenAsBank, 0));
        QCOMPARE(s.window.controller().workspace().occupiedCount(BankId::D), 1);
        QCOMPARE(nameAt(s.window, BankId::D, 41), QStringLiteral("Zither"));
        QVERIFY(s.window.statusBar()->currentMessage().contains(QStringLiteral("D042")));
    }
    {
        // Insert: consecutive slots from the drop slot.
        Session s(false);
        QVERIFY(dropBank(s, KaaDropChoice::InsertAtSlot, 5));
        QCOMPARE(nameAt(s.window, BankId::D, 5), QStringLiteral("Organ"));
        QCOMPARE(nameAt(s.window, BankId::D, 6), QStringLiteral("Bass"));
        QCOMPARE(nameAt(s.window, BankId::D, 7), QStringLiteral("Zither"));
    }
    {
        Session s(false);
        QVERIFY(dropBank(s, KaaDropChoice::LibraryOnly, 5));
        QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 3);
        QCOMPARE(s.window.controller().workspace().occupiedCount(BankId::D), 0);
    }
    {
        Session s(false);
        QVERIFY(dropBank(s, KaaDropChoice::Cancel, 5));
        QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 0);
    }
}

void GuiTest::draggedPresetsCarryKa1FilesForTheFileManager() {
    Session s;
    LibraryPanel* library = s.window.libraryPanel();
    const int rows = library->model()->rowCount();

    // A Library drag carries the preset as a byte-exact KA1 in a temporary folder.
    selectLibraryRows(library, {"WarmPad"});
    const std::unique_ptr<QMimeData> pad(
        library->proxy()->mimeData(library->view()->selectionModel()->selectedRows()));
    QVERIFY(pad != nullptr);
    QVERIFY(pad->hasFormat(QString::fromLatin1(kPresetMime)));
    QCOMPARE(pad->urls().size(), 1);
    const QString padFile = pad->urls().first().toLocalFile();
    QCOMPARE(QFileInfo(padFile).fileName(), QStringLiteral("WarmPad.KA1"));
    QCOMPARE(k5000::test::readAll(padFile.toStdU16String()), s.corpus.padPayload);
    QVERIFY(!padFile.startsWith(qpath(s.corpus.dir.path()))); // not the source file itself

    // Inside the application the internal payload wins: a drop on a slot
    // places the preset and imports nothing.
    QSignalSpy started(&s.window.controller(), &AppController::importStarted);
    BankModel* bankA = s.window.bankPanel(BankId::A)->model();
    QVERIFY(bankA->handleDrop(pad.get(), 3, false));
    QCOMPARE(nameAt(s.window, BankId::A, 3), QStringLiteral("WarmPad"));
    // ... and a drop back onto the Library is not taken as files.
    const DropOutcome onLibrary = sendDrop(library->view()->viewport(), QPoint(20, 20), pad.get());
    QVERIFY(!onLibrary.accepted);
    QCOMPARE(started.count(), 0);
    QCOMPARE(library->model()->rowCount(), rows);

    // A bank drag names its files with the slot, and still moves slots here.
    const std::unique_ptr<QMimeData> slot(bankA->mimeData({bankA->index(3)}));
    QVERIFY(slot != nullptr);
    QCOMPARE(slot->urls().size(), 1);
    QCOMPARE(QFileInfo(slot->urls().first().toLocalFile()).fileName(), QStringLiteral("A004_WarmPad.KA1"));
    QVERIFY(bankA->handleDrop(slot.get(), 9, false));
    QVERIFY(nameAt(s.window, BankId::A, 3).isEmpty());
    QCOMPARE(nameAt(s.window, BankId::A, 9), QStringLiteral("WarmPad"));
    QCOMPARE(started.count(), 0);

    // Two presets of one name both get a file.
    QVERIFY(bankA->handleDrop(pad.get(), 10, false));
    const std::unique_ptr<QMimeData> twins(bankA->mimeData({bankA->index(9), bankA->index(10)}));
    QCOMPARE(twins->urls().size(), 2);
    // Names that differ in case only are one file on Windows: both still get one.
    const auto& warmPad = s.window.controller().workspace().at({BankId::A, 9});
    const QList<QUrl> cased = s.window.controller().filesForDrag(
        {k5000::library::ExportItem{warmPad, "Pad.KA1"}, k5000::library::ExportItem{warmPad, "PAD.KA1"}});
    QCOMPARE(cased.size(), 2);
    // The files of the first drag are still there after several later ones.
    QVERIFY(QFileInfo::exists(padFile));

    // On the Disk Images page the dragged preset arrives as a file. (A fresh
    // drag: the files of an earlier one are only kept until the next but one.)
    s.window.controller().newDiskImage();
    QStringList refused;
    s.window.extractionReport = [&](const QString& summary, const QStringList&) { refused << summary; };
    s.window.showDestination(MainWindow::Destination::DiskImages);
    const std::unique_ptr<QMimeData> again(
        library->proxy()->mimeData(library->view()->selectionModel()->selectedRows()));
    sendDrop(s.window.diskImagePanel()->table()->viewport(), QPoint(10, 10), again.get());
    QVERIFY2(refused.isEmpty(), qPrintable(refused.join(QLatin1Char(' '))));
    QCOMPARE(s.window.diskImagePanel()->table()->rowCount(), 1);
    QCOMPARE(s.window.diskImagePanel()->table()->item(0, 0)->text(), QStringLiteral("WARMPAD.KA1"));
}

void GuiTest::backAndForwardWalkTheDestinations() {
    Session s(false);
    using Destination = MainWindow::Destination;
    QVERIFY(!s.window.backAction->isEnabled());
    QVERIFY(!s.window.forwardAction->isEnabled());

    s.window.showDestination(Destination::Multis);
    s.window.showDestination(Destination::DiskImages);
    s.window.showDestination(Destination::DiskImages); // staying is not a step
    QVERIFY(s.window.backAction->isEnabled());

    // Mouse 4 and Mouse 5, anywhere in the window.
    QTest::mouseClick(s.window.diskImagePanel()->table()->viewport(), Qt::BackButton);
    QVERIFY(s.window.destination() == Destination::Multis);
    QTest::mouseClick(s.window.multisPanel()->table()->viewport(), Qt::BackButton);
    QVERIFY(s.window.destination() == Destination::Singles);
    QTest::mouseClick(s.window.libraryPanel()->view()->viewport(), Qt::BackButton); // nothing further back
    QVERIFY(s.window.destination() == Destination::Singles);
    QVERIFY(!s.window.backAction->isEnabled());
    QTest::mouseClick(s.window.libraryPanel()->view()->viewport(), Qt::ForwardButton);
    QVERIFY(s.window.destination() == Destination::Multis);

    // The same two commands from the menu.
    s.window.forwardAction->trigger();
    QVERIFY(s.window.destination() == Destination::DiskImages);
    QVERIFY(!s.window.forwardAction->isEnabled());
    s.window.backAction->trigger();
    s.window.backAction->trigger();
    QVERIFY(s.window.destination() == Destination::Singles);

    // A new step drops what lay ahead.
    s.window.showDestination(Destination::Settings);
    QVERIFY(!s.window.forwardAction->isEnabled());
    s.window.backAction->trigger();
    QVERIFY(s.window.destination() == Destination::Singles);
}

void GuiTest::theSettingsPageDrivesTheMenuSwitches() {
    Session s;
    s.window.showDestination(MainWindow::Destination::Settings);
    QVERIFY(s.window.destination() == MainWindow::Destination::Settings);
    SettingsPanel* settings = s.window.settingsPanel();
    const QList<QCheckBox*> boxes = settings->findChildren<QCheckBox*>();
    QCOMPARE(boxes.size(), 4);
    const auto box = [&](const QString& part) -> QCheckBox* {
        for (QCheckBox* candidate : boxes) {
            if (candidate->text().contains(part)) {
                return candidate;
            }
        }
        return nullptr;
    };

    // Every session starts with the three writers off - here as in the menus.
    QCheckBox* renaming = box(QStringLiteral("Preset Renaming"));
    QCheckBox* bankWriting = box(QStringLiteral("Bank and SysEx Writing"));
    QCheckBox* imageWriting = box(QStringLiteral("Image Writing"));
    QCheckBox* me1 = box(QStringLiteral("ME-1"));
    QVERIFY(renaming && bankWriting && imageWriting && me1);
    QVERIFY(!renaming->isChecked() && !bankWriting->isChecked() && !imageWriting->isChecked());

    // The box and the menu entry are one switch.
    renaming->click();
    QVERIFY(s.window.controller().presetRenamingEnabled());
    QVERIFY(s.window.enablePresetRenamingAction->isChecked());
    s.window.enablePresetRenamingAction->trigger();
    QVERIFY(!s.window.controller().presetRenamingEnabled());
    QVERIFY(!renaming->isChecked());
    bankWriting->click();
    QVERIFY(s.window.controller().bankWritingEnabled());
    imageWriting->click();
    QVERIFY(s.window.controller().imageWritingEnabled());

    me1->click();
    QVERIFY(s.window.me1Enabled());
    // Banks E and F cannot be hidden while they hold a preset; the box says so.
    selectLibraryRows(s.window.libraryPanel(), {"Lead"});
    s.window.addToBankEAction->trigger();
    me1->click();
    QVERIFY(s.window.me1Enabled());
    QVERIFY(me1->isChecked());

    // View values go both ways.
    settings->densityBox()->setCurrentIndex(2);
    Q_EMIT settings->densityBox()->activated(2);
    QVERIFY(s.window.density() == Density::Detailed);
    s.window.setDensity(Density::Compact);
    QCOMPARE(settings->densityBox()->currentIndex(), 0);
    settings->layoutBox()->setCurrentIndex(2);
    Q_EMIT settings->layoutBox()->activated(2);
    QVERIFY(s.window.bankLayout() == BankLayout::Single);
    s.window.setBankLayout(BankLayout::Dual);
    QCOMPARE(settings->layoutBox()->currentIndex(), 1);

    settings->channelBox()->setValue(5);
    QCOMPARE(int{s.window.controller().sysexChannel()}, 4);
    QVERIFY(s.window.sysexChannelAction->text().contains(QStringLiteral("(5)")));
}

void GuiTest::filesDroppedOnTheMultisAndDiskPagesOpen() {
    Session s(false);
    TempDir dir;
    const auto kca = dir.write("MULTI.KCA", makeKca(256));
    QMimeData multis;
    multis.setUrls({QUrl::fromLocalFile(qpath(kca))});
    s.window.showDestination(MainWindow::Destination::Multis);
    const DropOutcome onMultis =
        sendDrop(s.window.multisPanel()->table()->viewport(), QPoint(10, 10), &multis);
    QVERIFY(onMultis.accepted);
    QCOMPARE(onMultis.action, Qt::CopyAction);
    QCOMPARE(s.window.multisPanel()->table()->rowCount(), 64);

    // One image file dropped on the Disk Images page is opened, not added.
    const auto built = k5000::test::makeImage({{"BASS.KA1", k5000::test::patternBytes(1060, 2), {}}});
    const auto img = dir.write("DISK.IMG", built.bytes);
    QMimeData image;
    image.setUrls({QUrl::fromLocalFile(qpath(img))});
    s.window.showDestination(MainWindow::Destination::DiskImages);
    QVERIFY(s.window.controller().diskImage() == nullptr);
    sendDrop(s.window.diskImagePanel()->table()->viewport(), QPoint(10, 10), &image);
    QVERIFY(s.window.controller().diskImage() != nullptr);
    QCOMPARE(s.window.diskImagePanel()->table()->rowCount(), 1);
    QVERIFY(!s.window.controller().imageModified());
}

void GuiTest::theSysExPageListsAndOpensPorts() {
    Session s(false);
    DevicePanel* panel = s.window.devicePanel();

    // Without a MIDI port the page says so and offers nothing.
    s.window.device().setPort(nullptr);
    s.window.showDestination(MainWindow::Destination::SysEx);
    QVERIFY(s.window.destination() == MainWindow::Destination::SysEx);
    QVERIFY(!panel->connectButton()->isEnabled());
    QVERIFY(!panel->receiveSingleButton()->isEnabled());
    QVERIFY(!panel->sendSlotButton()->isEnabled());
    QCOMPARE(panel->status()->text(), QStringLiteral("No MIDI port"));
    QVERIFY(!s.window.device().identify());

    FakeK5000Port* k = plugInFakeK5000(s.window, false);
    QCOMPARE(panel->inputBox()->currentText(), QStringLiteral("K5000 In"));
    QCOMPARE(panel->outputBox()->currentText(), QStringLiteral("K5000 Out"));
    QVERIFY(!panel->identifyButton()->isEnabled()); // not connected yet
    QVERIFY(!s.window.device().identify());
    QVERIFY(k->received().empty());

    // A refused port leaves the page unconnected and says why.
    k->openFails = true;
    panel->connectButton()->click();
    QVERIFY(!s.window.device().connected());
    QVERIFY(panel->log()->toPlainText().contains(QStringLiteral("the port is in use")));
    k->openFails = false;
    panel->connectButton()->click();
    QVERIFY(s.window.device().connected());
    QCOMPARE(panel->connectButton()->text(), QStringLiteral("Disconnect"));
    QVERIFY(!panel->inputBox()->isEnabled());

    // The identity request goes out on the unit channel of the Settings page.
    QSignalSpy finished(&s.window.device(), &DeviceController::finished);
    QSignalSpy identified(&s.window.device(), &DeviceController::identified);
    panel->identifyButton()->click();
    QVERIFY(s.window.device().busy());
    QVERIFY(panel->cancelButton()->isEnabled());
    QVERIFY(!panel->connectButton()->isEnabled()); // no closing under a running exchange
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.first().first().toBool(), true);
    QCOMPARE(identified.first().first().toString(), QStringLiteral("K5000S"));
    QCOMPARE(identified.first().at(1).toBool(), true);
    QVERIFY(k->received().front() == k5000::sysex::identityRequest(0));
    QVERIFY(!s.window.me1Enabled()); // reported, never switched on its own

    panel->connectButton()->click();
    QVERIFY(!s.window.device().connected());
    QCOMPARE(panel->status()->text(), QStringLiteral("Not connected"));
}

void GuiTest::presetsAreReceivedFromTheInstrument() {
    Session s(false);
    FakeK5000Port* k = plugInFakeK5000(s.window);
    DevicePanel* panel = s.window.devicePanel();
    const auto lead = makeSingle("Lead", {{true}});
    k->singles[{k5000::sysex::SingleBank::A, 9}] = lead;
    k->singles[{k5000::sysex::SingleBank::D, 0}] = makeSingle("Organ", {{false}});
    k->singles[{k5000::sysex::SingleBank::D, 41}] = makeSingle("Bass", {{true}, {false}});
    k->singles[{k5000::sysex::SingleBank::D, 127}] = makeSingle("Zither", {{false}});

    TempDir out;
    QStringList suggestions;
    QString target;
    s.window.newFilePrompt = [&](const QString&, const QString& suggestion, const QString&, const QString&) {
        suggestions << suggestion;
        return target;
    };
    QSignalSpy finished(&s.window.device(), &DeviceController::finished);
    QSignalSpy imported(&s.window.controller(), &AppController::importFinished);

    // One Single, also placed in its slot. The file holds the dump as it arrived.
    target = qpath(out.path() / "lead.syx");
    panel->setAddress({BankId::A, 9});
    panel->placeBox()->setChecked(true);
    panel->receiveSingleButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), true);
    QVERIFY(imported.count() > 0 || imported.wait(10000));
    QCOMPARE(suggestions.last(), QStringLiteral("K5000_A010_Lead.syx"));
    QVERIFY(k5000::test::readAll(out.path() / "lead.syx") ==
            k5000::sysex::encodeOneSingle(0, k5000::sysex::SingleBank::A, 9, lead).frame);
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 1);
    QCOMPARE(nameAt(s.window, BankId::A, 9), QStringLiteral("Lead"));
    QVERIFY(k->received().back() == k5000::sysex::oneSingleRequest(0, k5000::sysex::SingleBank::A, 9));

    // An empty slot answers nothing: no file is asked for, nothing is imported.
    const int asked = static_cast<int>(suggestions.size());
    panel->setAddress({BankId::A, 10});
    panel->receiveSingleButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), false);
    QCOMPARE(static_cast<int>(suggestions.size()), asked);
    QVERIFY(panel->log()->toPlainText().contains(QStringLiteral("no reply")));

    // A whole bank: every preset to the slot it has in the instrument, one undo step.
    imported.clear();
    target = qpath(out.path() / "bankd.syx");
    panel->setAddress({BankId::D, 0});
    panel->receiveBankButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), true);
    QVERIFY(imported.count() > 0 || imported.wait(10000));
    QVERIFY(suggestions.last().startsWith(QStringLiteral("K5000_BankD_")));
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 4);
    QCOMPARE(nameAt(s.window, BankId::D, 0), QStringLiteral("Organ"));
    QCOMPARE(nameAt(s.window, BankId::D, 41), QStringLiteral("Bass"));
    QCOMPARE(nameAt(s.window, BankId::D, 127), QStringLiteral("Zither"));
    s.window.undoAction->trigger();
    QCOMPARE(s.window.controller().workspace().occupiedCount(BankId::D), 0);

    // Without "place", and with the file dialog cancelled: the dump is dropped, loudly.
    panel->placeBox()->setChecked(false);
    target.clear();
    panel->setAddress({BankId::A, 9});
    panel->receiveSingleButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), false);
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 4);
    QVERIFY(panel->log()->toPlainText().contains(QStringLiteral("not saved")));

    // An existing file is never replaced.
    target = qpath(out.path() / "lead.syx");
    panel->receiveSingleButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), false);

    // A name that cannot be used is asked for again, for the same bytes: the
    // instrument is not asked twice. Another ending becomes .syx.
    const int rowsBefore = s.window.libraryPanel()->model()->rowCount();
    const std::size_t requestsBefore = k->received().size();
    QStringList answers{qpath(out.path() / "lead.syx"), qpath(out.path() / "again.txt")};
    const auto promptBefore = s.window.newFilePrompt;
    s.window.newFilePrompt = [&](const QString&, const QString&, const QString&, const QString&) {
        return answers.isEmpty() ? QString() : answers.takeFirst();
    };
    panel->receiveSingleButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), true);
    QVERIFY(answers.isEmpty());
    QCOMPARE(k->received().size(), requestsBefore + 1);
    QVERIFY(QFileInfo::exists(qpath(out.path() / "again.txt.syx")));
    QTRY_COMPARE(s.window.libraryPanel()->model()->rowCount(), rowsBefore + 1);
    s.window.newFilePrompt = promptBefore;
    // The wrong unit channel reads as no reply.
    s.window.controller().setSysexChannel(4);
    panel->receiveSingleButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), false);
    QVERIFY(k->received().back() == k5000::sysex::oneSingleRequest(4, k5000::sysex::SingleBank::A, 9));
}

void GuiTest::aBankDumpThatLeavesItsLastPatchOpenIsCompletedByAsking() {
    using k5000::sysex::SingleBank;
    for (const int slot : {126, 127}) {
        Session s(false);
        FakeK5000Port* k = plugInFakeK5000(s.window);
        k->leavesLastSlotsUnmarked = true;
        DevicePanel* panel = s.window.devicePanel();
        const auto century = makeSingle("Century", {{true}});
        k->singles[{SingleBank::D, 3}] = makeSingle("Organ", {{false}});
        k->singles[{SingleBank::D, slot}] = century;

        TempDir out;
        const QString target = qpath(out.path() / "bank.syx");
        s.window.newFilePrompt = [&](const QString&, const QString&, const QString&, const QString&) {
            return target;
        };
        QSignalSpy finished(&s.window.device(), &DeviceController::finished);
        QSignalSpy imported(&s.window.controller(), &AppController::importFinished);
        panel->setAddress({BankId::D, 0});
        panel->placeBox()->setChecked(true);
        panel->receiveBankButton()->click();
        QVERIFY(finished.wait(10000));
        QCOMPARE(finished.last().first().toBool(), true);
        QVERIFY(imported.count() > 0 || imported.wait(10000));

        // The file holds what arrived: the bank dump, then the one Single that settles the slot.
        auto expected = k5000::sysex::encodeSingleBlock(
                            0, SingleBank::D, {{3, k->singles[{SingleBank::D, 3}]}, {slot, century}})
                            .frame;
        expected[8 + 18] = 0;
        const auto single = k5000::sysex::encodeOneSingle(0, SingleBank::D, slot, century).frame;
        expected.insert(expected.end(), single.begin(), single.end());
        QVERIFY(k5000::test::readAll(out.path() / "bank.syx") == expected);
        QCOMPARE(nameAt(s.window, BankId::D, 3), QStringLiteral("Organ"));
        QCOMPARE(nameAt(s.window, BankId::D, slot), QStringLiteral("Century"));
        QCOMPARE(s.window.controller().workspace().occupiedCount(BankId::D), 2);
    }
}

void GuiTest::aDumpStartedAtTheInstrumentIsReceivedAndWaitingCanBeCancelled() {
    Session s(false);
    FakeK5000Port* k = plugInFakeK5000(s.window);
    DevicePanel* panel = s.window.devicePanel();
    s.window.device().manualDumpTimeoutMs = 20000;
    TempDir out;
    s.window.newFilePrompt = [&](const QString&, const QString&, const QString&, const QString&) {
        return qpath(out.path() / "manual.syx");
    };
    QSignalSpy finished(&s.window.device(), &DeviceController::finished);
    QSignalSpy imported(&s.window.controller(), &AppController::importFinished);

    // Waiting sends nothing, and Cancel ends it at once.
    panel->receiveManualButton()->click();
    QVERIFY(s.window.device().busy());
    panel->cancelButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), false);
    QVERIFY(k->received().empty());
    QVERIFY(panel->log()->toPlainText().contains(QStringLiteral("cancelled")));
    QVERIFY(!s.window.device().busy());

    // A dump that arrives while waiting is kept, whatever slot it names.
    const auto choir = makeSingle("Choir", {{false}});
    // What is already waiting when the wait begins is stale and dropped, so the
    // dump is pushed once the worker has emptied the port and waits.
    const int pollsBefore = k->polls;
    panel->receiveManualButton()->click();
    QTRY_VERIFY_WITH_TIMEOUT(k->polls >= pollsBefore + 3, 5000);
    k->push({0xF0, 0x7E, 0x00, 0x06, 0x01, 0xF7}); // something else first: ignored
    k->push(k5000::sysex::encodeOneSingle(0, k5000::sysex::SingleBank::D, 77, choir).frame);
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), true);
    QVERIFY(imported.count() > 0 || imported.wait(10000));
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 1);
    QVERIFY(k->received().empty());
    QCOMPARE(s.window.controller().workspace().occupiedCount(BankId::D), 0); // not placed
}

void GuiTest::sendingNeedsTheSwitchAndAConfirmation() {
    Session s;
    FakeK5000Port* k = plugInFakeK5000(s.window);
    DevicePanel* panel = s.window.devicePanel();
    selectLibraryRows(s.window.libraryPanel(), {"WarmPad"});
    QVERIFY(s.window.controller().placeAt(s.window.libraryPanel()->selectedPresets(), {BankId::A, 3}));
    selectLibraryRows(s.window.libraryPanel(), {"Lead"});
    QVERIFY(s.window.controller().placeAt(s.window.libraryPanel()->selectedPresets(), {BankId::A, 100}));
    panel->setAddress({BankId::A, 3});
    QStringList asked;
    bool answer = false;
    s.window.sendConfirmPrompt = [&](const QString& what) {
        asked << what;
        return answer;
    };
    QSignalSpy finished(&s.window.device(), &DeviceController::finished);

    // Off by default in every session: the button is disabled and the call refused.
    QVERIFY(!s.window.controller().bankWritingEnabled());
    QVERIFY(!panel->sendSlotButton()->isEnabled());
    QVERIFY(!s.window.device().sendSlot({BankId::A, 3}, false));
    QVERIFY(!s.window.device().sendBank(BankId::A, false));
    QVERIFY(asked.isEmpty());

    s.window.enableBankWritingAction->trigger();
    QVERIFY(panel->sendSlotButton()->isEnabled());
    QVERIFY(panel->sendBankButton()->isEnabled());

    // Every send is confirmed; "no" sends nothing.
    panel->sendSlotButton()->click();
    QCOMPARE(asked.size(), 1);
    QVERIFY(asked.last().contains(QStringLiteral("WarmPad")) &&
            asked.last().contains(QStringLiteral("A004")));
    QVERIFY(!s.window.device().busy());
    QVERIFY(k->received().empty());

    // "Yes": exactly the one-Single dump for that slot and unit channel.
    answer = true;
    s.window.controller().setSysexChannel(5);
    k->channel = 5;
    panel->sendSlotButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), true);
    QCOMPARE(static_cast<int>(k->received().size()), 1);
    QVERIFY(k->received().back() ==
            k5000::sysex::encodeOneSingle(5, k5000::sysex::SingleBank::A, 3, s.corpus.padPayload).frame);
    QVERIFY(panel->log()->toPlainText().contains(QStringLiteral("did not confirm")));

    // With a write reply asked for, the instrument's answer is what counts.
    k->repliesToWrites = true;
    panel->waitReplyBox()->setChecked(true);
    panel->sendSlotButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), true);
    QVERIFY(panel->log()->toPlainText().contains(QStringLiteral("write complete")));
    k->writeReplyCode = 0x42; // write protected
    panel->sendSlotButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), false);
    // A reply that was asked for and does not come is a warning, not a success.
    k->repliesToWrites = false;
    s.window.device().options.writeReply.timeoutMs = 300;
    s.window.device().options.writeReply.idleTimeoutMs = 300;
    panel->sendSlotButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), false);
    QVERIFY(panel->log()->toPlainText().contains(QStringLiteral("not known whether the instrument took it")));

    // A bank goes out as one block dump with both presets at their slots.
    k->repliesToWrites = false;
    panel->waitReplyBox()->setChecked(false);
    panel->sendBankButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), true);
    QVERIFY(asked.last().contains(QStringLiteral("whole Bank A")));
    const k5000::sysex::DecodedSingles sent = k5000::sysex::decodeSingles(k->received().back());
    QCOMPARE(static_cast<int>(sent.singles.size()), 2);
    QCOMPARE(sent.singles[0].slot, 3);
    QCOMPARE(sent.singles[1].slot, 100);
    QVERIFY(sent.singles[0].single.rawPayload == s.corpus.padPayload);
    QCOMPARE(int{sent.channel}, 5);

    // An empty slot and an empty bank offer nothing to send.
    panel->setAddress({BankId::A, 4});
    QVERIFY(!panel->sendSlotButton()->isEnabled());
    panel->setAddress({BankId::D, 0});
    QVERIFY(!panel->sendBankButton()->isEnabled());
    const auto before = k->received().size();
    QVERIFY(!s.window.device().sendBank(BankId::D, false));
    QCOMPARE(k->received().size(), before);
}

void GuiTest::disablingWritingWhileConfirmingRefusesSend() {
    Session s;
    FakeK5000Port* k = plugInFakeK5000(s.window);
    selectLibraryRows(s.window.libraryPanel(), {"WarmPad"});
    QVERIFY(s.window.controller().placeAt(s.window.libraryPanel()->selectedPresets(), {BankId::A, 3}));
    s.window.controller().setBankWritingEnabled(true);
    s.window.sendConfirmPrompt = [&](const QString&) {
        s.window.controller().setBankWritingEnabled(false);
        return true;
    };

    QSignalSpy finished(&s.window.device(), &DeviceController::finished);
    if (s.window.device().sendSlot({BankId::A, 3}, false)) {
        QVERIFY(finished.wait(5000));
    }
    QVERIFY(k->received().empty());
}

void GuiTest::cancellingBeforeTheWorkerStartsSendsNoDump() {
    Session s;
    FakeK5000Port* k = plugInFakeK5000(s.window);
    selectLibraryRows(s.window.libraryPanel(), {"WarmPad"});
    QVERIFY(s.window.controller().placeAt(s.window.libraryPanel()->selectedPresets(), {BankId::A, 3}));
    s.window.controller().setBankWritingEnabled(true);
    s.window.sendConfirmPrompt = [](const QString&) { return true; };

    DeviceController& device = s.window.device();
    QObject::connect(&device, &DeviceController::stateChanged, &device, [&] {
        if (device.busy()) {
            device.cancel();
        }
    });
    QSignalSpy finished(&device, &DeviceController::finished);
    if (device.sendBank(BankId::A, false)) {
        QVERIFY(finished.wait(5000));
    }
    QVERIFY(k->received().empty());
}

void GuiTest::switchingProjectsDuringReceiveDoesNotPlaceInTheNewProject() {
    Session s(false);
    FakeK5000Port* k = plugInFakeK5000(s.window);
    k->singles[{k5000::sysex::SingleBank::D, 41}] = s.corpus.padPayload;
    const QString file = qpath(s.corpus.dir.path() / "incoming.syx");
    s.window.device().captureFilePrompt = [&](const QString&) { return file; };

    QSignalSpy finished(&s.window.device(), &DeviceController::finished);
    QSignalSpy imported(&s.window.controller(), &AppController::importFinished);
    QVERIFY(s.window.device().receiveBank(BankId::D, true));
    // Both calls run before the queued device completion can reach the GUI thread.
    QVERIFY(s.window.newProject());
    QVERIFY(finished.wait(5000));
    QVERIFY(QFileInfo::exists(file));
    if (s.window.controller().importRunning()) {
        QVERIFY(imported.wait(5000));
    }
    QCOMPARE(s.window.controller().workspace().occupiedCount(BankId::D), 0);
}

void GuiTest::closingDuringAnExchangeWaitsWithoutBlocking() {
    Session s(false);
    plugInFakeK5000(s.window);
    s.window.device().manualDumpTimeoutMs = 60000;
    QVERIFY(s.window.device().receiveManualDump());
    QVERIFY(s.window.device().busy());

    // Asked to close, the window stays, cancels the wait and closes by itself.
    QVERIFY(!s.window.close());
    QVERIFY(s.window.isVisible());
    QTRY_VERIFY_WITH_TIMEOUT(!s.window.isVisible(), 5000);
    QVERIFY(!s.window.device().busy());
}

void GuiTest::theMultisAreReceivedAndListed() {
    Session s(false);
    FakeK5000Port* k = plugInFakeK5000(s.window);
    DevicePanel* panel = s.window.devicePanel();
    TempDir out;
    QString target = qpath(out.path() / "multis.syx");
    QStringList suggestions;
    s.window.newFilePrompt = [&](const QString&, const QString& suggestion, const QString&, const QString&) {
        suggestions << suggestion;
        return target;
    };
    QSignalSpy finished(&s.window.device(), &DeviceController::finished);

    // No answer: nothing is asked for and nothing is listed.
    panel->receiveMultisButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), false);
    QVERIFY(suggestions.isEmpty());
    QVERIFY(s.window.controller().multiFiles().empty());

    // The bank is saved as it arrived and listed; the SysEx page stays in front.
    k->multis = makeKca(256);
    panel->receiveMultisButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), true);
    QVERIFY(suggestions.last().startsWith(QStringLiteral("K5000_Multis_")));
    QVERIFY(k5000::test::readAll(out.path() / "multis.syx") ==
            k5000::sysex::encodeMultiBlock(0, k->multis).frame);
    QCOMPARE(s.window.controller().multiFiles().size(), std::size_t{1});
    QVERIFY(s.window.destination() == MainWindow::Destination::SysEx);
    QVERIFY(k->received().back() == k5000::sysex::multiBlockRequest(0));

    // An existing file is never replaced.
    panel->receiveMultisButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), false);
    QCOMPARE(s.window.controller().multiFiles().size(), std::size_t{1});
}

void GuiTest::identifyTellsWhyNobodyAnswered() {
    Session s(false);
    FakeK5000Port* k = plugInFakeK5000(s.window);
    DevicePanel* panel = s.window.devicePanel();
    QSignalSpy finished(&s.window.device(), &DeviceController::finished);

    // The port refuses the request: that is not a silent instrument.
    k->sendStatus = k5000::device::PortStatus::Disconnected;
    panel->identifyButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), false);
    QVERIFY(
        panel->log()->toPlainText().contains(QStringLiteral("not asked or not heard: the port is in use")));
    QVERIFY(!panel->log()->toPlainText().contains(QStringLiteral("No identity reply")));

    // Another unit channel: asked, and nobody answered.
    k->sendStatus = k5000::device::PortStatus::Ok;
    k->channel = 9;
    panel->identifyButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), false);
    QVERIFY(panel->log()->toPlainText().contains(QStringLiteral("No identity reply")));
}

void GuiTest::anUnreadableDumpIsKeptForDiagnosisOnly() {
    Session s(false);
    FakeK5000Port* k = plugInFakeK5000(s.window);
    k->singles[{k5000::sysex::SingleBank::A, 0}] = makeSingle("Lead", {{false}});
    k->cutsSinglesShort = true;
    DevicePanel* panel = s.window.devicePanel();
    panel->setAddress({BankId::A, 0});
    TempDir out;
    QStringList suggestions;
    s.window.newFilePrompt = [&](const QString&, const QString& suggestion, const QString&, const QString&) {
        suggestions << suggestion;
        return qpath(out.path() / "capture.syx");
    };
    QSignalSpy finished(&s.window.device(), &DeviceController::finished);
    QSignalSpy started(&s.window.controller(), &AppController::importStarted);

    panel->receiveSingleButton()->click();
    QVERIFY(finished.wait(5000));
    // Saved as it arrived under a marked name, reported as a warning, not imported.
    QCOMPARE(finished.last().first().toBool(), false);
    QCOMPARE(suggestions.size(), 1);
    QVERIFY(suggestions.first().endsWith(QStringLiteral("_unreadable.syx")));
    const auto saved = k5000::test::readAll(out.path() / "capture.syx");
    QCOMPARE(saved.size(), std::size_t{41});
    QVERIFY(panel->log()->toPlainText().contains(QStringLiteral("It was not imported")));
    QTest::qWait(100);
    QCOMPARE(started.count(), 0);
    QCOMPARE(s.window.libraryPanel()->model()->rowCount(), 0);
}

void GuiTest::multisAreSentOnlyWithSwitchAndConsent() {
    Session s(false);
    FakeK5000Port* k = plugInFakeK5000(s.window);
    k->multis = makeKca(0); // what the instrument holds
    k->repliesToWrites = true;
    TempDir dir;
    const std::vector<std::uint8_t> ours = makeKca(256);
    const auto kca = dir.write("MULTI.KCA", ours);
    s.window.multiFilesPrompt = [&] { return QStringList{qpath(kca)}; };
    s.window.openMultiFiles({qpath(kca)});
    MultisPanel* page = s.window.multisPanel();
    QCOMPARE(page->table()->rowCount(), 64);
    QStringList asked;
    bool answer = false;
    s.window.sendConfirmPrompt = [&](const QString& what) {
        asked << what;
        return answer;
    };
    QSignalSpy finished(&s.window.device(), &DeviceController::finished);
    const auto multiAt = [&](const std::vector<std::uint8_t>& bank, int number) {
        const auto from = bank.begin() + number * static_cast<std::ptrdiff_t>(k5000::kc1::kMultiSize);
        return std::vector<std::uint8_t>(from, from + static_cast<std::ptrdiff_t>(k5000::kc1::kMultiSize));
    };
    const std::vector<std::uint8_t> before = k->multis;
    QVERIFY(multiAt(ours, 4) != multiAt(before, 4));

    // Nothing selected, or writing off: nothing can be sent.
    QVERIFY(!page->sendMultiButton()->isEnabled());
    page->table()->selectRow(4);
    QVERIFY(!page->sendMultiButton()->isEnabled());
    QVERIFY(!page->sendBankButton()->isEnabled());
    QVERIFY(!s.window.device().sendMulti(s.window.controller().multiFiles().front().multis[4], 4, false));
    QVERIFY(asked.isEmpty());
    QVERIFY(k->received().empty());

    // With the switch on, the question is asked; "no" sends nothing.
    s.window.controller().setBankWritingEnabled(true);
    QVERIFY(page->sendMultiButton()->isEnabled());
    QVERIFY(page->sendBankButton()->isEnabled());
    page->sendMultiButton()->click();
    QCOMPARE(asked.size(), 1);
    QVERIFY(asked.last().contains(QStringLiteral("Multi 5")));
    QVERIFY(k->received().empty());
    QVERIFY(k->multis == before);

    // "Yes": exactly that Multi goes to its own number; the others stay.
    answer = true;
    s.window.devicePanel()->waitReplyBox()->setChecked(true);
    page->sendMultiButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), true);
    QCOMPARE(static_cast<int>(k->received().size()), 1);
    QVERIFY(k->received().back() == k5000::sysex::encodeOneMulti(0, 4, multiAt(ours, 4)).frame);
    QVERIFY(multiAt(k->multis, 4) == multiAt(ours, 4));
    QVERIFY(multiAt(k->multis, 5) == multiAt(before, 5));
    QVERIFY(s.window.destination() == MainWindow::Destination::SysEx);
    QVERIFY(s.window.devicePanel()->log()->toPlainText().contains(QStringLiteral("write complete")));

    // The whole file: one bank dump, byte for byte the file's 64 Multis.
    page->sendBankButton()->click();
    QVERIFY(finished.wait(5000));
    QCOMPARE(finished.last().first().toBool(), true);
    QVERIFY(asked.last().contains(QStringLiteral("All 64 Multis")));
    QVERIFY(k->received().back() == k5000::sysex::encodeMultiBlock(0, ours).frame);
    QVERIFY(k->multis == ours);

    // A Multi whose checksum does not hold is never sent.
    std::vector<std::uint8_t> damaged = ours;
    damaged[5 * k5000::kc1::kMultiSize + 20] ^= 0x01;
    const auto bad = dir.write("BAD.KCA", damaged);
    s.window.openMultiFiles({qpath(bad)});
    QCOMPARE(page->table()->rowCount(), 128);
    page->table()->selectRow(64 + 5);
    QVERIFY(!page->sendMultiButton()->isEnabled());
    QVERIFY(!page->sendBankButton()->isEnabled());
    const std::size_t sentSoFar = k->received().size();
    const auto& badFile = s.window.controller().multiFiles().back();
    QVERIFY(!s.window.device().sendMulti(badFile.multis[5], 5, false));
    QVERIFY(
        !s.window.device().sendMultiBank(badFile.multis, badFile.numbers, QStringLiteral("BAD.KCA"), false));
    QCOMPARE(k->received().size(), sentSoFar);
}

void GuiTest::screenshot() {
    // Renders the window with content. With K5000_SCREENSHOT_DIR set, the
    // images are saved for a human to look at; otherwise this only proves that
    // painting every density works without a display.
    Session s;
    s.window.resize(1920, 1080);
    LibraryPanel* library = s.window.libraryPanel();
    selectLibraryRows(library, {"Organ", "Bass", "Zither", "WarmPad", "BadSum"});
    s.window.addToBankAAction->trigger();
    selectLibraryRows(library, {"Lead", "Choir"});
    s.window.addToBankDAction->trigger();
    selectSlots(s.window.bankPanel(BankId::A), {1});

    const QByteArray directory = qgetenv("K5000_SCREENSHOT_DIR");
    const QList<QPair<Density, QString>> shots{
        {Density::Normal, QStringLiteral("singles-1920-normal.png")},
        {Density::Compact, QStringLiteral("singles-1920-compact.png")},
        {Density::Detailed, QStringLiteral("singles-1920-detailed.png")}};
    for (const auto& shot : shots) {
        s.window.setDensity(shot.first);
        QCoreApplication::processEvents();
        const QPixmap image = s.window.grab();
        QVERIFY(!image.isNull());
        QCOMPARE(image.width(), 1920);
        if (!directory.isEmpty()) {
            QVERIFY(image.save(QString::fromLocal8Bit(directory) + QLatin1Char('/') + shot.second));
        }
    }
    s.window.setDensity(Density::Normal);
    s.window.resize(1366, 768);
    QCoreApplication::processEvents();
    if (!directory.isEmpty()) {
        QVERIFY(
            s.window.grab().save(QString::fromLocal8Bit(directory) + QStringLiteral("/singles-1366.png")));
    }
    s.window.showDestination(MainWindow::Destination::Settings);
    QCoreApplication::processEvents();
    const QPixmap settings = s.window.grab();
    QVERIFY(!settings.isNull());
    if (!directory.isEmpty()) {
        QVERIFY(settings.save(QString::fromLocal8Bit(directory) + QStringLiteral("/settings-1366.png")));
    }
}

int main(int argc, char** argv) {
    // No display is needed or wanted, unless the caller chose a platform.
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    }
    QApplication application(argc, argv);
    // Recent projects and other settings go to a throw-away folder, never to
    // the real user profile.
    QCoreApplication::setOrganizationName(QStringLiteral("K5000LibrarianTests"));
    QTemporaryDir settings;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    k5000::gui::theme::apply(application);
    QLocale::setDefault(QLocale::c());
    GuiTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_gui.moc"
