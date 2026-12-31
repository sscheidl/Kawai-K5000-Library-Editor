#pragma once

// The K5000 on a real MIDI port, for the SysEx page.
//
// Every exchange with the instrument runs on a worker thread, one at a time,
// and can be cancelled. What comes back is handled on the GUI thread.
//
//   * Receiving changes nothing in the instrument. A dump that arrived is
//     saved, exactly as it arrived, to a NEW .SYX file the user names, and that
//     file is imported like any other. Without a file there is no preset:
//     projects refer to files.
//   * Sending overwrites the instrument's working memory. It needs the SysEx
//     writing switch of this session and a confirmation for each send. Port
//     acceptance is never reported as success from the instrument.

#include "AppController.h"
#include "k5000/device/K5000Session.h"
#include "k5000/device/MidiPort.h"

#include <QObject>
#include <QStringList>

#include <functional>
#include <memory>

class QThread;

namespace k5000::gui {

class DeviceController : public QObject {
    Q_OBJECT

public:
    /// Uses the system's MIDI port, where this build has one.
    explicit DeviceController(AppController& app, QObject* parent = nullptr);
    ~DeviceController() override;

    /// Replace the port (tests use a scripted one). Not while busy.
    void setPort(std::unique_ptr<device::MidiPort> port);
    /// False in a build without a MIDI backend.
    [[nodiscard]] bool available() const noexcept { return port_ != nullptr; }
    [[nodiscard]] QString backendName() const;

    // --- ports ----------------------------------------------------------------
    bool refreshPorts();
    [[nodiscard]] QStringList inputs() const;
    [[nodiscard]] QStringList outputs() const;
    /// Open the ports at these indexes of inputs() and outputs(); -1 for none.
    bool connectPorts(int input, int output);
    void disconnectPorts();
    [[nodiscard]] bool connected() const;
    [[nodiscard]] bool canSend() const;
    [[nodiscard]] bool canReceive() const;

    // --- exchanges, one at a time ----------------------------------------------
    [[nodiscard]] bool busy() const noexcept { return thread_ != nullptr; }
    void cancel();
    /// Each returns false, starting nothing, and reports why when refused.
    bool identify();
    /// With `place`, the received preset also goes to its slot in the workspace
    /// (a bank: every preset to the slot it has in the instrument), if free.
    bool receiveSingle(library::SlotRef slot, bool place);
    bool receiveBank(library::BankId bank, bool place);
    /// Wait for a dump the user starts at the instrument's own panel.
    bool receiveManualDump();
    /// The bank of 64 Multis, saved as it arrived to a new .SYX file, which is
    /// then opened on the Multis page (multisReceived). Nothing is placed.
    bool receiveMultis();
    bool sendSlot(library::SlotRef slot, bool waitForReply);
    bool sendBank(library::BankId bank, bool waitForReply);
    /// One Multi to its number (0..63) in the instrument. Only a Multi that
    /// reads as Valid is sent, after the switch and the question.
    bool sendMulti(const kc1::Multi& multi, int number, bool waitForReply);
    /// All 64 Multis of one file, in order, as one bank dump: replaces every
    /// Multi in the instrument. `numbers` must be 0..63 in order.
    bool sendMultiBank(const std::vector<kc1::Multi>& multis, const std::vector<int>& numbers,
                       const QString& fileName, bool waitForReply);

    /// Timeouts and limits; the unit channel is taken from the application at
    /// the start of each exchange.
    device::SessionOptions options;
    /// How long receiveManualDump() waits for the dump to begin.
    std::uint32_t manualDumpTimeoutMs = 60000;

    /// Set by the window: confirms a send, given what it will overwrite.
    /// Unset, nothing is ever sent.
    std::function<bool(const QString& what)> confirmSend;
    /// Set by the window: the new .SYX file for a received dump, given a
    /// suggested name; empty discards the dump.
    std::function<QString(const QString& suggestion)> captureFilePrompt;

Q_SIGNALS:
    void portsChanged();
    /// Connection or busy state changed.
    void stateChanged();
    void logged(const QString& line, bool warning);
    void progressed(const QString& text);
    /// An exchange ended; `ok` when it did what was asked.
    void finished(bool ok);
    /// The instrument answered an identity request.
    void identified(const QString& model, bool me1Installed);
    /// A received Multi bank was saved to this file.
    void multisReceived(const QString& file);

private:
    using Completion = std::function<bool()>;
    /// Run `work` on the worker thread with a session; what it returns runs on
    /// the GUI thread and says whether the exchange succeeded.
    bool start(const QString& what, bool needsOutput, bool needsInput,
               std::function<Completion(device::K5000Session&)> work);
    void say(const QString& line, bool warning = false);
    bool refuse(const QString& why);
    /// Asks before a send, and refuses if writing was switched off or the unit
    /// channel changed while the question was open.
    bool confirmed(const QString& question);
    /// `also` is a second dump saved behind the first in the same file: the
    /// slot a bank dump left open (see receiveBank).
    bool keepDump(const device::SinglesReply& reply, const QString& suggestion,
                  std::optional<library::SlotRef> placeAt, bool keepSourceSlots,
                  const sysex::Frame& also = {});
    bool reportRequest(const device::SinglesReply& reply, const QString& what);
    /// Asks for a file name until the bytes are saved as a new .syx file; empty
    /// when the user gave up. Never replaces a file.
    QString saveCapture(const std::vector<std::uint8_t>& bytes, const QString& suggestion);
    /// A dump nothing could be read from: offered for saving under a marked
    /// name, never imported. Always false, so the exchange ends as a warning.
    bool keepUnreadable(const std::vector<std::uint8_t>& bytes, const QString& suggestion);
    bool reportSend(const device::SendResult& result, const QString& what);
    [[nodiscard]] QString portError() const;

    AppController& app_;
    std::unique_ptr<device::MidiPort> port_;
    device::SteadyClock clock_;
    device::CancelToken cancel_;
    QThread* thread_ = nullptr;
    /// Counts Library resets (new or opened project). A dump requested for one
    /// project is saved, but never placed in another.
    quint64 projectEpoch_ = 0;
    quint64 startedInEpoch_ = 0;
};

} // namespace k5000::gui