#include "BankView.h"

#include "Theme.h"

#include <QDragEnterEvent>
#include <QMimeData>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>

namespace k5000::gui {

using namespace k5000::library;

void SlotDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option,
                         const QModelIndex& index) const {
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);

    const bool occupied = index.data(BankModel::OccupiedRole).toBool();
    const bool selected = option.state.testFlag(QStyle::State_Selected);
    const bool current = option.state.testFlag(QStyle::State_HasFocus);
    const bool cut = index.data(BankModel::CutRole).toBool();
    const bool dropTarget = index.row() == dropRow_;

    const QRectF card = QRectF(option.rect).adjusted(2.5, 2.5, -2.5, -2.5);
    if (cut) {
        painter->setOpacity(0.45);
    }

    QColor fill = occupied ? theme::kCard : theme::kPanel;
    if (selected) {
        fill = QColor(0x3a, 0x34, 0x24);
    }
    QPen border(occupied ? theme::kLine : QColor(0x26, 0x2b, 0x33), 1.0);
    if (!occupied) {
        border.setStyle(Qt::DashLine);
    }
    if (selected || dropTarget) {
        border = QPen(theme::kAccent, dropTarget ? 2.0 : 1.2);
    } else if (current) {
        border = QPen(theme::kMuted, 1.0);
    }
    painter->setPen(border);
    painter->setBrush(fill);
    painter->drawRoundedRect(card, 6, 6);

    const QRectF inner = card.adjusted(8, 5, -8, -5);
    QFont small = option.font;
    small.setPointSizeF(std::max(7.0, option.font.pointSizeF() - 1.5));
    QFont bold = option.font;
    bold.setBold(true);
    const QFontMetricsF smallMetrics(small);
    const QFontMetricsF boldMetrics(bold);

    const QString label = index.data(BankModel::SlotLabelRole).toString();
    const QString name = index.data(BankModel::NameRole).toString();

    if (density_ == Density::Compact) {
        // One line: slot label, then the name.
        painter->setFont(small);
        painter->setPen(theme::kMuted);
        const qreal labelWidth = smallMetrics.horizontalAdvance(QStringLiteral("D000")) + 8;
        painter->drawText(QRectF(inner.left(), inner.top(), labelWidth, inner.height()),
                          Qt::AlignLeft | Qt::AlignVCenter, label);
        if (occupied) {
            painter->setFont(bold);
            painter->setPen(theme::kText);
            const QRectF nameRect(inner.left() + labelWidth, inner.top(), inner.width() - labelWidth,
                                  inner.height());
            painter->drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter,
                              boldMetrics.elidedText(name, Qt::ElideRight, nameRect.width()));
        }
        painter->restore();
        return;
    }

    qreal y = inner.top();
    painter->setFont(small);
    painter->setPen(index.data(BankModel::ProblemRole).toBool() ? theme::kAccent : theme::kMuted);
    painter->drawText(QRectF(inner.left(), y, inner.width(), smallMetrics.height()),
                      Qt::AlignLeft | Qt::AlignVCenter, label);
    y += smallMetrics.height() + 1;

    if (occupied) {
        painter->setFont(bold);
        painter->setPen(theme::kText);
        painter->drawText(QRectF(inner.left(), y, inner.width(), boldMetrics.height()),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          boldMetrics.elidedText(name, Qt::ElideRight, inner.width()));
        y += boldMetrics.height() + 1;

        painter->setFont(small);
        painter->setPen(theme::kMuted);
        painter->drawText(QRectF(inner.left(), y, inner.width(), smallMetrics.height()),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          smallMetrics.elidedText(index.data(BankModel::SourceRole).toString(),
                                                  Qt::ElideMiddle, inner.width()));
        y += smallMetrics.height() + 1;

        if (density_ == Density::Detailed) {
            painter->drawText(QRectF(inner.left(), y, inner.width(), smallMetrics.height()),
                              Qt::AlignLeft | Qt::AlignVCenter,
                              smallMetrics.elidedText(index.data(BankModel::DetailRole).toString(),
                                                      Qt::ElideRight, inner.width()));
        }
    }
    painter->restore();
}

int SlotDelegate::minimumCardWidth() const noexcept {
    switch (density_) {
    case Density::Compact:
        return 132;
    case Density::Normal:
        return 150;
    case Density::Detailed:
        return 230;
    }
    return 150;
}

QSize SlotDelegate::sizeHint(const QStyleOptionViewItem& option, const QModelIndex&) const {
    const int line = option.fontMetrics.height();
    const int width = std::max(cardWidth_, minimumCardWidth());
    switch (density_) {
    case Density::Compact:
        return {width, line + 16};
    case Density::Normal:
        return {width, line * 3 + 16};
    case Density::Detailed:
        return {width, line * 4 + 18};
    }
    return {width, line * 3 + 16};
}

BankView::BankView(BankModel& model, QWidget* parent)
    : QListView(parent), model_(model), delegate_(new SlotDelegate(this)) {
    setModel(&model_);
    setItemDelegate(delegate_);

    // IconMode resets several properties, so it comes first.
    setViewMode(QListView::IconMode);
    setFlow(QListView::LeftToRight);
    setWrapping(true);
    setResizeMode(QListView::Adjust);
    setMovement(QListView::Static);
    setUniformItemSizes(true);
    setSpacing(2);
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setSelectionRectVisible(true); // lasso selection from empty canvas
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn); // a stable width, so cards do not reflow twice
    setDragEnabled(true);
    setAcceptDrops(true);
    setDragDropMode(QAbstractItemView::DragDrop);
    // setMovement(Static) switched drops off on the viewport, and the viewport
    // is where drag events arrive. Without this line nothing can be dropped.
    viewport()->setAcceptDrops(true);
    setDefaultDropAction(Qt::MoveAction);
    setDropIndicatorShown(false); // the delegate draws the target card instead
    setContextMenuPolicy(Qt::CustomContextMenu);
    setMouseTracking(true);
}

std::vector<SlotRef> BankView::selectedSlots() const {
    std::vector<SlotRef> slots;
    const QModelIndexList indexes = selectionModel()->selectedIndexes();
    for (const QModelIndex& index : indexes) {
        slots.push_back(model_.slotRef(index.row()));
    }
    std::sort(slots.begin(), slots.end());
    return slots;
}

std::optional<SlotRef> BankView::targetSlot() const {
    if (currentIndex().isValid()) {
        return model_.slotRef(currentIndex().row());
    }
    const auto slots = selectedSlots();
    return slots.empty() ? std::nullopt : std::optional<SlotRef>(slots.front());
}

void BankView::setDensity(Density density) {
    if (delegate_->density() == density) {
        return;
    }
    delegate_->setDensity(density);
    fitCardsToWidth();
    viewport()->update();
}

void BankView::fitCardsToWidth() {
    // As many columns as fit at the minimum card width, then stretch the cards
    // so those columns use the whole row. Slot order is unaffected: the grid
    // is always row-major in slot order.
    const int gap = 2 * spacing();
    const int available = viewport()->width() - 2;
    const int columns = std::max(1, available / (delegate_->minimumCardWidth() + gap));
    delegate_->setCardWidth(available / columns - gap);
    // Item sizes are cached while uniform; force a fresh layout.
    scheduleDelayedItemsLayout();
}

void BankView::resizeEvent(QResizeEvent* event) {
    QListView::resizeEvent(event);
    fitCardsToWidth();
}

void BankView::wheelEvent(QWheelEvent* event) {
    if (event->modifiers().testFlag(Qt::ControlModifier)) {
        // Ctrl+Wheel changes the card density and nothing else. It never
        // touches stored data (specification section 14).
        if (event->angleDelta().y() != 0) {
            Q_EMIT densityStepRequested(event->angleDelta().y() > 0 ? 1 : -1);
        }
        event->accept();
        return;
    }
    QListView::wheelEvent(event);
}

bool BankView::acceptable(const QMimeData* mime) const {
    return mime != nullptr && (mime->hasFormat(QString::fromLatin1(kSlotMime)) ||
                               mime->hasFormat(QString::fromLatin1(kPresetMime)) || mime->hasUrls());
}

void BankView::setDropRow(int row) {
    delegate_->setDropRow(row);
    viewport()->update();
}

void BankView::dragEnterEvent(QDragEnterEvent* event) {
    if (acceptable(event->mimeData())) {
        event->acceptProposedAction();
    } else {
        event->ignore();
    }
}

void BankView::dragMoveEvent(QDragMoveEvent* event) {
    if (!acceptable(event->mimeData())) {
        event->ignore();
        return;
    }
    const QModelIndex index = indexAt(event->position().toPoint());
    const bool files = event->mimeData()->hasUrls();
    setDropRow(files ? -1 : index.row());
    if (files || index.isValid()) {
        event->acceptProposedAction();
    } else {
        event->ignore();
    }
}

void BankView::dragLeaveEvent(QDragLeaveEvent* event) {
    setDropRow(-1);
    QListView::dragLeaveEvent(event);
}

void BankView::dropEvent(QDropEvent* event) {
    setDropRow(-1);
    const QModelIndex index = indexAt(event->position().toPoint());
    const bool files = event->mimeData()->hasUrls();
    if (!acceptable(event->mimeData()) || (!files && !index.isValid())) {
        event->ignore();
        return;
    }
    const bool copy = event->modifiers().testFlag(Qt::ControlModifier);
    model_.handleDrop(event->mimeData(), index.row(), copy);

    // The model has already done everything through the controller. Reporting
    // a copy stops the source view from trying to remove "moved" rows itself.
    event->setDropAction(Qt::CopyAction);
    event->accept();
}

} // namespace k5000::gui
