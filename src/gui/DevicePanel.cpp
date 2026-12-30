#include "DevicePanel.h"

#include "Convert.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTime>
#include <QVBoxLayout>

namespace k5000::gui {

using namespace k5000::library;

namespace {

QLabel* label(const QString& text, const char* objectName, QWidget* parent, bool wrap = false) {
    auto* l = new QLabel(text, parent);
    l->setObjectName(QString::fromLatin1(objectName));
    l->setWordWrap(wrap);
    return l;
}

QHBoxLayout* row(std::initializer_list<QWidget*> widgets) {
    auto* layout = new QHBoxLayout;
    layout->setSpacing(8);
    for (QWidget* widget : widgets) {
        layout->addWidget(widget);
    }
    layout->addStretch(1);
    return layout;
}

} // namespace

DevicePanel::DevicePanel(DeviceController& device, AppController& app, QWidget* parent)
    : QFrame(parent), device_(device), app_(app), backend_(label({}, "hint", this, true)),
      status_(label({}, "inspectorKey", this)), input_(new QComboBox(this)), output_(new QComboBox(this)),
      refresh_(new QPushButton(tr("Read Port List"), this)), connect_(new QPushButton(this)),
      identify_(new QPushButton(tr("Identify Instrument"), this)), bank_(new QComboBox(this)),
      slot_(new QSpinBox(this)),
      place_(new QCheckBox(tr("Also place in the workspace, in the same bank and slot"), this)),
      receiveSingle_(new QPushButton(tr("Receive Single..."), this)),
      receiveBank_(new QPushButton(tr("Receive Bank..."), this)),
      receiveManual_(new QPushButton(tr("Wait for a Dump from the Panel..."), this)),
      receiveMultis_(new QPushButton(tr("Receive Multis..."), this)),
      waitReply_(new QCheckBox(tr("Wait for the instrument's write reply"), this)),
      sendSlot_(new QPushButton(tr("Send Slot to Instrument..."), this)),
      sendBank_(new QPushButton(tr("Send Bank to Instrument..."), this)),
      sendHint_(label({}, "hint", this, true)), cancel_(new QPushButton(tr("Cancel"), this)),
      log_(new QPlainTextEdit(this)) {
    setObjectName(QStringLiteral("panel"));
    input_->setAccessibleName(tr("MIDI input"));
    output_->setAccessibleName(tr("MIDI output"));
    input_->setMinimumContentsLength(28);
    output_->setMinimumContentsLength(28);
    for (const BankId bank : kAllBanks) {
        bank_->addItem(tr("Bank %1").arg(QLatin1Char(bankLetter(bank))), static_cast<int>(bank));
    }
    bank_->setAccessibleName(tr("Bank"));
    slot_->setRange(1, kSlotsPerBank);
    slot_->setAccessibleName(tr("Slot"));
    log_->setReadOnly(true);
    log_->setMaximumBlockCount(500);
    log_->setAccessibleName(tr("MIDI log"));
    waitReply_->setToolTip(tr("Whether the K5000 sends a write reply is documented by one source only. "
                              "Without this, a send reports only that the port took the data."));

    auto* ports = new QFormLayout;
    ports->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);
    ports->addRow(tr("MIDI input (from the K5000)"), input_);
    ports->addRow(tr("MIDI output (to the K5000)"), output_);

    auto* where = new QFormLayout;
    where->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);
    where->addRow(tr("Bank"), bank_);
    where->addRow(tr("Slot"), slot_);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);
    layout->addWidget(label(tr("SysEx - the K5000 on a MIDI port"), "panelTitle", this));
    layout->addWidget(backend_);
    layout->addLayout(ports);
    layout->addLayout(row({refresh_, connect_, identify_}));
    layout->addWidget(status_);
    layout->addSpacing(8);
    layout->addWidget(label(tr("Address in the instrument"), "inspectorKey", this));
    layout->addLayout(where);
    layout->addSpacing(8);
    layout->addWidget(label(tr("Receive (changes nothing in the instrument)"), "inspectorKey", this));
    layout->addLayout(row({receiveSingle_, receiveBank_, receiveManual_, receiveMultis_}));
    layout->addWidget(place_);
    layout->addWidget(label(tr("A received dump is saved as a new .SYX file, exactly as it arrived, and that "
                               "file is imported. An occupied workspace slot is never overwritten."),
                            "hint", this, true));
    layout->addSpacing(8);
    layout->addWidget(label(tr("Send (overwrites the instrument's working memory)"), "inspectorKey", this));
    layout->addLayout(row({sendSlot_, sendBank_}));
    layout->addWidget(waitReply_);
    layout->addWidget(sendHint_);
    layout->addSpacing(8);
    layout->addLayout(row({cancel_}));
    layout->addWidget(log_, 1);

    connect(refresh_, &QPushButton::clicked, this, [this] { device_.refreshPorts(); });
    connect(connect_, &QPushButton::clicked, this, [this] {
        if (device_.connected()) {
            device_.disconnectPorts();
        } else {
            device_.connectPorts(input_->currentData().toInt(), output_->currentData().toInt());
        }
    });
    connect(identify_, &QPushButton::clicked, this, [this] { device_.identify(); });
    connect(receiveSingle_, &QPushButton::clicked, this,
            [this] { device_.receiveSingle(address(), place_->isChecked()); });
    connect(receiveBank_, &QPushButton::clicked, this,
            [this] { device_.receiveBank(address().bank, place_->isChecked()); });
    connect(receiveManual_, &QPushButton::clicked, this, [this] { device_.receiveManualDump(); });
    connect(receiveMultis_, &QPushButton::clicked, this, [this] { device_.receiveMultis(); });
    connect(sendSlot_, &QPushButton::clicked, this,
            [this] { device_.sendSlot(address(), waitReply_->isChecked()); });
    connect(sendBank_, &QPushButton::clicked, this,
            [this] { device_.sendBank(address().bank, waitReply_->isChecked()); });
    connect(cancel_, &QPushButton::clicked, this, [this] { device_.cancel(); });
    connect(bank_, &QComboBox::currentIndexChanged, this, &DevicePanel::refresh);
    connect(slot_, &QSpinBox::valueChanged, this, &DevicePanel::refresh);

    connect(&device_, &DeviceController::portsChanged, this, &DevicePanel::fillPorts);
    connect(&device_, &DeviceController::stateChanged, this, &DevicePanel::refresh);
    connect(&device_, &DeviceController::progressed, this,
            [this](const QString& text) { status_->setText(text); });
    connect(&device_, &DeviceController::logged, this, [this](const QString& line, bool warning) {
        log_->appendPlainText(QStringLiteral("%1  %2%3")
                                  .arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")),
                                       warning ? QStringLiteral("\u26a0 ") : QString(), line));
    });
    connect(&app_, &AppController::bankWritingChanged, this, &DevicePanel::refresh);
    connect(&app_, &AppController::workspaceChanged, this, &DevicePanel::refresh);

    fillPorts();
}

void DevicePanel::showEvent(QShowEvent* event) {
    // The system's ports are read when the page is looked at, not at start:
    // an instrument may have been plugged in since.
    QFrame::showEvent(event);
    if (device_.available() && !device_.busy() && !device_.connected()) {
        device_.refreshPorts();
    }
}

SlotRef DevicePanel::address() const {
    return {static_cast<BankId>(bank_->currentData().toInt()), slot_->value() - 1};
}

void DevicePanel::setAddress(SlotRef slot) {
    bank_->setCurrentIndex(bank_->findData(static_cast<int>(slot.bank)));
    slot_->setValue(slot.slot + 1);
}

void DevicePanel::fillPorts() {
    // Keep the choice by name: an index means nothing after the list was read again.
    const auto fill = [this](QComboBox* box, const QStringList& names) {
        const QString chosen = box->currentText();
        const QSignalBlocker block(box);
        box->clear();
        box->addItem(tr("(none)"), -1);
        for (int i = 0; i < names.size(); ++i) {
            box->addItem(names[i], i);
        }
        const int again = box->findText(chosen);
        box->setCurrentIndex(again > 0 ? again : (names.isEmpty() ? 0 : 1));
    };
    fill(input_, device_.inputs());
    fill(output_, device_.outputs());
    refresh();
}

void DevicePanel::refresh() {
    const bool available = device_.available();
    const bool busy = device_.busy();
    const bool connected = device_.connected();
    backend_->setText(
        available ? tr("%1. Nothing here has been tried on a K5000 yet. The instrument must have SysEx "
                       "receive enabled, and its system channel must be the unit channel %2 (Settings).")
                        .arg(device_.backendName())
                        .arg(app_.sysexChannel() + 1)
                  : tr("This build has no MIDI port (it is built for Windows only). SysEx files can "
                       "still be imported and written."));
    connect_->setText(connected ? tr("Disconnect") : tr("Connect"));
    refresh_->setEnabled(available && !busy && !connected);
    input_->setEnabled(available && !busy && !connected);
    output_->setEnabled(available && !busy && !connected);
    connect_->setEnabled(
        available && !busy &&
        (connected || input_->currentData().toInt() >= 0 || output_->currentData().toInt() >= 0));
    const bool both = connected && !busy && device_.canSend() && device_.canReceive();
    identify_->setEnabled(both);
    receiveSingle_->setEnabled(both);
    receiveBank_->setEnabled(both);
    receiveMultis_->setEnabled(both);
    receiveManual_->setEnabled(connected && !busy && device_.canReceive());
    const bool writing = app_.bankWritingEnabled();
    const SlotRef slot = address();
    const bool sendable = connected && !busy && device_.canSend() && writing;
    sendSlot_->setEnabled(sendable && app_.workspace().at(slot) != nullptr);
    sendBank_->setEnabled(sendable && app_.workspace().occupiedCount(slot.bank) > 0);
    sendHint_->setText(
        writing ? tr("A send goes to the working memory of the K5000 and replaces what is there; this "
                     "version cannot take it back. A bank dump replaces the whole bank. Sending "
                     "cannot be cancelled once the port has the data.")
                : tr("Sending is off. It needs \"Enable Bank and SysEx Writing\" (Settings), which "
                     "holds for this session only."));
    cancel_->setEnabled(busy);
    if (!busy) {
        status_->setText(!available ? tr("No MIDI port") : connected ? tr("Connected") : tr("Not connected"));
    }
}

} // namespace k5000::gui