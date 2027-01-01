#include "Panels.h"

#include "Convert.h"
#include "k5000/ka1/Parser.h"
#include "k5000/kaa/Bank.h"

#include <QAction>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>

namespace k5000::gui {

using namespace k5000::library;

namespace {

/// Files dragged in from outside. A drag of this application's own presets
/// carries files too, for the file manager; with `ownDrags` false those do not
/// count, so that dragging a Library row over the Library imports nothing.
QStringList localPaths(const QMimeData* data, bool ownDrags = false) {
    QStringList paths;
    if (data != nullptr && data->hasUrls() && (ownDrags || !isInternalDrag(data))) {
        for (const QUrl& url : data->urls()) {
            if (url.isLocalFile()) {
                paths.push_back(url.toLocalFile());
            }
        }
    }
    return paths;
}

QString hexByte(std::uint8_t value) {
    return QStringLiteral("0x%1")
        .arg(value, 2, 16, QLatin1Char('0'))
        .toUpper()
        .replace(QLatin1Char('X'), QLatin1Char('x'));
}

QLabel* makeLabel(const QString& text, const char* objectName, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setObjectName(QString::fromLatin1(objectName));
    return label;
}

} // namespace

// --- LibraryView --------------------------------------------------------------

void LibraryView::dragEnterEvent(QDragEnterEvent* event) {
    if (!localPaths(event->mimeData()).isEmpty()) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    } else {
        event->ignore();
    }
}

void LibraryView::dragMoveEvent(QDragMoveEvent* event) {
    if (!localPaths(event->mimeData()).isEmpty()) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    } else {
        event->ignore();
    }
}

void LibraryView::dropEvent(QDropEvent* event) {
    const QStringList paths = localPaths(event->mimeData());
    if (paths.isEmpty()) {
        event->ignore();
        return;
    }
    // Copy, never move: dropping a file here must not make the file manager
    // think it may delete the original.
    event->setDropAction(Qt::CopyAction);
    event->accept();
    Q_EMIT pathsDropped(paths);
}

// --- LibraryPanel -------------------------------------------------------------

LibraryPanel::LibraryPanel(AppController& controller, QWidget* parent)
    : QFrame(parent), controller_(controller), model_(new LibraryModel(controller, this)),
      proxy_(new LibraryProxyModel(this)), view_(new LibraryView(this)), search_(new QLineEdit(this)),
      count_(makeLabel({}, "panelStat", this)) {
    setObjectName(QStringLiteral("panel"));
    proxy_->setSourceModel(model_);

    search_->setPlaceholderText(tr("Search name or source file"));
    search_->setClearButtonEnabled(true);
    search_->setAccessibleName(tr("Search library"));
    connect(search_, &QLineEdit::textChanged, proxy_, &LibraryProxyModel::setQuery);

    view_->setModel(proxy_);
    view_->setAccessibleName(tr("Library"));
    view_->setSelectionBehavior(QAbstractItemView::SelectRows);
    view_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    view_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view_->setAlternatingRowColors(true);
    view_->setShowGrid(false);
    view_->setWordWrap(false);
    view_->setSortingEnabled(true);
    view_->sortByColumn(LibraryModel::NameColumn, Qt::AscendingOrder);
    view_->verticalHeader()->hide();
    view_->verticalHeader()->setDefaultSectionSize(view_->fontMetrics().height() + 10);
    view_->horizontalHeader()->setHighlightSections(false);
    view_->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    view_->horizontalHeader()->setSectionResizeMode(LibraryModel::StatusColumn, QHeaderView::Stretch);
    view_->horizontalHeader()->setMinimumSectionSize(36);
    view_->setColumnWidth(LibraryModel::NameColumn, 96);
    view_->setColumnWidth(LibraryModel::SlotColumn, 44);
    view_->setColumnWidth(LibraryModel::SourceColumn, 112);
    view_->setColumnWidth(LibraryModel::CompositionColumn, 104);
    view_->setColumnWidth(LibraryModel::SizeColumn, 54);
    view_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    view_->setDragEnabled(true);
    view_->setAcceptDrops(true);
    view_->setDragDropMode(QAbstractItemView::DragDrop);
    view_->setDefaultDropAction(Qt::CopyAction);
    view_->setDropIndicatorShown(false);
    view_->setContextMenuPolicy(Qt::CustomContextMenu);

    auto* header = new QHBoxLayout;
    header->addWidget(makeLabel(tr("Library"), "panelTitle", this));
    header->addStretch(1);
    header->addWidget(count_);

    auto* hint =
        makeLabel(tr("Sorting and searching here change only this list - never a slot."), "hint", this);
    hint->setWordWrap(true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);
    layout->addLayout(header);
    layout->addWidget(search_);
    layout->addWidget(view_, 1);
    layout->addWidget(hint);

    connect(proxy_, &QAbstractItemModel::rowsInserted, this, &LibraryPanel::updateCount);
    connect(proxy_, &QAbstractItemModel::rowsRemoved, this, &LibraryPanel::updateCount);
    connect(proxy_, &QAbstractItemModel::modelReset, this, &LibraryPanel::updateCount);
    connect(proxy_, &QAbstractItemModel::layoutChanged, this, &LibraryPanel::updateCount);
    updateCount();
}

void LibraryPanel::updateCount() {
    const int shown = proxy_->rowCount();
    const int total = model_->rowCount();
    count_->setText(shown == total ? tr("%n preset(s)", nullptr, total)
                                   : tr("%1 of %2").arg(shown).arg(total));
}

std::vector<PresetPtr> LibraryPanel::selectedPresets() const {
    QModelIndexList rows = view_->selectionModel()->selectedRows();
    std::sort(rows.begin(), rows.end(),
              [](const QModelIndex& a, const QModelIndex& b) { return a.row() < b.row(); });
    std::vector<PresetPtr> presets;
    for (const QModelIndex& index : rows) {
        if (PresetPtr preset = proxy_->presetAt(index)) {
            presets.push_back(std::move(preset));
        }
    }
    return presets;
}

PresetPtr LibraryPanel::currentPreset() const {
    return proxy_->presetAt(view_->currentIndex());
}

// --- BankPanel ----------------------------------------------------------------

BankPanel::BankPanel(AppController& controller, BankId bank, QWidget* parent)
    : QFrame(parent), controller_(controller), bank_(bank), model_(new BankModel(controller, bank, this)),
      view_(new BankView(*model_, this)), stats_(makeLabel({}, "panelStat", this)),
      warning_(makeLabel({}, "capacityWarning", this)) {
    setObjectName(QStringLiteral("panel"));
    view_->setAccessibleName(tr("Bank %1 slots").arg(QLatin1Char(bankLetter(bank))));

    auto* header = new QHBoxLayout;
    header->addWidget(makeLabel(tr("Bank %1").arg(QLatin1Char(bankLetter(bank))), "panelTitle", this));
    header->addStretch(1);
    header->addWidget(stats_);

    warning_->setWordWrap(true);
    warning_->hide();

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);
    layout->addLayout(header);
    layout->addWidget(warning_);
    layout->addWidget(view_, 1);

    connect(&controller_, &AppController::workspaceChanged, this, &BankPanel::updateHeader);
    updateHeader();
}

void BankPanel::updateHeader() {
    const Workspace& workspace = controller_.workspace();
    const std::size_t used = workspace.usedBytes(bank_);
    const QLocale locale;
    // Used and free budget are always shown (decision Q3).
    stats_->setText(tr("%1 / %2 slots  \u00b7  %3 / %4 bytes (%5 %)")
                        .arg(workspace.occupiedCount(bank_))
                        .arg(kSlotsPerBank)
                        .arg(locale.toString(static_cast<qulonglong>(used)),
                             locale.toString(static_cast<qulonglong>(kaa::kPatchDataBudget)))
                        .arg(static_cast<qulonglong>(used * 100 / kaa::kPatchDataBudget)));

    const bool over = workspace.overByteBudget(bank_);
    if (over) {
        warning_->setText(tr("Over the 131,072-byte patch memory of a K5000 single bank by %1 bytes. This is "
                             "a warning from a "
                             "capacity model that has not been verified on the instrument; no bank file can "
                             "be written from "
                             "this workspace yet.")
                              .arg(locale.toString(static_cast<qulonglong>(used - kaa::kPatchDataBudget))));
    }
    warning_->setVisible(over);
}

// --- InspectorPanel -----------------------------------------------------------

InspectorPanel::InspectorPanel(QWidget* parent)
    : QFrame(parent), title_(makeLabel({}, "panelTitle", this)), diagnostics_(new QPlainTextEdit(this)) {
    setObjectName(QStringLiteral("panel"));

    auto* form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignLeft);
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(5);
    for (const QString& key : {tr("Name"), tr("Workspace slot"), tr("Source file"), tr("Container"),
                               tr("Source slot"), tr("Sources"), tr("Wave kits"), tr("Size"), tr("Checksum"),
                               tr("Status"), tr("Usable"), tr("Source state"), tr("Format support")}) {
        auto* keyLabel = makeLabel(key, "inspectorKey", this);
        auto* valueLabel = new QLabel(this);
        valueLabel->setWordWrap(true);
        valueLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        form->addRow(keyLabel, valueLabel);
        rows_.push_back({key, valueLabel});
    }

    diagnostics_->setReadOnly(true);
    diagnostics_->setAccessibleName(tr("Diagnostics"));
    diagnostics_->setPlaceholderText(tr("No diagnostics."));
    diagnostics_->setMinimumHeight(90);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);
    layout->addWidget(makeLabel(tr("Inspector"), "panelStat", this));
    layout->addWidget(title_);
    layout->addLayout(form);
    layout->addWidget(makeLabel(tr("Diagnostics"), "inspectorKey", this));
    layout->addWidget(diagnostics_, 1);
    clear();
}

void InspectorPanel::setValue(const QString& key, const QString& value) {
    for (const auto& row : rows_) {
        if (row.first == key) {
            row.second->setText(value);
            return;
        }
    }
}

QString InspectorPanel::value(const QString& key) const {
    for (const auto& row : rows_) {
        if (row.first == key) {
            return row.second->text();
        }
    }
    return {};
}

void InspectorPanel::clear() {
    title_->setText(tr("Nothing selected"));
    for (const auto& row : rows_) {
        row.second->setText(QStringLiteral("\u2014"));
    }
    diagnostics_->clear();
}

void InspectorPanel::showEmptySlot(SlotRef slot) {
    clear();
    title_->setText(tr("%1 - empty slot").arg(toQString(slot.label())));
    setValue(tr("Workspace slot"), toQString(slot.label()));
}

void InspectorPanel::showPreset(const PresetPtr& preset, std::optional<SlotRef> slot) {
    if (!preset) {
        clear();
        return;
    }
    const ka1::Single& single = preset->single;
    const QLocale locale;
    const QString dash = QStringLiteral("\u2014");

    title_->setText(toQString(single.trimmedName()));

    QString rawName;
    for (const std::uint8_t byte : single.rawName) {
        rawName += QStringLiteral("%1 ").arg(byte, 2, 16, QLatin1Char('0')).toUpper();
    }
    setValue(tr("Name"), tr("\"%1\"  (bytes %2)").arg(toQString(single.name), rawName.trimmed()));
    setValue(tr("Workspace slot"), slot ? toQString(slot->label()) : tr("not placed (Library)"));
    setValue(tr("Source file"), toQString(preset->sourceFile));
    setValue(tr("Container"), toQString(library::toString(preset->container)));
    setValue(tr("Source slot"),
             !preset->sourceSlot ? tr("none - a standalone KA1 has no slot")
             : preset->container == library::ContainerKind::SyxDump
                 ? tr("%1 (bank and slot named by the SysEx dump)").arg(toQString(preset->sourceSlotLabel()))
                 : tr("%1 (bank letter not stored in a KAA)").arg(toQString(preset->sourceSlotLabel())));
    setValue(tr("Sources"), tr("%1  (%2)").arg(single.sourceCount).arg(toQString(preset->composition())));

    QStringList kits;
    for (const ka1::SourceDescriptor& source : single.sources) {
        kits << tr("S%1 %2 (%3)")
                    .arg(source.index + 1)
                    .arg(toQString(ka1::toString(source.type)))
                    .arg(source.waveKit);
    }
    setValue(tr("Wave kits"), kits.isEmpty() ? dash : kits.join(QStringLiteral(", ")));
    setValue(tr("Size"), tr("%1 bytes").arg(locale.toString(static_cast<qulonglong>(preset->size()))));
    setValue(tr("Checksum"), tr("stored %1, calculated %2 - %3")
                                 .arg(hexByte(single.checksumStored), hexByte(single.checksumCalculated),
                                      single.checksumMatches() ? tr("match") : tr("MISMATCH")));
    setValue(tr("Status"), statusText(*preset));
    setValue(tr("Usable"), preset->usable() ? tr("yes - can be placed and exported byte-exact")
                                            : tr("no - listed for inspection only"));

    const QString digest = toQString(preset->payloadSha256).left(16);
    switch (preset->sourceState) {
    case SourceState::Present:
        setValue(tr("Source state"), tr("present (SHA-256 %1...)").arg(digest));
        break;
    case SourceState::Missing:
    case SourceState::Changed:
        // A placeholder knows its reference and nothing else. Showing parsed
        // fields would show zeros that look like data.
        setValue(tr("Source state"),
                 tr("%1 - the project expects SHA-256 %2...").arg(statusText(*preset).toLower(), digest));
        setValue(tr("Name"), tr("\"%1\" (as recorded in the project)").arg(toQString(single.name)));
        for (const QString& key : {tr("Sources"), tr("Wave kits"), tr("Checksum")}) {
            setValue(key, dash);
        }
        setValue(tr("Size"),
                 tr("%1 bytes (as recorded)").arg(locale.toString(static_cast<qulonglong>(preset->size()))));
        break;
    }

    // Wording comes from the format descriptors, not from this file (Q4).
    const FormatSupport& support =
        preset->container == ContainerKind::KaaBank ? kaa::support() : ka1::support();
    setValue(tr("Format support"),
             tr("%1: reading %2, writing %3")
                 .arg(toQString(support.format), toQString(k5000::toString(support.parsing)),
                      toQString(k5000::toString(support.writing))));

    QStringList lines;
    if (preset->sourceState == SourceState::Missing) {
        lines << tr("The source file, or this slot in it, was not found when the project was opened. The "
                    "preset stays in the project as a placeholder. Restore the file and reopen the project.");
    } else if (preset->sourceState == SourceState::Changed) {
        lines << tr(
            "The source file no longer reads as the bytes this project recorded: the file changed, or this "
            "version reads it differently. Nothing was swapped in "
            "silently. To use what the file holds now, import it again - for a bank file, first remove "
            "its other entries from the Library.");
    }
    if (preset->containerSuspect) {
        lines << tr(
            "Every readable slot of this bank failed its checksum. The bank's base address is suspect, "
            "so these bytes probably belong to other patches.");
    }
    for (const Diagnostic& diagnostic : single.diagnostics) {
        lines << tr("[%1] %2").arg(toQString(k5000::toString(diagnostic.severity)),
                                   toQString(diagnostic.message()));
    }
    diagnostics_->setPlainText(lines.join(QLatin1Char('\n')));
}

// --- DiskImagePanel -------------------------------------------------------------

DiskImagePanel::DiskImagePanel(AppController& controller, QWidget* parent)
    : QFrame(parent), controller_(controller), title_(makeLabel(tr("Disk Image"), "panelTitle", this)),
      summary_(makeLabel({}, "panelStat", this)), table_(new QTableWidget(this)),
      diagnostics_(new QPlainTextEdit(this)) {
    setObjectName(QStringLiteral("panel"));
    summary_->setWordWrap(true);

    table_->setColumnCount(6);
    table_->setHorizontalHeaderLabels(
        {tr("File"), tr("Bytes"), tr("Clusters"), tr("Fragmented"), tr("Start"), tr("Status")});
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table_->setAlternatingRowColors(true);
    table_->setShowGrid(false);
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->setAccessibleName(tr("Files in the disk image"));

    diagnostics_->setReadOnly(true);
    diagnostics_->setPlaceholderText(tr("No problems found."));
    diagnostics_->setMaximumHeight(160);

    auto* hint = makeLabel(
        tr("Opened images are never changed on disk: edits stay in memory until Save Image As "
           "writes a new file. Files are copied in and out byte for byte; a file whose cluster chain "
           "is inconsistent is not copied, and such an image cannot be edited."),
        "hint", this);
    hint->setWordWrap(true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);
    layout->addWidget(title_);
    layout->addWidget(summary_);
    layout->addWidget(table_, 1);
    layout->addWidget(makeLabel(tr("Diagnostics"), "inspectorKey", this));
    layout->addWidget(diagnostics_);
    layout->addWidget(hint);

    table_->viewport()->setAcceptDrops(true);
    table_->viewport()->installEventFilter(this);

    connect(&controller_, &AppController::diskImageChanged, this, &DiskImagePanel::refresh);
    refresh();
}

MultisPanel::MultisPanel(AppController& controller, QWidget* parent)
    : QFrame(parent), controller_(controller), summary_(makeLabel({}, "panelStat", this)),
      table_(new QTableWidget(this)), sendMulti_(new QPushButton(tr("Send Multi to Instrument..."), this)),
      sendBank_(new QPushButton(tr("Send All 64 Multis of This File..."), this)) {
    setObjectName(QStringLiteral("panel"));
    summary_->setWordWrap(true);
    table_->setColumnCount(8);
    table_->setHorizontalHeaderLabels({tr("File"), tr("No."), tr("Name"), tr("Status"), tr("Section 1"),
                                       tr("Section 2"), tr("Section 3"), tr("Section 4")});
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setAlternatingRowColors(true);
    table_->setShowGrid(false);
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->setAccessibleName(tr("Multis"));
    sendMulti_->setToolTip(tr("Sends the selected Multi to its own number in the instrument. Needs a "
                              "connected MIDI output and SysEx writing switched on."));
    sendBank_->setToolTip(tr("Sends all 64 Multis of the selected Multi's file as one dump. Replaces "
                             "every Multi in the instrument."));
    auto* sendRow = new QHBoxLayout;
    sendRow->addWidget(sendMulti_);
    sendRow->addWidget(sendBank_);
    sendRow->addStretch(1);

    auto* hint = makeLabel(
        tr("Multis are shown as they are and cannot be edited. A section refers to a bank slot, not to a "
           "sound: what it plays is "
           "whatever sits in that slot of the workspace. Sections that point at an empty slot are marked. "
           "Open KCA, KC1 or SysEx files with File \u2192 Open Multis."),
        "hint", this);
    hint->setWordWrap(true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);
    layout->addWidget(makeLabel(tr("Multis"), "panelTitle", this));
    layout->addWidget(summary_);
    layout->addWidget(table_, 1);
    layout->addLayout(sendRow);
    layout->addWidget(hint);

    table_->viewport()->setAcceptDrops(true);
    table_->viewport()->installEventFilter(this);
    connect(table_, &QTableWidget::itemSelectionChanged, this, &MultisPanel::updateButtons);
    connect(sendMulti_, &QPushButton::clicked, this, [this] {
        if (const auto at = selected()) {
            Q_EMIT sendMultiRequested(at->first, at->second);
        }
    });
    connect(sendBank_, &QPushButton::clicked, this, [this] {
        if (const auto at = selected()) {
            Q_EMIT sendBankRequested(at->first);
        }
    });

    connect(&controller_, &AppController::multisChanged, this, &MultisPanel::refresh);
    connect(&controller_, &AppController::workspaceChanged, this, &MultisPanel::refresh);
    refresh();
}

// --- SettingsPanel -------------------------------------------------------------

SettingsPanel::SettingsPanel(QWidget* parent)
    : QFrame(parent), switches_(new QVBoxLayout), density_(new QComboBox(this)), layout_(new QComboBox(this)),
      channel_(new QSpinBox(this)) {
    setObjectName(QStringLiteral("panel"));

    auto* writingNote = makeLabel(
        tr("Each switch holds for this session only. Every start begins with all of them off, so the choice "
           "is made again knowingly. Nothing written by this application has been loaded on a K5000 yet."),
        "hint", this);
    writingNote->setWordWrap(true);

    density_->addItems({tr("Compact"), tr("Normal"), tr("Detailed")});
    density_->setAccessibleName(tr("Card density"));
    layout_->addItems({tr("Automatic"), tr("Two banks side by side"), tr("One bank")});
    layout_->setAccessibleName(tr("Bank layout"));
    channel_->setRange(1, 16);
    channel_->setAccessibleName(tr("SysEx unit channel"));
    connect(density_, &QComboBox::activated, this, &SettingsPanel::densityChosen);
    connect(layout_, &QComboBox::activated, this, &SettingsPanel::layoutChosen);
    connect(channel_, &QSpinBox::valueChanged, this, &SettingsPanel::channelChosen);

    auto* form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);
    form->addRow(tr("Card density"), density_);
    form->addRow(tr("Bank layout"), layout_);
    form->addRow(tr("SysEx unit channel"), channel_);

    auto* viewNote = makeLabel(
        tr("Card density and bank layout are saved with a project. The unit channel is the K5000's system "
           "channel; it is written into SysEx files. No MIDI port is opened by this version."),
        "hint", this);
    viewNote->setWordWrap(true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);
    layout->addWidget(makeLabel(tr("Settings"), "panelTitle", this));
    layout->addWidget(makeLabel(tr("Writing and instrument"), "inspectorKey", this));
    layout->addLayout(switches_);
    layout->addWidget(writingNote);
    layout->addSpacing(12);
    layout->addWidget(makeLabel(tr("View and SysEx files"), "inspectorKey", this));
    layout->addLayout(form);
    layout->addWidget(viewNote);
    layout->addStretch(1);
}

QCheckBox* SettingsPanel::addSwitch(QAction* action) {
    // The box triggers the action and follows it, so the menu entry and this
    // page are one switch with one command behind it.
    QString text = action->text();
    text.remove(QLatin1Char('&'));
    auto* box = new QCheckBox(text, this);
    box->setChecked(action->isChecked());
    box->setToolTip(action->toolTip());
    connect(box, &QCheckBox::clicked, action, [action] { action->trigger(); });
    connect(action, &QAction::toggled, box, &QCheckBox::setChecked);
    switches_->addWidget(box);
    if (!action->toolTip().isEmpty() && action->toolTip() != text) {
        auto* note = makeLabel(action->toolTip(), "hint", this);
        note->setWordWrap(true);
        note->setIndent(22);
        switches_->addWidget(note);
    }
    return box;
}

void SettingsPanel::showValues(int density, int layout, int channel) {
    const QSignalBlocker blockDensity(density_);
    const QSignalBlocker blockLayout(layout_);
    const QSignalBlocker blockChannel(channel_);
    density_->setCurrentIndex(density);
    layout_->setCurrentIndex(layout);
    channel_->setValue(channel);
}

void MultisPanel::setSendPossible(bool possible) {
    sendPossible_ = possible;
    updateButtons();
}

std::optional<std::pair<int, int>> MultisPanel::selected() const {
    const QList<QTableWidgetItem*> items = table_->selectedItems();
    if (items.isEmpty()) {
        return std::nullopt;
    }
    const QTableWidgetItem* first = table_->item(items.first()->row(), 0);
    return std::pair(first->data(Qt::UserRole).toInt(), first->data(Qt::UserRole + 1).toInt());
}

void MultisPanel::updateButtons() {
    bool one = false;
    bool bank = false;
    if (const auto at = selected(); at && sendPossible_) {
        const auto& files = controller_.multiFiles();
        if (static_cast<std::size_t>(at->first) < files.size()) {
            const AppController::MultiFile& file = files[static_cast<std::size_t>(at->first)];
            const auto valid = [](const kc1::Multi& m) {
                return m.validationState == ValidationState::Valid;
            };
            one = static_cast<std::size_t>(at->second) < file.multis.size() &&
                  valid(file.multis[static_cast<std::size_t>(at->second)]);
            bank = file.multis.size() == static_cast<std::size_t>(kc1::kMultisPerBank) &&
                   std::all_of(file.multis.begin(), file.multis.end(), valid);
        }
    }
    sendMulti_->setEnabled(one);
    sendBank_->setEnabled(bank);
}

void MultisPanel::refresh() {
    table_->setRowCount(0);
    int rows = 0;
    int problems = 0;
    int fileIndex = -1;
    for (const AppController::MultiFile& file : controller_.multiFiles()) {
        ++fileIndex;
        for (std::size_t i = 0; i < file.multis.size(); ++i) {
            const kc1::Multi& multi = file.multis[i];
            const int row = rows++;
            table_->insertRow(row);
            auto* fileItem = new QTableWidgetItem(toQString(file.path.filename()));
            fileItem->setData(Qt::UserRole, fileIndex);
            fileItem->setData(Qt::UserRole + 1, static_cast<int>(i));
            table_->setItem(row, 0, fileItem);
            table_->setItem(row, 1, new QTableWidgetItem(QString::number(file.numbers[i] + 1)));
            table_->setItem(row, 2, new QTableWidgetItem(toQString(multi.trimmedName())));
            table_->setItem(row, 3, new QTableWidgetItem(toQString(k5000::toString(multi.validationState))));
            for (int s = 0; s < kc1::kSectionCount; ++s) {
                const kc1::Section& section = multi.sections[static_cast<std::size_t>(s)];
                bool problem = false;
                QString text = controller_.sectionTarget(section, &problem);
                if (!section.active) {
                    text += tr(" (muted)");
                }
                auto* item = new QTableWidgetItem(text);
                if (problem && section.active) {
                    item->setForeground(QColor(0xc0, 0x5a, 0x1e));
                    item->setToolTip(tr("This section refers to a slot that does not hold a preset in the "
                                        "workspace."));
                    ++problems;
                }
                table_->setItem(row, 4 + s, item);
            }
        }
    }
    summary_->setText(
        rows == 0
            ? tr("No Multis open.")
            : tr("%n Multi(s) from %1 file(s); %2 active section(s) point at an empty slot.", nullptr, rows)
                  .arg(controller_.multiFiles().size())
                  .arg(problems));
    updateButtons();
}

std::vector<std::size_t> DiskImagePanel::selectedIndexes() const {
    std::vector<std::size_t> indexes;
    const OpenedImage* opened = controller_.diskImage();
    if (opened == nullptr) {
        return indexes;
    }
    for (const fat12::FileEntry* file : selectedFiles()) {
        indexes.push_back(static_cast<std::size_t>(file - opened->image.files.data()));
    }
    return indexes;
}

bool MultisPanel::eventFilter(QObject* watched, QEvent* event) {
    if (watched == table_->viewport()) {
        if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove) {
            auto* drag = static_cast<QDragMoveEvent*>(event);
            if (!localPaths(drag->mimeData()).isEmpty()) {
                drag->setDropAction(Qt::CopyAction);
                drag->accept();
                return true;
            }
        } else if (event->type() == QEvent::Drop) {
            auto* drop = static_cast<QDropEvent*>(event);
            const QStringList paths = localPaths(drop->mimeData());
            if (!paths.isEmpty()) {
                // Copy, never move: the file manager must not delete the originals.
                drop->setDropAction(Qt::CopyAction);
                drop->accept();
                Q_EMIT filesDropped(paths);
                return true;
            }
        }
    }
    return QFrame::eventFilter(watched, event);
}

bool DiskImagePanel::eventFilter(QObject* watched, QEvent* event) {
    // Presets dragged from the Library or a bank count here too: they arrive
    // as KA1 files and are added to the image like any other file.
    if (watched == table_->viewport()) {
        if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove) {
            auto* drag = static_cast<QDragMoveEvent*>(event);
            if (!localPaths(drag->mimeData(), true).isEmpty()) {
                drag->setDropAction(Qt::CopyAction);
                drag->accept();
                return true;
            }
        } else if (event->type() == QEvent::Drop) {
            auto* drop = static_cast<QDropEvent*>(event);
            const QStringList paths = localPaths(drop->mimeData(), true);
            if (!paths.isEmpty()) {
                // Copy, never move: the file manager must not delete the originals.
                drop->setDropAction(Qt::CopyAction);
                drop->accept();
                Q_EMIT filesDropped(paths);
                return true;
            }
        }
    }
    return QFrame::eventFilter(watched, event);
}

std::vector<const fat12::FileEntry*> DiskImagePanel::selectedFiles() const {
    std::vector<const fat12::FileEntry*> files;
    const OpenedImage* opened = controller_.diskImage();
    if (opened == nullptr) {
        return files;
    }
    QModelIndexList rows = table_->selectionModel()->selectedRows();
    std::sort(rows.begin(), rows.end(),
              [](const QModelIndex& a, const QModelIndex& b) { return a.row() < b.row(); });
    for (const QModelIndex& index : rows) {
        const QVariant entry = table_->item(index.row(), 0)->data(Qt::UserRole);
        const auto at = static_cast<std::size_t>(entry.toULongLong());
        if (at < opened->image.files.size() && !opened->image.files[at].directory) {
            files.push_back(&opened->image.files[at]);
        }
    }
    return files;
}

void DiskImagePanel::refresh() {
    table_->clearContents();
    table_->setRowCount(0);
    diagnostics_->clear();
    const OpenedImage* opened = controller_.diskImage();
    if (opened == nullptr) {
        title_->setText(tr("Disk Image"));
        summary_->setText(
            tr("No image open. Use Disk \u2192 Open Disk Image (1.44 MB FAT12 .IMG), or Disk \u2192 New "
               "Disk Image."));
        return;
    }
    const fat12::Image& image = opened->image;
    const QLocale locale;
    QString title = opened->path.empty() ? tr("Untitled image") : toQString(opened->path.filename());
    if (controller_.imageModified()) {
        title += controller_.imageWritingEnabled()
                     ? tr(" * (unsaved changes - Save Image As writes a new file)")
                     : tr(" * (unsaved changes - image writing is off: Disk \u2192 Enable Experimental Image "
                          "Writing)");
    } else if (!controller_.imageEditable()) {
        title += tr(" (read-only: %1)").arg(controller_.imageEditBlocker());
    } else if (!controller_.imageEditNotice().isEmpty()) {
        title += tr(" (note: %1)").arg(controller_.imageEditNotice());
    }
    title_->setText(title);
    const std::size_t used = image.totalDataBytes() - image.freeBytes();
    summary_->setText(tr("%1  \u00b7  label \"%2\"  \u00b7  %3 used, %4 free of %5 bytes  \u00b7  status %6")
                          .arg(QDir::toNativeSeparators(toQString(opened->path)),
                               toQString(image.volumeLabel), locale.toString(static_cast<qulonglong>(used)),
                               locale.toString(static_cast<qulonglong>(image.freeBytes())),
                               locale.toString(static_cast<qulonglong>(image.totalDataBytes())),
                               toQString(k5000::toString(image.validationState))));

    QStringList lines;
    for (const Diagnostic& d : image.diagnostics) {
        lines << tr("[%1] %2").arg(toQString(k5000::toString(d.severity)), toQString(d.message()));
    }
    table_->setRowCount(static_cast<int>(image.files.size()));
    for (std::size_t i = 0; i < image.files.size(); ++i) {
        const fat12::FileEntry& file = image.files[i];
        const int row = static_cast<int>(i);
        auto* name =
            new QTableWidgetItem(toQString(file.path) + (file.directory ? QStringLiteral("/") : QString()));
        name->setData(Qt::UserRole, QVariant::fromValue(static_cast<qulonglong>(i)));
        table_->setItem(row, 0, name);
        table_->setItem(row, 1,
                        new QTableWidgetItem(file.directory
                                                 ? QString()
                                                 : locale.toString(static_cast<qulonglong>(file.size))));
        table_->setItem(row, 2, new QTableWidgetItem(QString::number(file.clusters.size())));
        table_->setItem(row, 3, new QTableWidgetItem(file.fragmented ? tr("yes") : QString()));
        table_->setItem(
            row, 4,
            new QTableWidgetItem(file.startCluster == 0 ? QString() : QString::number(file.startCluster)));
        auto* status =
            new QTableWidgetItem(file.directory ? tr("Folder") : toQString(k5000::toString(file.state)));
        if (file.state != ValidationState::Valid) {
            status->setForeground(QColor(0xd7, 0xb3, 0x6b));
        }
        table_->setItem(row, 5, status);
        for (const Diagnostic& d : file.diagnostics) {
            lines << tr("[%1] %2").arg(toQString(k5000::toString(d.severity)), toQString(d.message()));
        }
    }
    diagnostics_->setPlainText(lines.join(QLatin1Char('\n')));
}

// --- ImportReportDialog -------------------------------------------------------

ImportReportDialog::ImportReportDialog(const std::vector<FileReport>& report, const ImportSummary& summary,
                                       QWidget* parent)
    : QDialog(parent), table_(new QTableWidget(this)),
      problemsOnly_(new QCheckBox(tr("Show problems only"), this)) {
    setWindowTitle(tr("Import Report"));
    resize(900, 520);

    QString headline = tr("%1 preset(s) added (%2 usable) from %3 file(s).")
                           .arg(summary.presetsAdded)
                           .arg(summary.presetsUsable)
                           .arg(summary.filesSeen);
    if (summary.problems > 0) {
        headline += tr(" %1 file(s) reported a problem.").arg(summary.problems);
    }
    if (summary.ignoredFiles > 0) {
        headline +=
            tr(" %1 unrelated file(s) in the scanned folders were ignored.").arg(summary.ignoredFiles);
    }
    if (summary.cancelled) {
        headline += tr(" The import was cancelled before all files were read.");
    }
    auto* summaryLabel = new QLabel(headline, this);
    summaryLabel->setWordWrap(true);

    table_->setColumnCount(5);
    table_->setHorizontalHeaderLabels({tr("File"), tr("Format"), tr("Result"), tr("Presets"), tr("Details")});
    table_->setRowCount(static_cast<int>(report.size()));
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setAlternatingRowColors(true);
    table_->setShowGrid(false);
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->setStretchLastSection(true);

    isProblem_.reserve(report.size());
    for (std::size_t i = 0; i < report.size(); ++i) {
        const FileReport& file = report[i];
        const int row = static_cast<int>(i);
        isProblem_.push_back(file.hasProblem());

        auto* name = new QTableWidgetItem(toQString(file.path.filename()));
        name->setToolTip(toQString(file.path));
        table_->setItem(row, 0, name);
        table_->setItem(row, 1, new QTableWidgetItem(toQString(file.detectedFormat)));
        auto* outcome = new QTableWidgetItem(toQString(library::toString(file.outcome)));
        if (file.hasProblem()) {
            outcome->setForeground(QColor(0xd7, 0xb3, 0x6b));
        }
        table_->setItem(row, 2, outcome);
        table_->setItem(row, 3, new QTableWidgetItem(QString::number(file.presetsListed)));

        // Source file, format, location, expected and actual - never a bare
        // exception string (specification section 35).
        QStringList details{toQString(file.message)};
        for (const Diagnostic& diagnostic : file.diagnostics) {
            details << toQString(diagnostic.message());
        }
        auto* detail = new QTableWidgetItem(details.first());
        detail->setToolTip(details.join(QLatin1Char('\n')));
        table_->setItem(row, 4, detail);
    }
    table_->resizeColumnsToContents();
    table_->setColumnWidth(0, std::min(table_->columnWidth(0), 260));

    problemsOnly_->setChecked(summary.problems > 0);
    connect(problemsOnly_, &QCheckBox::toggled, this, &ImportReportDialog::applyFilter);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(summaryLabel);
    layout->addWidget(problemsOnly_);
    layout->addWidget(table_, 1);
    layout->addWidget(buttons);
    applyFilter();
}

void ImportReportDialog::applyFilter() {
    for (int row = 0; row < table_->rowCount(); ++row) {
        table_->setRowHidden(row, problemsOnly_->isChecked() && !isProblem_[static_cast<std::size_t>(row)]);
    }
}

} // namespace k5000::gui
