#pragma once

// Qt item models over the Library and the bank workspace. They present state
// and translate drops into AppController calls; they hold no data of their own.

#include "AppController.h"

#include <QAbstractListModel>
#include <QAbstractTableModel>
#include <QSortFilterProxyModel>

class QMimeData;

namespace k5000::gui {

inline constexpr char kPresetMime[] = "application/x-k5000-preset-ids";
inline constexpr char kSlotMime[] = "application/x-k5000-slots";

// Internal drag payloads. Preset ids and slot addresses only mean something
// inside the application instance that produced them, so every payload starts
// with that instance's token and is rejected anywhere else. Decoding is all or
// nothing: a payload that is truncated, has trailing bytes, names an unknown
// preset or an invalid slot yields an empty result, never a usable prefix.
QByteArray encodePresetIds(const std::vector<library::PresetPtr>& presets, quint64 instance);
std::vector<library::PresetPtr> decodePresetIds(const QByteArray& data, const library::Library& library,
                                                quint64 instance);
QByteArray encodeSlots(const std::vector<library::SlotRef>& slots, quint64 instance);
std::vector<library::SlotRef> decodeSlots(const QByteArray& data, quint64 instance);

/// True when a drag carries presets or slots of this application. Such a drag
/// also carries KA1 files for the file manager (AppController::filesForDrag);
/// inside the application the internal payload always wins over those files.
[[nodiscard]] bool isInternalDrag(const QMimeData* data);

/// Text and tooltip for a validation state, shared by every view.
QString statusText(const library::Preset& preset);
QString sourceText(const library::Preset& preset);

class LibraryModel : public QAbstractTableModel {
    Q_OBJECT

public:
    enum Column {
        NameColumn,
        SlotColumn,
        SourceColumn,
        CompositionColumn,
        SizeColumn,
        StatusColumn,
        ColumnCount
    };

    explicit LibraryModel(AppController& controller, QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    QStringList mimeTypes() const override;
    QMimeData* mimeData(const QModelIndexList& indexes) const override;
    Qt::DropActions supportedDragActions() const override { return Qt::CopyAction; }

    [[nodiscard]] library::PresetPtr presetAt(int row) const;

private:
    AppController& controller_;
    /// Rows announced to views so far. The library grows before the model is
    /// told, so the row count is tracked here and only moves inside
    /// beginInsertRows/endInsertRows.
    int shown_ = 0;
};

/// View-only ordering and search. Sorting here never changes a slot.
class LibraryProxyModel : public QSortFilterProxyModel {
    Q_OBJECT

public:
    explicit LibraryProxyModel(QObject* parent = nullptr);

    void setQuery(const QString& query);
    [[nodiscard]] library::PresetPtr presetAt(const QModelIndex& proxyIndex) const;

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override;
    bool lessThan(const QModelIndex& left, const QModelIndex& right) const override;

private:
    std::string query_;
};

class BankModel : public QAbstractListModel {
    Q_OBJECT

public:
    enum Role {
        SlotLabelRole = Qt::UserRole + 1,
        OccupiedRole,
        NameRole,
        SourceRole,
        DetailRole,
        ProblemRole, ///< true when the preset's stored checksum does not match
        CutRole
    };

    BankModel(AppController& controller, library::BankId bank, QObject* parent = nullptr);

    [[nodiscard]] library::BankId bank() const noexcept { return bank_; }
    [[nodiscard]] library::SlotRef slotRef(int row) const noexcept { return {bank_, row}; }
    [[nodiscard]] library::PresetPtr presetAt(int row) const;

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    QStringList mimeTypes() const override;
    QMimeData* mimeData(const QModelIndexList& indexes) const override;
    Qt::DropActions supportedDragActions() const override { return Qt::MoveAction | Qt::CopyAction; }
    Qt::DropActions supportedDropActions() const override { return Qt::MoveAction | Qt::CopyAction; }

    /// The one entry point for anything dropped on slot `row`: presets dragged
    /// from the Library, slots dragged from either bank, or files dragged from
    /// the file manager, which are imported and placed from that slot on (row
    /// -1: imported only). `copy` asks for a copy of dragged slots, not a move.
    bool handleDrop(const QMimeData* data, int row, bool copy);

private:
    void refresh();

    AppController& controller_;
    library::BankId bank_;
};

} // namespace k5000::gui
