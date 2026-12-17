#pragma once

// The slot grid of one bank: 128 cards in slot order, always. There is no view
// sort here - the position of a card IS its slot number.

#include "Models.h"

#include <QListView>
#include <QStyledItemDelegate>

#include <optional>

namespace k5000::gui {

enum class Density { Compact = 0, Normal = 1, Detailed = 2 };

class SlotDelegate : public QStyledItemDelegate {
    Q_OBJECT

public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void setDensity(Density density) { density_ = density; }
    [[nodiscard]] Density density() const noexcept { return density_; }
    void setDropRow(int row) { dropRow_ = row; }

    /// Narrowest useful card at the current density. The view widens cards
    /// from here so that a whole number of columns fills its width.
    [[nodiscard]] int minimumCardWidth() const noexcept;
    void setCardWidth(int width) { cardWidth_ = width; }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;

private:
    Density density_ = Density::Normal;
    int dropRow_ = -1;
    int cardWidth_ = 0;
};

class BankView : public QListView {
    Q_OBJECT

public:
    explicit BankView(BankModel& model, QWidget* parent = nullptr);

    [[nodiscard]] BankModel& bankModel() const noexcept { return model_; }
    [[nodiscard]] std::vector<library::SlotRef> selectedSlots() const;
    /// The slot a paste lands on: the current card, else the first selected.
    [[nodiscard]] std::optional<library::SlotRef> targetSlot() const;

    void setDensity(Density density);
    [[nodiscard]] Density density() const noexcept { return delegate_->density(); }

Q_SIGNALS:
    /// Ctrl+Wheel: +1 for more detail, -1 for less.
    void densityStepRequested(int step);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    [[nodiscard]] bool acceptable(const QMimeData* mime) const;
    void setDropRow(int row);
    void fitCardsToWidth();

    BankModel& model_;
    SlotDelegate* delegate_;
};

} // namespace k5000::gui
