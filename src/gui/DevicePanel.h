#pragma once

// The SysEx destination: the K5000 on a MIDI port. It holds no state of its
// own; every button calls DeviceController.

#include "DeviceController.h"

#include <QFrame>

class QCheckBox;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;

namespace k5000::gui {

class DevicePanel : public QFrame {
    Q_OBJECT

public:
    DevicePanel(DeviceController& device, AppController& app, QWidget* parent = nullptr);

    /// The slot the address fields name.
    [[nodiscard]] library::SlotRef address() const;
    void setAddress(library::SlotRef slot);

    [[nodiscard]] QComboBox* inputBox() const noexcept { return input_; }
    [[nodiscard]] QComboBox* outputBox() const noexcept { return output_; }
    [[nodiscard]] QPushButton* connectButton() const noexcept { return connect_; }
    [[nodiscard]] QPushButton* identifyButton() const noexcept { return identify_; }
    [[nodiscard]] QPushButton* receiveSingleButton() const noexcept { return receiveSingle_; }
    [[nodiscard]] QPushButton* receiveBankButton() const noexcept { return receiveBank_; }
    [[nodiscard]] QPushButton* receiveManualButton() const noexcept { return receiveManual_; }
    [[nodiscard]] QPushButton* receiveMultisButton() const noexcept { return receiveMultis_; }
    [[nodiscard]] QPushButton* sendSlotButton() const noexcept { return sendSlot_; }
    [[nodiscard]] QPushButton* sendBankButton() const noexcept { return sendBank_; }
    [[nodiscard]] QPushButton* cancelButton() const noexcept { return cancel_; }
    [[nodiscard]] QCheckBox* placeBox() const noexcept { return place_; }
    [[nodiscard]] QCheckBox* waitReplyBox() const noexcept { return waitReply_; }
    [[nodiscard]] QPlainTextEdit* log() const noexcept { return log_; }
    [[nodiscard]] QLabel* status() const noexcept { return status_; }

protected:
    void showEvent(QShowEvent* event) override;

private:
    void refresh();
    void fillPorts();

    DeviceController& device_;
    AppController& app_;
    QLabel* backend_;
    QLabel* status_;
    QComboBox* input_;
    QComboBox* output_;
    QPushButton* refresh_;
    QPushButton* connect_;
    QPushButton* identify_;
    QComboBox* bank_;
    QSpinBox* slot_;
    QCheckBox* place_;
    QPushButton* receiveSingle_;
    QPushButton* receiveBank_;
    QPushButton* receiveManual_;
    QPushButton* receiveMultis_;
    QCheckBox* waitReply_;
    QPushButton* sendSlot_;
    QPushButton* sendBank_;
    QLabel* sendHint_;
    QPushButton* cancel_;
    QPlainTextEdit* log_;
};

} // namespace k5000::gui