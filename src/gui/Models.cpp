#include "Models.h"

#include "Convert.h"

#include <QColor>
#include <QDataStream>
#include <QIODevice>
#include <QLocale>
#include <QMimeData>
#include <QUrl>

#include <set>

namespace k5000::gui {

using namespace k5000::library;

namespace {

/// Reads the header shared by both payloads. False unless the payload was
/// produced by this instance and announces a plausible number of entries.
bool readHeader(QDataStream& stream, quint64 instance, quint32 limit, quint32& count) {
    quint64 origin = 0;
    stream >> origin >> count;
    return stream.status() == QDataStream::Ok && origin == instance && count >= 1 && count <= limit;
}

} // namespace

QByteArray encodePresetIds(const std::vector<PresetPtr>& presets, quint64 instance) {
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    stream << instance << static_cast<quint32>(presets.size());
    for (const PresetPtr& preset : presets) {
        stream << static_cast<quint64>(preset->id);
    }
    return bytes;
}

std::vector<PresetPtr> decodePresetIds(const QByteArray& data, const Library& library, quint64 instance) {
    std::vector<PresetPtr> presets;
    QDataStream stream(data);
    quint32 count = 0;
    if (!readHeader(stream, instance, static_cast<quint32>(library.size()), count)) {
        return {};
    }
    for (quint32 i = 0; i < count; ++i) {
        quint64 id = 0;
        stream >> id;
        PresetPtr preset = stream.status() == QDataStream::Ok ? library.find(id) : nullptr;
        if (!preset) {
            return {};
        }
        presets.push_back(std::move(preset));
    }
    return stream.atEnd() ? presets : std::vector<PresetPtr>{};
}

QByteArray encodeSlots(const std::vector<SlotRef>& slots, quint64 instance) {
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    stream << instance << static_cast<quint32>(slots.size());
    for (const SlotRef& ref : slots) {
        stream << static_cast<quint8>(ref.bank) << static_cast<qint32>(ref.slot);
    }
    return bytes;
}

std::vector<SlotRef> decodeSlots(const QByteArray& data, quint64 instance) {
    std::vector<SlotRef> slots;
    QDataStream stream(data);
    quint32 count = 0;
    if (!readHeader(stream, instance, static_cast<quint32>(kBankCount * kSlotsPerBank), count)) {
        return {};
    }
    for (quint32 i = 0; i < count; ++i) {
        quint8 bank = 0;
        qint32 slot = 0;
        stream >> bank >> slot;
        const SlotRef ref{static_cast<BankId>(bank < kBankCount ? bank : 0), slot};
        if (stream.status() != QDataStream::Ok || bank >= kBankCount || !ref.valid()) {
            return {};
        }
        slots.push_back(ref);
    }
    return stream.atEnd() ? slots : std::vector<SlotRef>{};
}

bool isInternalDrag(const QMimeData* data) {
    return data != nullptr && (data->hasFormat(QString::fromLatin1(kPresetMime)) ||
                               data->hasFormat(QString::fromLatin1(kSlotMime)));
}

QString statusText(const Preset& preset) {
    if (preset.sourceState != SourceState::Present) {
        return toQString(library::toString(preset.sourceState));
    }
    if (preset.containerSuspect) {
        return QObject::tr("Bank base suspect");
    }
    switch (preset.single.validationState) {
    case ValidationState::Valid:
        return QObject::tr("Valid");
    case ValidationState::ChecksumMismatch:
        return QObject::tr("Checksum mismatch");
    case ValidationState::UnsupportedVariant:
        return QObject::tr("Unsupported variant");
    case ValidationState::StructurallyAmbiguous:
        return QObject::tr("Ambiguous structure");
    case ValidationState::Truncated:
        return QObject::tr("Truncated");
    case ValidationState::Malformed:
        return QObject::tr("Malformed");
    }
    return QObject::tr("Malformed");
}

QString sourceText(const Preset& preset) {
    return toQString(preset.sourceFile.filename());
}

// --- LibraryModel -----------------------------------------------------------

LibraryModel::LibraryModel(AppController& controller, QObject* parent)
    : QAbstractTableModel(parent), controller_(controller) {
    // The library has already grown when this arrives; `shown_` is what makes
    // the row count change inside begin/endInsertRows, as views require.
    connect(&controller_, &AppController::presetsAdded, this, [this](int first, int last) {
        beginInsertRows({}, first, last);
        shown_ = last + 1;
        endInsertRows();
    });
    shown_ = static_cast<int>(controller_.library().size());
    // Removal, undo of a removal, and opening a project rewrite the list.
    connect(&controller_, &AppController::libraryAboutToReset, this, [this] { beginResetModel(); });
    connect(&controller_, &AppController::libraryReset, this, [this] {
        shown_ = static_cast<int>(controller_.library().size());
        endResetModel();
    });
}

int LibraryModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : shown_;
}

int LibraryModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : ColumnCount;
}

PresetPtr LibraryModel::presetAt(int row) const {
    const auto& presets = controller_.library().presets();
    return (row >= 0 && row < shown_ && static_cast<std::size_t>(row) < presets.size())
               ? presets[static_cast<std::size_t>(row)]
               : nullptr;
}

QVariant LibraryModel::data(const QModelIndex& index, int role) const {
    const PresetPtr preset = presetAt(index.row());
    if (!index.isValid() || !preset) {
        return {};
    }

    if (role == Qt::DisplayRole) {
        switch (index.column()) {
        case NameColumn:
            return toQString(preset->single.trimmedName());
        case SlotColumn:
            // A loose KA1 has no slot. An em dash says so; a number would be invented.
            return preset->sourceSlot ? toQString(preset->sourceSlotLabel()) : QStringLiteral("\u2014");
        case SourceColumn:
            return sourceText(*preset);
        case CompositionColumn:
            return toQString(preset->composition());
        case SizeColumn:
            return QLocale().toString(static_cast<qulonglong>(preset->size()));
        case StatusColumn:
            return statusText(*preset);
        default:
            return {};
        }
    }
    if (role == Qt::ToolTipRole) {
        QString tip = toQString(preset->sourceFile);
        if (preset->sourceSlot) {
            tip += preset->container == library::ContainerKind::SyxDump
                       ? tr("\nSlot %1 of the SysEx dump").arg(toQString(preset->sourceSlotLabel()))
                       : tr("\nSlot %1 of the bank file").arg(toQString(preset->sourceSlotLabel()));
        }
        if (preset->sourceState == SourceState::Missing) {
            tip += tr("\nThe source could not be found when the project was opened. Placeholder only.");
        } else if (preset->sourceState == SourceState::Changed) {
            tip +=
                tr("\nThe source no longer reads as the bytes the project recorded. Placeholder only. To use "
                   "what the file holds now, import it again - for a bank file, first remove its other "
                   "entries from the Library.");
        } else if (!preset->usable()) {
            tip += tr("\nListed for inspection only: cannot be placed in a bank or exported.");
        }
        for (const Diagnostic& diagnostic : preset->single.diagnostics) {
            tip += QLatin1Char('\n') + toQString(diagnostic.message());
        }
        return tip;
    }
    if (role == Qt::TextAlignmentRole && (index.column() == SizeColumn || index.column() == SlotColumn)) {
        return QVariant::fromValue(Qt::AlignRight | Qt::AlignVCenter);
    }
    if (role == Qt::ForegroundRole) {
        if (!preset->usable()) {
            return QColor(0x92, 0x9a, 0xa7);
        }
        if (index.column() == StatusColumn && preset->single.validationState != ValidationState::Valid) {
            return QColor(0xd7, 0xb3, 0x6b);
        }
    }
    if (role == Qt::UserRole) {
        return QVariant::fromValue(static_cast<qulonglong>(preset->id));
    }
    return {};
}

QVariant LibraryModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation == Qt::Horizontal && role == Qt::ToolTipRole) {
        switch (section) {
        case SlotColumn:
            return tr("Slot inside the source bank file. A standalone KA1 has none.");
        case CompositionColumn:
            return tr("Sound sources: additive (ADD) and sample-based (PCM).");
        case SizeColumn:
            return tr("Size of the preset in bytes.");
        default:
            return {};
        }
    }
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return QAbstractTableModel::headerData(section, orientation, role);
    }
    switch (section) {
    case NameColumn:
        return tr("Name");
    case SlotColumn:
        return tr("Slot");
    case SourceColumn:
        return tr("Source");
    case CompositionColumn:
        return tr("Sources");
    case SizeColumn:
        return tr("Bytes");
    case StatusColumn:
        return tr("Status");
    default:
        return {};
    }
}

Qt::ItemFlags LibraryModel::flags(const QModelIndex& index) const {
    Qt::ItemFlags flags = QAbstractTableModel::flags(index);
    const PresetPtr preset = presetAt(index.row());
    if (preset && preset->usable()) {
        flags |= Qt::ItemIsDragEnabled;
    }
    return flags;
}

QStringList LibraryModel::mimeTypes() const {
    return {QString::fromLatin1(kPresetMime)};
}

QMimeData* LibraryModel::mimeData(const QModelIndexList& indexes) const {
    // One entry per row, in the order the rows were handed over (the view's
    // visual order), whatever number of columns each row contributed.
    std::vector<PresetPtr> presets;
    std::set<int> seen;
    for (const QModelIndex& index : indexes) {
        if (seen.insert(index.row()).second) {
            if (PresetPtr preset = presetAt(index.row()); preset && preset->usable()) {
                presets.push_back(std::move(preset));
            }
        }
    }
    if (presets.empty()) {
        return nullptr;
    }
    auto* mime = new QMimeData;
    mime->setData(QString::fromLatin1(kPresetMime), encodePresetIds(presets, controller_.instanceToken()));
    // For a drop outside the application: the same presets as KA1 files.
    std::vector<ExportItem> items;
    for (const PresetPtr& preset : presets) {
        items.push_back({preset, suggestedFileName(*preset)});
    }
    if (const QList<QUrl> files = controller_.filesForDrag(items); !files.isEmpty()) {
        mime->setUrls(files);
    }
    return mime;
}

// --- LibraryProxyModel ------------------------------------------------------

LibraryProxyModel::LibraryProxyModel(QObject* parent) : QSortFilterProxyModel(parent) {
    setDynamicSortFilter(true);
}

void LibraryProxyModel::setQuery(const QString& query) {
    const std::string text = query.toStdString();
    if (text == query_) {
        return;
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
    beginFilterChange();
    query_ = text;
    endFilterChange(Direction::Rows);
#else
    query_ = text;
    invalidateFilter();
#endif
}

PresetPtr LibraryProxyModel::presetAt(const QModelIndex& proxyIndex) const {
    const auto* model = qobject_cast<const LibraryModel*>(sourceModel());
    return (model != nullptr && proxyIndex.isValid()) ? model->presetAt(mapToSource(proxyIndex).row())
                                                      : nullptr;
}

bool LibraryProxyModel::filterAcceptsRow(int sourceRow, const QModelIndex&) const {
    const auto* model = qobject_cast<const LibraryModel*>(sourceModel());
    const PresetPtr preset = model != nullptr ? model->presetAt(sourceRow) : nullptr;
    return preset && matchesQuery(*preset, query_);
}

bool LibraryProxyModel::lessThan(const QModelIndex& left, const QModelIndex& right) const {
    const auto* model = qobject_cast<const LibraryModel*>(sourceModel());
    if (model == nullptr) {
        return false;
    }
    const PresetPtr a = model->presetAt(left.row());
    const PresetPtr b = model->presetAt(right.row());
    if (!a || !b) {
        return false;
    }
    SortKey key = SortKey::Name;
    switch (left.column()) {
    case LibraryModel::SlotColumn:
        key = SortKey::SourceSlot;
        break;
    case LibraryModel::SourceColumn:
        key = SortKey::Source;
        break;
    case LibraryModel::CompositionColumn:
        key = SortKey::Composition;
        break;
    case LibraryModel::SizeColumn:
        key = SortKey::Size;
        break;
    case LibraryModel::StatusColumn:
        key = SortKey::Status;
        break;
    default:
        break;
    }
    return library::lessThan(*a, *b, key);
}

// --- BankModel ----------------------------------------------------------------

BankModel::BankModel(AppController& controller, BankId bank, QObject* parent)
    : QAbstractListModel(parent), controller_(controller), bank_(bank) {
    connect(&controller_, &AppController::workspaceChanged, this, &BankModel::refresh);
    connect(&controller_, &AppController::clipboardChanged, this, &BankModel::refresh);
}

void BankModel::refresh() {
    Q_EMIT dataChanged(index(0), index(kSlotsPerBank - 1));
}

PresetPtr BankModel::presetAt(int row) const {
    return controller_.workspace().at(slotRef(row));
}

int BankModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : kSlotsPerBank;
}

QVariant BankModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= kSlotsPerBank) {
        return {};
    }
    const SlotRef ref = slotRef(index.row());
    const PresetPtr preset = presetAt(index.row());

    switch (role) {
    case SlotLabelRole:
        return toQString(ref.label());
    case OccupiedRole:
        return preset != nullptr;
    case CutRole:
        return controller_.isCut(ref);
    case Qt::DisplayRole:
    case NameRole:
        return preset ? toQString(preset->single.trimmedName()) : QString();
    case SourceRole:
        if (!preset) {
            return QString();
        }
        {
            QString text =
                preset->sourceSlot
                    ? tr("%1 \u00b7 %2").arg(sourceText(*preset), toQString(preset->sourceSlotLabel()))
                    : sourceText(*preset);
            if (preset->sourceState != SourceState::Present) {
                // Visible at every density that shows a second line.
                text = tr("%1 \u00b7 %2").arg(statusText(*preset).toUpper(), text);
            }
            return text;
        }
    case DetailRole:
        if (!preset) {
            return QString();
        }
        return tr("%1 \u00b7 %2 bytes \u00b7 %3")
            .arg(toQString(preset->composition()),
                 QLocale().toString(static_cast<qulonglong>(preset->size())), statusText(*preset));
    case ProblemRole:
        return preset && (preset->sourceState != SourceState::Present ||
                          preset->single.validationState != ValidationState::Valid);
    case Qt::ToolTipRole:
        if (!preset) {
            return tr("%1 - empty").arg(toQString(ref.label()));
        }
        return tr("%1  %2\n%3\n%4, %5 bytes, %6")
            .arg(toQString(ref.label()), toQString(preset->single.trimmedName()),
                 toQString(preset->sourceFile), toQString(preset->composition()),
                 QLocale().toString(static_cast<qulonglong>(preset->size())), statusText(*preset));
    case Qt::AccessibleTextRole:
        return preset ? tr("%1 %2").arg(toQString(ref.label()), toQString(preset->single.trimmedName()))
                      : tr("%1 empty").arg(toQString(ref.label()));
    default:
        return {};
    }
}

Qt::ItemFlags BankModel::flags(const QModelIndex& index) const {
    if (!index.isValid()) {
        return Qt::NoItemFlags;
    }
    Qt::ItemFlags flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDropEnabled;
    if (presetAt(index.row())) {
        flags |= Qt::ItemIsDragEnabled;
    }
    return flags;
}

QStringList BankModel::mimeTypes() const {
    return {QString::fromLatin1(kSlotMime), QString::fromLatin1(kPresetMime),
            QStringLiteral("text/uri-list")};
}

QMimeData* BankModel::mimeData(const QModelIndexList& indexes) const {
    std::vector<SlotRef> slots;
    for (const QModelIndex& index : indexes) {
        if (presetAt(index.row())) {
            slots.push_back(slotRef(index.row()));
        }
    }
    if (slots.empty()) {
        return nullptr;
    }
    auto* mime = new QMimeData;
    mime->setData(QString::fromLatin1(kSlotMime), encodeSlots(slots, controller_.instanceToken()));
    // For a drop outside the application: the same presets as KA1 files,
    // named with their slot ("A001_Name.KA1").
    std::vector<ExportItem> items;
    for (const SlotRef& ref : slots) {
        const PresetPtr preset = presetAt(ref.slot);
        items.push_back({preset, suggestedFileName(*preset, ref)});
    }
    if (const QList<QUrl> files = controller_.filesForDrag(items); !files.isEmpty()) {
        mime->setUrls(files);
    }
    return mime;
}

bool BankModel::handleDrop(const QMimeData* data, int row, bool copy) {
    if (data == nullptr) {
        return false;
    }
    const SlotRef target = slotRef(row);
    // A drag of this application also carries files for the file manager, so
    // the internal payloads are looked at first.
    if (!isInternalDrag(data)) {
        if (!data->hasUrls()) {
            return false;
        }
        QStringList paths;
        for (const QUrl& url : data->urls()) {
            if (url.isLocalFile()) {
                paths.push_back(url.toLocalFile());
            }
        }
        if (paths.isEmpty()) {
            return false;
        }
        // Files from the file manager are imported into the Library, and on a
        // slot also placed from that slot on - whole or not at all, and never
        // over an occupied slot. Between the cards they go to the Library only.
        if (target.valid()) {
            controller_.dropFilesOnSlot(paths, target);
        } else {
            controller_.startImport(paths);
        }
        return true;
    }
    if (!target.valid()) {
        return false;
    }
    if (data->hasFormat(QString::fromLatin1(kSlotMime))) {
        const auto slots =
            decodeSlots(data->data(QString::fromLatin1(kSlotMime)), controller_.instanceToken());
        if (slots.empty()) {
            controller_.reportForeignDrop();
            return false;
        }
        return copy ? controller_.copySlotsTo(slots, target) : controller_.moveSlots(slots, target);
    }
    if (data->hasFormat(QString::fromLatin1(kPresetMime))) {
        const auto presets = decodePresetIds(data->data(QString::fromLatin1(kPresetMime)),
                                             controller_.library(), controller_.instanceToken());
        if (presets.empty()) {
            controller_.reportForeignDrop();
            return false;
        }
        return controller_.placeAt(presets, target);
    }
    return false;
}

} // namespace k5000::gui
