#include "DeviceController.h"

#include "Convert.h"
#include "k5000/library/BankExport.h"
#include "k5000/library/DiskImage.h"

#include <QDate>
#include <QFileInfo>
#include <QThread>

#include <algorithm>
#include <span>

namespace k5000::gui {

using namespace k5000::library;
using device::RequestOutcome;
using device::SendOutcome;

namespace {

QString modelName(sysex::Model model) {
    switch (model) {
    case sysex::Model::K5000W:
        return QStringLiteral("K5000W");
    case sysex::Model::K5000S:
        return QStringLiteral("K5000S");
    case sysex::Model::K5000R:
        return QStringLiteral("K5000R");
    case sysex::Model::Unknown:
        break;
    }
    return DeviceController::tr("unknown model");
}

} // namespace

DeviceController::DeviceController(AppController& app, QObject* parent)
    : QObject(parent), app_(app), port_(device::makeSystemMidiPort()) {
    connect(&app_, &AppController::libraryReset, this, [this] { ++projectEpoch_; });
}

DeviceController::~DeviceController() {
    cancel_.cancelled.store(true);
    if (thread_ != nullptr) {
        thread_->wait();
        delete thread_;
        thread_ = nullptr;
    }
}

void DeviceController::setPort(std::unique_ptr<device::MidiPort> port) {
    if (busy()) {
        return;
    }
    port_ = std::move(port);
    Q_EMIT portsChanged();
    Q_EMIT stateChanged();
}

QString DeviceController::backendName() const {
    return port_ ? toQString(port_->backendName()) : QString();
}

void DeviceController::say(const QString& line, bool warning) {
    Q_EMIT logged(line, warning);
    Q_EMIT app_.statusMessage(line, warning);
}

bool DeviceController::refuse(const QString& why) {
    say(why, true);
    return false;
}

QString DeviceController::portError() const {
    return port_ ? toQString(port_->lastError()) : QString();
}

// --- ports -----------------------------------------------------------------------

bool DeviceController::refreshPorts() {
    if (!available()) {
        return refuse(tr("This build has no MIDI port."));
    }
    if (busy()) {
        return refuse(tr("An exchange with the instrument is running."));
    }
    const bool ok = port_->refresh();
    if (!ok) {
        say(tr("The MIDI ports could not be listed: %1.").arg(portError()), true);
    }
    Q_EMIT portsChanged();
    return ok;
}

QStringList DeviceController::inputs() const {
    QStringList names;
    if (port_) {
        for (const std::string& name : port_->inputs()) {
            names << toQString(name);
        }
    }
    return names;
}

QStringList DeviceController::outputs() const {
    QStringList names;
    if (port_) {
        for (const std::string& name : port_->outputs()) {
            names << toQString(name);
        }
    }
    return names;
}

bool DeviceController::connectPorts(int input, int output) {
    if (!available()) {
        return refuse(tr("This build has no MIDI port."));
    }
    if (busy()) {
        return refuse(tr("An exchange with the instrument is running."));
    }
    const auto index = [](int i) {
        return i < 0 ? std::optional<std::size_t>() : std::optional(static_cast<std::size_t>(i));
    };
    const bool ok = port_->open(index(input), index(output));
    if (ok) {
        const QString in = input < 0 ? tr("none") : inputs().value(input);
        const QString out = output < 0 ? tr("none") : outputs().value(output);
        say(tr("MIDI connected. In: %1. Out: %2.").arg(in, out));
    } else {
        say(tr("The MIDI ports were not opened: %1.").arg(portError()), true);
    }
    Q_EMIT stateChanged();
    return ok;
}

void DeviceController::disconnectPorts() {
    if (!available() || busy() || !port_->isOpen()) {
        return;
    }
    port_->close();
    say(tr("MIDI disconnected."));
    Q_EMIT stateChanged();
}

bool DeviceController::connected() const {
    return port_ && port_->isOpen();
}

bool DeviceController::canSend() const {
    return port_ && port_->canSend();
}

bool DeviceController::canReceive() const {
    return port_ && port_->canReceive();
}

// --- running an exchange ---------------------------------------------------------

void DeviceController::cancel() {
    if (busy()) {
        cancel_.cancelled.store(true);
    }
}

bool DeviceController::start(const QString& what, bool needsOutput, bool needsInput,
                             std::function<Completion(device::K5000Session&)> work) {
    if (!available()) {
        return refuse(tr("This build has no MIDI port."));
    }
    if (busy()) {
        return refuse(tr("An exchange with the instrument is already running."));
    }
    if (!connected()) {
        return refuse(tr("Connect the MIDI ports first."));
    }
    if (needsOutput && !canSend()) {
        return refuse(tr("%1 needs a MIDI output.").arg(what));
    }
    if (needsInput && !canReceive()) {
        return refuse(tr("%1 needs a MIDI input.").arg(what));
    }
    cancel_.cancelled.store(false);
    startedInEpoch_ = projectEpoch_;
    device::SessionOptions sessionOptions = options;
    sessionOptions.channel = app_.sysexChannel();
    say(tr("%1 (unit channel %2)...").arg(what).arg(sessionOptions.channel + 1));

    thread_ = QThread::create([this, sessionOptions, work = std::move(work)] {
        // The port belongs to this thread until the completion below has run:
        // the GUI thread opens, closes and lists nothing while busy() is true.
        device::K5000Session session(*port_, clock_, sessionOptions);
        auto completion = std::make_shared<Completion>(work(session));
        QMetaObject::invokeMethod(
            this,
            [this, completion] {
                if (thread_ != nullptr) {
                    thread_->wait();
                    delete thread_;
                    thread_ = nullptr;
                }
                const bool ok = (*completion)();
                Q_EMIT stateChanged();
                Q_EMIT finished(ok);
            },
            Qt::QueuedConnection);
    });
    Q_EMIT stateChanged();
    thread_->start();
    return true;
}

// --- identity --------------------------------------------------------------------

bool DeviceController::identify() {
    return start(tr("Asking the instrument who it is"), true, true, [this](device::K5000Session& session) {
        const device::IdentityReply reply = session.requestIdentity(&cancel_);
        return Completion([this, reply] {
            const std::optional<sysex::Identity>& identity = reply.identity;
            if (reply.outcome == RequestOutcome::Cancelled) {
                say(tr("Cancelled; the instrument was not identified."), true);
                return false;
            }
            if (reply.outcome == RequestOutcome::PortError) {
                say(tr("The instrument was not asked or not heard: %1.").arg(portError()), true);
                return false;
            }
            if (!identity) {
                say(tr("No identity reply. Check the cables, the unit channel, and that the K5000 "
                       "receives SysEx."),
                    true);
                return false;
            }
            // Seen on a K5000S with ME-1; the W and R values rest on one source
            // (docs/FORMAT_NOTES.md).
            say(tr("The instrument answered: %1, ME-1 %2.")
                    .arg(modelName(identity->model),
                         identity->me1Installed ? tr("installed") : tr("not installed")));
            Q_EMIT identified(modelName(identity->model), identity->me1Installed);
            return true;
        });
    });
}

// --- receiving -------------------------------------------------------------------

bool DeviceController::reportRequest(const device::SinglesReply& reply, const QString& what) {
    if (reply.outcome == RequestOutcome::Received) {
        return true;
    }
    QString why = toQString(device::toString(reply.outcome));
    if (reply.outcome == RequestOutcome::PortError) {
        why += QStringLiteral(": ") + portError();
    } else if (!reply.message.empty()) {
        why += QStringLiteral(": ") + toQString(reply.message);
    }
    say(tr("%1: %2.").arg(what, why), true);
    return false;
}

QString DeviceController::saveCapture(const std::vector<std::uint8_t>& bytes, const QString& suggestion) {
    // The instrument is not asked twice for what it already sent: a name that
    // cannot be used gets another question for the same bytes. Naming the same
    // file again, or cancelling, ends it.
    QString refused;
    for (;;) {
        QString file = captureFilePrompt ? captureFilePrompt(suggestion) : QString();
        if (file.isEmpty()) {
            return {};
        }
        if (QFileInfo(file).suffix().compare(QLatin1String("syx"), Qt::CaseInsensitive) != 0) {
            // Under another ending the file would not be read as SysEx again.
            file += QStringLiteral(".syx");
            say(tr("The name was given the ending .syx, so the file can be imported."));
        }
        if (file == refused) {
            return {};
        }
        const ExportResult written = writeNewFileExactly(bytes, toPath(file));
        if (written.ok()) {
            return file;
        }
        say(tr("The dump was not saved as %1: %2. Choose another name.")
                .arg(QFileInfo(file).fileName(), toQString(written.message)),
            true);
        refused = file;
    }
}

bool DeviceController::keepUnreadable(const std::vector<std::uint8_t>& bytes, const QString& suggestion) {
    say(tr("The dump cannot be read: nothing in it is a preset or a Multi this version understands. It can "
           "be saved as it arrived, for diagnosis; it will not be imported."),
        true);
    QString marked = suggestion;
    if (marked.endsWith(QLatin1String(".syx"), Qt::CaseInsensitive)) {
        marked.chop(4);
    }
    const QString file = saveCapture(bytes, marked + QStringLiteral("_unreadable.syx"));
    if (file.isEmpty()) {
        say(tr("The dump was not saved and is gone."), true);
    } else {
        say(tr("Saved the unreadable dump as %1. It was not imported.").arg(QFileInfo(file).fileName()),
            true);
    }
    return false;
}

bool DeviceController::keepDump(const device::SinglesReply& reply, const QString& suggestion,
                                std::optional<SlotRef> placeAt, bool keepSourceSlots,
                                const sysex::Frame& also) {
    const std::size_t count = reply.decoded.singles.size() + (also.empty() ? 0 : 1);
    say(tr("Received %1 bytes with %n preset(s).", nullptr, static_cast<int>(count)).arg(reply.frame.size()),
        count == 0);
    // The bytes as they arrived - not decoded and encoded again.
    std::vector<std::uint8_t> bytes = reply.frame;
    bytes.insert(bytes.end(), also.begin(), also.end());
    const bool anyReadable =
        !also.empty() || std::any_of(reply.decoded.singles.begin(), reply.decoded.singles.end(),
                                     [](const sysex::DumpSingle& s) { return s.structureKnown; });
    if (!anyReadable) {
        // Nothing in it reads as a preset. The bytes may still tell what went
        // wrong, so they can be kept - marked, and never imported.
        return keepUnreadable(bytes, suggestion);
    }
    const QString file = saveCapture(bytes, suggestion);
    if (file.isEmpty()) {
        say(tr("The dump was not saved and is gone; nothing was imported."), true);
        return false;
    }
    say(tr("Saved the dump as %1.").arg(QFileInfo(file).fileName()));
    if (startedInEpoch_ != projectEpoch_) {
        say(tr("The project changed while the dump was on its way; %1 was saved but not imported.")
                .arg(QFileInfo(file).fileName()),
            true);
        return true;
    }
    if (app_.importRunning()) {
        say(tr("An import is running; import %1 yourself when it has finished.")
                .arg(QFileInfo(file).fileName()),
            true);
        return true;
    }
    if (placeAt) {
        app_.importInto({file}, *placeAt, keepSourceSlots);
    } else {
        app_.startImport({file});
    }
    return true;
}

bool DeviceController::receiveSingle(SlotRef slot, bool place) {
    if (!slot.valid()) {
        return refuse(tr("No such slot."));
    }
    const QString label = toQString(slot.label());
    return start(tr("Requesting %1").arg(label), true, true, [this, slot, place, label](auto& session) {
        const device::SinglesReply reply = session.requestSingle(deviceBank(slot.bank), slot.slot, &cancel_);
        return Completion([this, reply, slot, place, label] {
            if (!reportRequest(reply, tr("%1 was not received").arg(label))) {
                return false;
            }
            const QString name = reply.decoded.singles.empty()
                                     ? QString()
                                     : toQString(reply.decoded.singles.front().single.name).trimmed();
            const std::string suggestion =
                sanitizeFileName((QStringLiteral("K5000_%1_%2").arg(label, name)).toStdString());
            return keepDump(reply, toQString(suggestion) + QStringLiteral(".syx"),
                            place ? std::optional(slot) : std::nullopt, false);
        });
    });
}

bool DeviceController::receiveMultis() {
    return start(tr("Requesting the Multis"), true, true, [this](device::K5000Session& session) {
        const device::MultisReply reply = session.requestMultiBank(&cancel_);
        return Completion([this, reply] {
            if (reply.outcome != RequestOutcome::Received) {
                QString why = toQString(device::toString(reply.outcome));
                if (reply.outcome == RequestOutcome::PortError) {
                    why += QStringLiteral(": ") + portError();
                } else if (!reply.message.empty()) {
                    why += QStringLiteral(": ") + toQString(reply.message);
                }
                say(tr("The Multis were not received: %1.").arg(why), true);
                return false;
            }
            const auto count = static_cast<int>(reply.decoded.multis.size());
            say(tr("Received %1 bytes with %n Multi(s).", nullptr, count).arg(reply.frame.size()),
                count == 0);
            const QString suggestion =
                QStringLiteral("K5000_Multis_%1.syx").arg(QDate::currentDate().toString(Qt::ISODate));
            if (count == 0) {
                return keepUnreadable(reply.frame, suggestion);
            }
            // The bytes as they arrived - not decoded and encoded again.
            const QString file = saveCapture(reply.frame, suggestion);
            if (file.isEmpty()) {
                say(tr("The dump was not saved and is gone."), true);
                return false;
            }
            say(tr("Saved the dump as %1; it is listed on the Multis page.").arg(QFileInfo(file).fileName()));
            if (startedInEpoch_ == projectEpoch_) {
                Q_EMIT multisReceived(file);
            }
            return true;
        });
    });
}

bool DeviceController::receiveBank(BankId bank, bool place) {
    const QChar letter = QLatin1Char(bankLetter(bank));
    return start(
        tr("Requesting Bank %1").arg(letter), true, true, [this, bank, place, letter](auto& session) {
            const device::SinglesReply reply = session.requestSingleBank(
                deviceBank(bank), &cancel_, [this](const device::Progress& progress) {
                    const auto bytes = static_cast<qulonglong>(progress.bytesReceived);
                    QMetaObject::invokeMethod(
                        this, [this, bytes] { Q_EMIT progressed(tr("%1 bytes received").arg(bytes)); },
                        Qt::QueuedConnection);
                });
            // A K5000 marks neither slot 127 nor 128 in the dump it sends. With
            // one patch behind the marked ones the dump does not say which of
            // the two it is, so both are asked for: the one that answers with
            // exactly that patch is saved behind the bank dump.
            sysex::Frame last;
            int lastSlot = -1;
            const auto extra = std::find_if(
                reply.decoded.diagnostics.begin(), reply.decoded.diagnostics.end(),
                [](const Diagnostic& d) { return d.code == DiagnosticCode::SysexUnannouncedPatch; });
            if (reply.outcome == device::RequestOutcome::Received &&
                extra != reply.decoded.diagnostics.end() && extra->offset &&
                *extra->offset < reply.frame.size()) {
                const std::span<const std::uint8_t> patch(reply.frame.data() + *extra->offset,
                                                          reply.frame.size() - *extra->offset - 1);
                int answers = 0;
                for (const int slot : {kSlotsPerBank - 2, kSlotsPerBank - 1}) {
                    const device::SinglesReply one = session.requestSingle(deviceBank(bank), slot, &cancel_);
                    if (one.outcome != device::RequestOutcome::Received) {
                        continue;
                    }
                    ++answers;
                    const std::size_t header = 9; // F0 40 cc 20 00 0A 00 BB NN
                    if (one.frame.size() == header + patch.size() + 1 &&
                        std::equal(patch.begin(), patch.end(), one.frame.begin() + header)) {
                        last = one.frame;
                        lastSlot = slot;
                    }
                }
                if (answers != 1) {
                    last.clear(); // both hold patches, or neither: the dump means something else
                    lastSlot = -1;
                }
            }
            return Completion([this, reply, bank, place, letter, last, lastSlot] {
                if (!reportRequest(reply, tr("Bank %1 was not received").arg(letter))) {
                    return false;
                }
                if (lastSlot >= 0) {
                    say(tr("The bank dump does not say where its last patch belongs; the instrument has it "
                           "in %1%2. Saved with the dump.")
                            .arg(letter)
                            .arg(lastSlot + 1, 3, 10, QLatin1Char('0')));
                }
                const QString suggestion = QStringLiteral("K5000_Bank%1_%2.syx")
                                               .arg(letter)
                                               .arg(QDate::currentDate().toString(Qt::ISODate));
                return keepDump(reply, suggestion, place ? std::optional(SlotRef{bank, 0}) : std::nullopt,
                                true, last);
            });
        });
}

bool DeviceController::receiveManualDump() {
    const std::uint32_t timeout = manualDumpTimeoutMs;
    return start(
        tr("Waiting for a dump sent from the instrument's panel"), false, true,
        [this, timeout](device::K5000Session& session) {
            // Any Single dump on this unit channel, whatever its address.
            device::Receiver receiver(*port_, clock_);
            device::WaitOptions wait = session.options().bankDump;
            wait.timeoutMs = timeout;
            wait.idleTimeoutMs = timeout;
            const std::uint8_t channel = session.options().channel;
            receiver.drain(wait.maxFrameSize);
            const device::WaitResult got = receiver.collect(
                [channel](const sysex::Frame& frame) {
                    const sysex::Classified c = sysex::classify(frame);
                    const bool dump = c.type == sysex::MessageType::OneSingleDump ||
                                      c.type == sysex::MessageType::SingleBlockDump;
                    return dump && c.channel == channel ? device::Verdict::Finish : device::Verdict::Ignore;
                },
                wait, &cancel_,
                [this](const device::Progress& progress) {
                    const auto bytes = static_cast<qulonglong>(progress.bytesReceived);
                    QMetaObject::invokeMethod(
                        this, [this, bytes] { Q_EMIT progressed(tr("%1 bytes received").arg(bytes)); },
                        Qt::QueuedConnection);
                });
            device::SinglesReply reply;
            reply.port = got.port;
            reply.ignored = got.ignored.size();
            switch (got.outcome) {
            case device::WaitOutcome::Finished:
                reply.outcome = RequestOutcome::Received;
                reply.frame = got.accepted.front();
                reply.decoded = sysex::decodeSingles(reply.frame);
                break;
            case device::WaitOutcome::Cancelled:
                reply.outcome = RequestOutcome::Cancelled;
                break;
            case device::WaitOutcome::PortError:
                reply.outcome = RequestOutcome::PortError;
                break;
            default:
                reply.outcome = RequestOutcome::NoReply;
                break;
            }
            return Completion([this, reply] {
                if (reply.outcome == RequestOutcome::NoReply) {
                    say(tr("No Single dump arrived on this unit channel (%n other message(s) were "
                           "ignored).",
                           nullptr, static_cast<int>(reply.ignored)),
                        true);
                    return false;
                }
                if (!reportRequest(reply, tr("No dump was received"))) {
                    return false;
                }
                const bool whole = sysex::classify(reply.frame).type == sysex::MessageType::SingleBlockDump;
                const QString suggestion = QStringLiteral("K5000_%1%2_%3.syx")
                                               .arg(whole ? QStringLiteral("Bank") : QStringLiteral("Single"))
                                               .arg(QLatin1Char(sysex::bankLetter(reply.decoded.bank)))
                                               .arg(QDate::currentDate().toString(Qt::ISODate));
                return keepDump(reply, suggestion, std::nullopt, false);
            });
        });
}

// --- sending ---------------------------------------------------------------------

bool DeviceController::reportSend(const device::SendResult& result, const QString& what) {
    QString text = toQString(device::toString(result.outcome));
    if (result.outcome == SendOutcome::PortError) {
        text += QStringLiteral(": ") + portError();
    } else if (!result.message.empty()) {
        text += QStringLiteral(": ") + toQString(result.message);
    }
    // A reply that was asked for and did not come is not a success: the data
    // went out, and nothing is known about what the instrument did with it.
    const bool ok = result.outcome == SendOutcome::Sent || result.outcome == SendOutcome::WriteComplete;
    say(tr("%1: %2.").arg(what, text), !ok);
    if (result.outcome == SendOutcome::NoWriteReply) {
        say(tr("The data went out, but it is not known whether the instrument took it. Read the slot or "
               "bank back to find out."),
            true);
    }
    return ok;
}

bool DeviceController::confirmed(const QString& question) {
    const int channel = app_.sysexChannel();
    if (!confirmSend || !confirmSend(question)) {
        return refuse(tr("Nothing sent."));
    }
    if (!app_.bankWritingEnabled() || app_.sysexChannel() != channel) {
        return refuse(
            tr("Nothing sent: SysEx writing or the unit channel changed while the question was open."));
    }
    return true;
}

bool DeviceController::sendSlot(SlotRef slot, bool waitForReply) {
    if (!app_.bankWritingEnabled()) {
        return refuse(tr("Nothing sent: SysEx writing is off. Turn on \"Enable Bank and SysEx Writing\" for "
                         "this session first."));
    }
    const PresetPtr preset = slot.valid() ? app_.workspace().at(slot) : PresetPtr();
    if (!preset) {
        return refuse(tr("Nothing sent: the slot is empty."));
    }
    if (!preset->usable() || preset->single.validationState != ValidationState::Valid) {
        return refuse(tr("Nothing sent: only a preset that reads as Valid is sent."));
    }
    const QString label = toQString(slot.label());
    const QString name = toQString(preset->single.name).trimmed();
    if (!confirmed(tr("\"%1\" will be sent to %2 of the instrument and replaces what is there in its "
                      "working memory.")
                       .arg(name, label))) {
        return false;
    }
    const std::vector<std::uint8_t> patch = preset->single.rawPayload;
    return start(tr("Sending \"%1\" to %2").arg(name, label), true, waitForReply,
                 [this, slot, patch, waitForReply, label](device::K5000Session& session) {
                     const device::SendResult result =
                         session.sendSingle(deviceBank(slot.bank), slot.slot, patch, waitForReply, &cancel_);
                     return Completion([this, result, label] { return reportSend(result, label); });
                 });
}

bool DeviceController::sendBank(BankId bank, bool waitForReply) {
    if (!app_.bankWritingEnabled()) {
        return refuse(tr("Nothing sent: SysEx writing is off. Turn on \"Enable Bank and SysEx Writing\" for "
                         "this session first."));
    }
    const BankContent content = bankContent(app_.workspace(), bank);
    if (!content.ok) {
        return refuse(tr("Nothing sent: %1.").arg(toQString(content.message)));
    }
    const QChar letter = QLatin1Char(bankLetter(bank));
    if (!confirmed(tr("Bank %1 with %n preset(s) will be sent to the instrument. A bank dump replaces the "
                      "whole Bank %1 in its working memory, including slots that are empty here.",
                      nullptr, static_cast<int>(content.slots.size()))
                       .arg(letter))) {
        return false;
    }
    std::vector<sysex::BlockEntry> entries;
    for (const auto& [slot, patch] : content.slots) {
        entries.push_back({slot, patch});
    }
    const QString what = tr("Bank %1").arg(letter);
    return start(tr("Sending Bank %1 (%2 bytes; this can take a minute)").arg(letter).arg(content.bytes),
                 true, waitForReply,
                 [this, bank, entries, waitForReply, what](device::K5000Session& session) {
                     const device::SendResult result =
                         session.sendSingleBank(deviceBank(bank), entries, waitForReply, &cancel_);
                     return Completion([this, result, what] { return reportSend(result, what); });
                 });
}

bool DeviceController::sendMulti(const kc1::Multi& multi, int number, bool waitForReply) {
    if (!app_.bankWritingEnabled()) {
        return refuse(tr("Nothing sent: SysEx writing is off. Turn on \"Enable Bank and SysEx Writing\" for "
                         "this session first."));
    }
    if (number < 0 || number >= sysex::kMultisPerBank) {
        return refuse(tr("Nothing sent: there is no such Multi number."));
    }
    if (multi.validationState != ValidationState::Valid || multi.rawPayload.size() != kc1::kMultiSize) {
        return refuse(tr("Nothing sent: only a Multi that reads as Valid is sent."));
    }
    const QString name = toQString(multi.trimmedName());
    const QString label = tr("Multi %1").arg(number + 1);
    if (!confirmed(tr("\"%1\" will be sent to %2 of the instrument and replaces what is there in its "
                      "working memory. Its sections refer to bank slots of the instrument, not to the "
                      "workspace.")
                       .arg(name, label))) {
        return false;
    }
    const std::vector<std::uint8_t> bytes = multi.rawPayload;
    return start(tr("Sending \"%1\" to %2").arg(name, label), true, waitForReply,
                 [this, number, bytes, waitForReply, label](device::K5000Session& session) {
                     const device::SendResult result =
                         session.sendMulti(number, bytes, waitForReply, &cancel_);
                     return Completion([this, result, label] { return reportSend(result, label); });
                 });
}

bool DeviceController::sendMultiBank(const std::vector<kc1::Multi>& multis, const std::vector<int>& numbers,
                                     const QString& fileName, bool waitForReply) {
    if (!app_.bankWritingEnabled()) {
        return refuse(tr("Nothing sent: SysEx writing is off. Turn on \"Enable Bank and SysEx Writing\" for "
                         "this session first."));
    }
    if (multis.size() != static_cast<std::size_t>(sysex::kMultisPerBank) || numbers.size() != multis.size()) {
        return refuse(tr("Nothing sent: a Multi bank is exactly 64 Multis, and %1 holds %2.")
                          .arg(fileName)
                          .arg(multis.size()));
    }
    std::vector<std::uint8_t> bytes;
    bytes.reserve(kc1::kBankSize);
    for (std::size_t i = 0; i < multis.size(); ++i) {
        if (numbers[i] != static_cast<int>(i)) {
            return refuse(
                tr("Nothing sent: the Multis of %1 are not numbered 1 to 64 in order.").arg(fileName));
        }
        if (multis[i].validationState != ValidationState::Valid ||
            multis[i].rawPayload.size() != kc1::kMultiSize) {
            return refuse(
                tr("Nothing sent: Multi %1 of %2 does not read as Valid.").arg(i + 1).arg(fileName));
        }
        bytes.insert(bytes.end(), multis[i].rawPayload.begin(), multis[i].rawPayload.end());
    }
    if (!confirmed(tr("All 64 Multis of %1 will be sent to the instrument and replace every Multi in its "
                      "working memory.")
                       .arg(fileName))) {
        return false;
    }
    const QString what = tr("The 64 Multis of %1").arg(fileName);
    return start(tr("Sending the 64 Multis of %1").arg(fileName), true, waitForReply,
                 [this, bytes, waitForReply, what](device::K5000Session& session) {
                     const device::SendResult result = session.sendMultiBank(bytes, waitForReply, &cancel_);
                     return Completion([this, result, what] { return reportSend(result, what); });
                 });
}

} // namespace k5000::gui