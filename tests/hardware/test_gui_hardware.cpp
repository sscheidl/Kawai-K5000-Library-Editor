// Drives the real SysEx page against a real K5000 (docs/HARDWARE_ACCEPTANCE.md).
//
// It runs only when both K5000_HW_MIDI_IN and K5000_HW_MIDI_OUT name MIDI ports
// exactly as the page lists them; otherwise every case is skipped, so CI and
// ordinary test runs never touch a port. K5000_HW_CHANNEL (1..16) is the unit
// channel, default 1.
//
// What it does to the instrument: it reads A001 and Bank A, sends A001 back
// unchanged, and sends Bank A back as this application encodes it. It fails if
// the bank read back afterwards differs; restore the bank from a backup then.
// Nothing received is kept: the dumps live in a temporary folder that is removed.

#include "AppController.h"
#include "DeviceController.h"
#include "DevicePanel.h"
#include "MainWindow.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest>

#include <array>
#include <memory>

using namespace k5000::gui;
using k5000::library::BankId;
using k5000::library::SlotRef;

namespace {

QByteArray bytesOf(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

} // namespace

class GuiHardwareTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void cleanupTestCase();
    void thePageListsAndOpensTheRealPorts();
    void identifyNamesTheInstrument();
    void receiveSinglePlacesThePreset();
    void aWrongUnitChannelGetsNoReply();
    void sendSlotIsConfirmedAndReadsBackUnchanged();
    void receiveBankPlacesEveryPreset();
    void sendBankIsConfirmedAndReadsBackUnchanged();
    void aBankWithOneUnmarkedLastPatchIsCompleted();
    void theMultisAreReceivedAndListed();
    void theReceivedMultisAreSentBackUnchanged();

private:
    /// Clicks `button` and waits for the exchange; false if it never ended.
    bool run(QPushButton* button, int timeoutMs, bool* ok);
    QString nextFile(const QString& name);
    void waitUntilImported();

    bool enabled_ = false;
    std::uint8_t channel_ = 0;
    QTemporaryDir dir_;
    std::unique_ptr<MainWindow> window_;
    DevicePanel* panel_ = nullptr;
    QString file_;
    QByteArray single_;
    QByteArray bank_;
    QByteArray multis_;
};

void GuiHardwareTest::initTestCase() {
    enabled_ =
        qEnvironmentVariableIsSet("K5000_HW_MIDI_IN") && qEnvironmentVariableIsSet("K5000_HW_MIDI_OUT");
    if (!enabled_) {
        QSKIP("No instrument named: set K5000_HW_MIDI_IN and K5000_HW_MIDI_OUT to run against a K5000.");
    }
    const int channel = qEnvironmentVariableIntValue("K5000_HW_CHANNEL");
    channel_ = static_cast<std::uint8_t>(channel >= 1 && channel <= 16 ? channel - 1 : 0);
    QVERIFY(dir_.isValid());
    window_ = std::make_unique<MainWindow>();
    window_->show();
    QVERIFY(QTest::qWaitForWindowExposed(window_.get()));
    window_->controller().setSysexChannel(channel_);
    window_->device().captureFilePrompt = [this](const QString&) { return file_; };
    window_->sendConfirmPrompt = [](const QString&) { return true; };
    window_->unsavedChangesPrompt = [] { return UnsavedChoice::Discard; };
    panel_ = window_->devicePanel();
    QObject::connect(&window_->device(), &DeviceController::logged, this,
                     [](const QString& line, bool warning) {
                         qInfo().noquote() << (warning ? "page ! " : "page   ") << line;
                     });
}

void GuiHardwareTest::cleanupTestCase() {
    if (window_) {
        window_->device().disconnectPorts();
        window_.reset();
    }
}

bool GuiHardwareTest::run(QPushButton* button, int timeoutMs, bool* ok) {
    if (!button->isEnabled()) {
        qWarning("the button is disabled");
        return false;
    }
    QSignalSpy finished(&window_->device(), &DeviceController::finished);
    button->click();
    if (finished.isEmpty() && !finished.wait(timeoutMs)) {
        return false;
    }
    *ok = finished.first().first().toBool();
    return true;
}

QString GuiHardwareTest::nextFile(const QString& name) {
    file_ = dir_.filePath(name);
    return file_;
}

void GuiHardwareTest::waitUntilImported() {
    QTRY_VERIFY_WITH_TIMEOUT(!window_->controller().importRunning(), 30000);
}

void GuiHardwareTest::thePageListsAndOpensTheRealPorts() {
    window_->showDestination(MainWindow::Destination::SysEx);
    const int in = panel_->inputBox()->findText(qEnvironmentVariable("K5000_HW_MIDI_IN"));
    const int out = panel_->outputBox()->findText(qEnvironmentVariable("K5000_HW_MIDI_OUT"));
    QVERIFY2(in >= 0, "the page does not list the input named in K5000_HW_MIDI_IN");
    QVERIFY2(out >= 0, "the page does not list the output named in K5000_HW_MIDI_OUT");
    panel_->inputBox()->setCurrentIndex(in);
    panel_->outputBox()->setCurrentIndex(out);
    panel_->connectButton()->click();
    QVERIFY(window_->device().connected());
    QVERIFY(window_->device().canSend());
    QVERIFY(window_->device().canReceive());
    QCOMPARE(panel_->connectButton()->text(), QStringLiteral("Disconnect"));
}

void GuiHardwareTest::identifyNamesTheInstrument() {
    QSignalSpy identified(&window_->device(), &DeviceController::identified);
    bool ok = false;
    QVERIFY(run(panel_->identifyButton(), 10000, &ok));
    QVERIFY(ok);
    QCOMPARE(identified.count(), 1);
    qInfo().noquote() << "identified:" << identified.first().first().toString()
                      << "ME-1:" << identified.first().at(1).toBool();
    QVERIFY(identified.first().first().toString().startsWith(QStringLiteral("K5000")));
}

void GuiHardwareTest::receiveSinglePlacesThePreset() {
    panel_->setAddress({BankId::A, 0});
    panel_->placeBox()->setChecked(true);
    bool ok = false;
    const QString first = nextFile(QStringLiteral("a001.syx"));
    QVERIFY(run(panel_->receiveSingleButton(), 15000, &ok));
    QVERIFY(ok);
    waitUntilImported();
    single_ = bytesOf(first);
    QVERIFY(single_.size() > 100);
    QCOMPARE(window_->controller().workspace().occupiedCount(BankId::A), 1);
    QVERIFY(window_->controller().workspace().at(SlotRef{BankId::A, 0}) != nullptr);

    // Asked again, the instrument gives the same bytes.
    panel_->placeBox()->setChecked(false);
    const QString second = nextFile(QStringLiteral("a001_again.syx"));
    QVERIFY(run(panel_->receiveSingleButton(), 15000, &ok));
    QVERIFY(ok);
    waitUntilImported();
    QCOMPARE(bytesOf(second), single_);
}

void GuiHardwareTest::aWrongUnitChannelGetsNoReply() {
    window_->controller().setSysexChannel(static_cast<std::uint8_t>((channel_ + 5) % 16));
    bool ok = true;
    nextFile(QStringLiteral("never.syx"));
    const bool ended = run(panel_->receiveSingleButton(), 15000, &ok);
    window_->controller().setSysexChannel(channel_);
    QVERIFY(ended);
    QVERIFY(!ok);
    QVERIFY(!QFile::exists(file_));
}

void GuiHardwareTest::sendSlotIsConfirmedAndReadsBackUnchanged() {
    // Off, the page offers no send at all.
    QVERIFY(!panel_->sendSlotButton()->isEnabled());
    window_->controller().setBankWritingEnabled(true);
    panel_->setAddress({BankId::A, 0});
    panel_->waitReplyBox()->setChecked(true);
    bool ok = false;
    QVERIFY(run(panel_->sendSlotButton(), 20000, &ok));
    QVERIFY(ok);
    QVERIFY2(panel_->log()->toPlainText().contains(QStringLiteral("complete"), Qt::CaseInsensitive),
             "the instrument did not confirm the write");

    panel_->placeBox()->setChecked(false);
    const QString after = nextFile(QStringLiteral("a001_after_send.syx"));
    QVERIFY(run(panel_->receiveSingleButton(), 15000, &ok));
    QVERIFY(ok);
    waitUntilImported();
    QCOMPARE(bytesOf(after), single_);
}

void GuiHardwareTest::receiveBankPlacesEveryPreset() {
    QVERIFY(window_->newProject());
    panel_->setAddress({BankId::A, 0});
    panel_->placeBox()->setChecked(true);
    bool ok = false;
    const QString first = nextFile(QStringLiteral("bank_a.syx"));
    QVERIFY(run(panel_->receiveBankButton(), 180000, &ok));
    QVERIFY(ok);
    waitUntilImported();
    bank_ = bytesOf(first);
    QVERIFY(bank_.size() > 1000);
    const int placed = window_->controller().workspace().occupiedCount(BankId::A);
    qInfo() << "bank dump of" << bank_.size() << "bytes;" << placed << "presets placed in Bank A";
    QVERIFY(placed > 0);
}

void GuiHardwareTest::sendBankIsConfirmedAndReadsBackUnchanged() {
    if (bank_.isEmpty()) {
        QSKIP("No bank was received.");
    }
    window_->controller().setBankWritingEnabled(true);
    panel_->waitReplyBox()->setChecked(true);
    bool ok = false;
    QVERIFY(run(panel_->sendBankButton(), 180000, &ok));
    QVERIFY(ok);
    QVERIFY2(panel_->log()->toPlainText().contains(QStringLiteral("complete"), Qt::CaseInsensitive),
             "the instrument did not confirm the write");

    // The instrument ignores requests for a while after it took a bank.
    panel_->placeBox()->setChecked(false);
    QByteArray after;
    for (int attempt = 0; attempt < 3 && after.isEmpty(); ++attempt) {
        QTest::qWait(10000);
        const QString file = nextFile(QStringLiteral("bank_a_after_send_%1.syx").arg(attempt));
        QVERIFY(run(panel_->receiveBankButton(), 180000, &ok));
        waitUntilImported();
        after = ok ? bytesOf(file) : QByteArray();
    }
    QCOMPARE(after.size(), bank_.size());
    QVERIFY2(after == bank_, "Bank A in the instrument is not what it was; restore it from your backup");
}

// K5000_HW_LAST_SLOT_BANK names a bank (A, D, E or F) that holds exactly one of
// its slots 127 and 128: the dump does not say which, and the page asks.
void GuiHardwareTest::aBankWithOneUnmarkedLastPatchIsCompleted() {
    const QString letter = qEnvironmentVariable("K5000_HW_LAST_SLOT_BANK");
    const int index = QStringLiteral("ADEF").indexOf(letter);
    if (letter.size() != 1 || index < 0) {
        QSKIP("No bank named in K5000_HW_LAST_SLOT_BANK.");
    }
    const BankId bank =
        std::array{BankId::A, BankId::D, BankId::E, BankId::F}[static_cast<std::size_t>(index)];
    QVERIFY(window_->newProject());
    if (bank == BankId::E || bank == BankId::F) {
        window_->setMe1Enabled(true);
    }
    panel_->setAddress({bank, 0});
    panel_->placeBox()->setChecked(true);
    bool ok = false;
    nextFile(QStringLiteral("last_slot_bank.syx"));
    QVERIFY(run(panel_->receiveBankButton(), 180000, &ok));
    QVERIFY(ok);
    waitUntilImported();
    QVERIFY(
        panel_->log()->toPlainText().contains(QStringLiteral("does not say where its last patch belongs")));
    const auto& workspace = window_->controller().workspace();
    const bool in127 = workspace.at(SlotRef{bank, 126}) != nullptr;
    const bool in128 = workspace.at(SlotRef{bank, 127}) != nullptr;
    qInfo() << "placed in slot 127:" << in127 << " in slot 128:" << in128;
    QVERIFY(in127 != in128);
}

void GuiHardwareTest::theMultisAreReceivedAndListed() {
    const std::size_t before = window_->controller().multiFiles().size();
    bool ok = false;
    const QString file = nextFile(QStringLiteral("multis.syx"));
    QVERIFY(run(panel_->receiveMultisButton(), 30000, &ok));
    QVERIFY(ok);
    multis_ = bytesOf(file);
    QCOMPARE(multis_.size(), 6600); // 7 bytes of header, 64 Multis of 103 bytes, F7
    QCOMPARE(window_->controller().multiFiles().size(), before + 1);
    const auto& listed = window_->controller().multiFiles().back();
    qInfo() << "Multis listed:" << listed.multis.size();
}

void GuiHardwareTest::theReceivedMultisAreSentBackUnchanged() {
    if (multis_.isEmpty()) {
        QSKIP("No Multis were received.");
    }
    // What the instrument sent goes back to it unchanged, through the Multis
    // page: first one Multi, then the whole file.
    MultisPanel* page = window_->multisPanel();
    const int rows = page->table()->rowCount();
    QVERIFY(rows >= 64);
    page->table()->selectRow(rows - 64); // Multi 1 of the file just received
    window_->controller().setBankWritingEnabled(false);
    QVERIFY(!page->sendMultiButton()->isEnabled());
    window_->controller().setBankWritingEnabled(true);
    panel_->waitReplyBox()->setChecked(true);
    bool ok = false;
    QVERIFY(run(page->sendMultiButton(), 20000, &ok));
    QVERIFY(ok);
    QVERIFY(run(page->sendBankButton(), 30000, &ok));
    QVERIFY(ok);
    QCOMPARE(panel_->log()->toPlainText().count(QStringLiteral("write complete")) >= 2, true);

    const QString after = nextFile(QStringLiteral("multis_after_send.syx"));
    QVERIFY(run(panel_->receiveMultisButton(), 30000, &ok));
    QVERIFY(ok);
    QCOMPARE(bytesOf(after), multis_);
    window_->controller().setBankWritingEnabled(false);
}

QTEST_MAIN(GuiHardwareTest)
#include "test_gui_hardware.moc"