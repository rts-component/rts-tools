#include "flash/armdebugpanel.h"

#include "common/jlinkdevicelist.h"
#include "common/jsonstore.h"
#include "flash/armdebugselectdialog.h"
#include "flash/elf32.h"
#include "plot/server/plotlauncher.h"
#include "plot/server/plotserver.h"

#include <QComboBox>
#include <QCompleter>
#include <QDateTime>
#include <QDialog>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QStringListModel>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QThread>
#include <QVBoxLayout>

namespace {

enum Column {
    RefreshColumn = 0,
    SymbolColumn,
    TypeColumn,
    AddressColumn,
    FormatColumn,
    ValueColumn,
    PlotColumn,
    ColumnCount,
};

constexpr const char *kGroupKey = "armdebug";

QString configPath()
{
    return JsonStore::settingsPath(QStringLiteral("arm_debug.json"));
}

const QColor kSeriesColors[] = {
    QColor(0x1e, 0x88, 0xe5), QColor(0xe5, 0x39, 0x35), QColor(0x43, 0xa0, 0x47),
    QColor(0xfb, 0x8c, 0x00), QColor(0x8e, 0x24, 0xaa), QColor(0x00, 0x89, 0x7b),
    QColor(0x6d, 0x4c, 0x41), QColor(0x54, 0x6e, 0x7a),
};

quint32 stableHash(const QString &text)
{
    quint32 hash = 2166136261u;
    for (const QChar ch : text) {
        hash ^= quint32(ch.unicode());
        hash *= 16777619u;
    }
    return hash;
}

} // namespace

ArmDebugPanel::ArmDebugPanel(QWidget *parent)
    : QWidget(parent)
{
    qRegisterMetaType<ArmDebugRequest>("ArmDebugRequest");
    qRegisterMetaType<ArmDebugValue>("ArmDebugValue");
    qRegisterMetaType<QVector<ArmDebugValue>>("QVector<ArmDebugValue>");

    m_elfLabel = new QLabel(this);
    m_elfEdit = new QLineEdit(this);
    m_browseButton = new QPushButton(this);
    m_loadButton = new QPushButton(this);

    m_probeLabel = new QLabel(this);
    m_probeCombo = new QComboBox(this);
    m_probeCombo->addItem(QStringLiteral("J-Link"), false);
    m_probeCombo->addItem(QStringLiteral("DAPLink"), true);
    m_speedCombo = new QComboBox(this);
    for (int khz : {1000, 2000, 4000, 8000, 10000})
        m_speedCombo->addItem(QStringLiteral("%1 MHz").arg(khz / 1000), khz);
    m_speedCombo->setCurrentIndex(m_speedCombo->findData(4000));

    m_chipLabel = new QLabel(this);
    m_chipEdit = new QLineEdit(this);
    m_chipRefreshButton = new QPushButton(this);

    m_intervalLabel = new QLabel(this);
    m_intervalSpin = new QSpinBox(this);
    m_intervalSpin->setRange(20, 10000);
    m_intervalSpin->setSingleStep(10);
    m_intervalSpin->setValue(200);
    m_intervalSpin->setSuffix(QStringLiteral(" ms"));
    m_connectButton = new QPushButton(this);
    m_statusLabel = new QLabel(this);
    m_selectButton = new QPushButton(this);
    m_plotButton = new QPushButton(this);
    m_countLabel = new QLabel(this);

    m_table = new QTableWidget(this);
    m_table->setColumnCount(ColumnCount);
    m_table->verticalHeader()->setVisible(false);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setAlternatingRowColors(true);
    m_table->setContextMenuPolicy(Qt::CustomContextMenu);
    m_table->horizontalHeader()->setSectionResizeMode(SymbolColumn, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(TypeColumn, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(AddressColumn,
                                                      QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(RefreshColumn,
                                                      QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(FormatColumn,
                                                      QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(ValueColumn, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(PlotColumn, QHeaderView::ResizeToContents);

    m_deviceList = new JLinkDeviceList(this);
    auto *completer = new QCompleter(m_deviceList->model(), this);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setFilterMode(Qt::MatchContains);
    completer->setMaxVisibleItems(12);
    m_chipEdit->setCompleter(completer);
    connect(m_chipRefreshButton, &QPushButton::clicked, m_deviceList, &JLinkDeviceList::refresh);
    connect(m_deviceList, &JLinkDeviceList::refreshingChanged, this, [this](bool refreshing) {
        m_chipRefreshButton->setEnabled(!refreshing && !isDapLink() && !m_busy);
        m_chipRefreshButton->setText(refreshing ? tr("Updating...") : tr("Update list"));
    });
    m_deviceList->load();

    auto *form = new QGridLayout;
    form->setColumnStretch(2, 1);
    form->addWidget(m_elfLabel, 0, 0);
    form->addWidget(m_elfEdit, 0, 1, 1, 2);
    form->addWidget(m_browseButton, 0, 3);
    form->addWidget(m_loadButton, 0, 4);
    form->addWidget(m_probeLabel, 1, 0);
    form->addWidget(m_probeCombo, 1, 1);
    form->addWidget(m_speedCombo, 1, 2, 1, 3);
    form->addWidget(m_chipLabel, 2, 0);
    form->addWidget(m_chipEdit, 2, 1, 1, 2);
    form->addWidget(m_chipRefreshButton, 2, 3, 1, 2);

    auto *connectionRow = new QHBoxLayout;
    connectionRow->addWidget(m_intervalLabel);
    connectionRow->addWidget(m_intervalSpin);
    connectionRow->addStretch(1);
    connectionRow->addWidget(m_statusLabel);
    connectionRow->addWidget(m_connectButton);

    auto *selectionRow = new QHBoxLayout;
    selectionRow->addWidget(m_selectButton);
    selectionRow->addWidget(m_plotButton);
    selectionRow->addStretch(1);
    selectionRow->addWidget(m_countLabel);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    layout->addLayout(form);
    layout->addLayout(connectionRow);
    layout->addLayout(selectionRow);
    layout->addWidget(m_table, 1);

    m_thread = new QThread(this);
    m_worker = new ArmDebugWorker;
    m_worker->moveToThread(m_thread);
    connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(this, &ArmDebugPanel::startRequested, m_worker, &ArmDebugWorker::run);
    connect(m_worker, &ArmDebugWorker::connected, this, &ArmDebugPanel::onConnected);
    connect(m_worker, &ArmDebugWorker::failed, this, &ArmDebugPanel::onFailed);
    connect(m_worker, &ArmDebugWorker::firmwareMismatch, this,
            &ArmDebugPanel::onFirmwareMismatch);
    connect(m_worker, &ArmDebugWorker::valuesUpdated, this, &ArmDebugPanel::onValuesUpdated);
    connect(m_worker, &ArmDebugWorker::finished, this, &ArmDebugPanel::onFinished);

    loadConfig();

    connect(m_browseButton, &QPushButton::clicked, this, &ArmDebugPanel::browseElf);
    connect(m_loadButton, &QPushButton::clicked, this, [this] { loadSymbolsFromFile(true); });
    connect(m_elfEdit, &QLineEdit::returnPressed, this, [this] { loadSymbolsFromFile(true); });
    connect(m_probeCombo, &QComboBox::currentIndexChanged, this, [this] {
        updateProbeFields();
        updateConnectionWidgets();
        if (!m_loading)
            saveConfig();
    });
    connect(m_speedCombo, &QComboBox::currentIndexChanged, this, [this] {
        if (!m_loading)
            saveConfig();
    });
    connect(m_chipEdit, &QLineEdit::textChanged, this, [this] {
        if (!m_loading)
            saveConfig();
    });
    connect(m_elfEdit, &QLineEdit::textChanged, this, [this] {
        if (!m_loading)
            saveConfig();
    });
    connect(m_intervalSpin, &QSpinBox::valueChanged, this, [this](int value) {
        if (m_worker)
            m_worker->setIntervalMs(value);
        if (!m_loading)
            saveConfig();
    });
    connect(m_connectButton, &QPushButton::clicked, this, &ArmDebugPanel::toggleConnection);
    connect(m_selectButton, &QPushButton::clicked, this, &ArmDebugPanel::openSymbolDialog);
    connect(m_plotButton, &QPushButton::clicked, this, &ArmDebugPanel::startPlotting);
    connect(m_table, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
        if (m_updatingTable || !item)
            return;
        onTableItemChanged(item);
    });
    connect(m_table, &QTableWidget::customContextMenuRequested, this,
            &ArmDebugPanel::showTableContextMenu);

    m_thread->start();

    retranslateUi();
    updateProbeFields();
    updateConnectionWidgets();
    updateStatusText();
    updateWorkerSymbols();
    if (m_worker)
        m_worker->setIntervalMs(m_intervalSpin->value());
    syncPlotGroups();
}

ArmDebugPanel::~ArmDebugPanel()
{
    saveConfig();
    if (m_worker)
        m_worker->cancel();
    if (m_thread) {
        m_thread->quit();
        if (!m_thread->wait(30000)) {
            m_thread->terminate();
            m_thread->wait(5000);
        }
    }
    if (m_plotServer)
        m_plotServer->syncSeriesFor(QString::fromLatin1(kGroupKey), {});
}

void ArmDebugPanel::setPlotBackend(PlotServer *server, PlotLauncher *launcher)
{
    m_plotServer = server;
    m_plotLauncher = launcher;
    if (m_plotServer) {
        connect(m_plotServer, &PlotServer::seriesColorChanged, this,
                &ArmDebugPanel::onSeriesColorChanged, Qt::UniqueConnection);
        syncPlotGroups();
    }
    if (m_plotLauncher) {
        connect(m_plotLauncher, &PlotLauncher::viewerClosed, this, &ArmDebugPanel::onViewerClosed,
                Qt::UniqueConnection);
    }
}

void ArmDebugPanel::browseElf()
{
    const QString path = QFileDialog::getOpenFileName(
            this, tr("Select ELF/AXF file"), m_elfEdit->text(),
            tr("ELF / AXF (*.elf *.axf *.ELF *.AXF *.out);;All files (*)"));
    if (path.isEmpty())
        return;
    m_elfEdit->setText(path);
    loadSymbolsFromFile(true);
}

void ArmDebugPanel::loadSymbolsFromFile(bool warnOnError)
{
    const QString path = m_elfEdit->text().trimmed();
    auto fail = [this, warnOnError](const QString &message) {
        if (warnOnError)
            QMessageBox::warning(this, tr("ARM Debug"), message);
        return false;
    };
    if (path.isEmpty()) {
        fail(tr("Select an ELF or AXF file"));
        return;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        fail(tr("Cannot open %1: %2").arg(path, file.errorString()));
        return;
    }
    const QByteArray bytes = file.readAll();
    Elf32 elf;
    QString error;
    if (!Elf32::parse(bytes, &elf, &error)) {
        fail(error);
        return;
    }

    m_firmwareFingerprint = debugFirmwareFingerprint(elf);
    m_firmwareWarning.clear();
    if (m_worker) {
        m_worker->setFirmwareFingerprint(m_firmwareFingerprint.address,
                                         m_firmwareFingerprint.bytes);
    }

    QHash<QString, PendingState> restore;
    for (const Entry &entry : std::as_const(m_entries)) {
        if (!entry.show && !entry.plot)
            continue;
        PendingState state;
        state.format = entry.format;
        state.hasFormat = true;
        state.show = entry.show;
        state.refresh = entry.refresh;
        state.plot = entry.plot;
        state.color = entry.color;
        restore.insert(entry.key, state);
    }
    for (auto it = m_pendingStates.cbegin(); it != m_pendingStates.cend(); ++it)
        restore.insert(it.key(), it.value());
    m_restoreStates = restore;

    m_plotActive = false;
    m_activePlotKeys.clear();
    m_entries.clear();
    m_rootEntries.clear();
    m_entryByKey.clear();
    m_selectedRows.clear();
    m_selectedEntries.clear();

    const QVector<DebugSymbol> symbols = debugSymbolsFromElf(elf);
    for (const DebugSymbol &symbol : symbols) {
        Entry entry;
        entry.symbol = symbol;
        entry.key = symbol.key();
        entry.displayName = symbol.name;
        entry.tooltipPath = symbol.name;
        entry.depth = 0;
        entry.format = debugDefaultFormatForType(symbol.typeInfo, symbol.size);
        const int index = appendEntry(entry);
        m_rootEntries.append(index);
    }

    for (int index : std::as_const(m_rootEntries)) {
        applyPendingState(index);
        if (hasPendingBelow(m_entries.at(index).key)) {
            m_entries[index].expanded = true;
            createChildren(index);
        }
    }
    m_restoreStates.clear();
    m_pendingStates.clear();

    buildSelectedTable();
    updateWorkerSymbols();
    syncPlotGroups();
    updateStatusText();
    updatePlotButton();
    saveConfig();
}

int ArmDebugPanel::appendEntry(const Entry &entry)
{
    const int index = m_entries.size();
    m_entries.append(entry);
    m_entryByKey.insert(m_entries.at(index).key, index);
    initializePointerTarget(index);
    return index;
}

void ArmDebugPanel::initializePointerTarget(int entryIndex)
{
    if (entryIndex < 0 || entryIndex >= m_entries.size())
        return;
    Entry &entry = m_entries[entryIndex];
    if (entry.symbol.typeInfo.kind != DebugTypeKind::Pointer)
        return;
    quint32 target = 0;
    if (parsePointerTarget(entry.symbol.initialBytes, &target) && validPointerTarget(target)) {
        entry.pointerTargetValid = true;
        entry.targetAddress = target;
    }
}

bool ArmDebugPanel::applyPointerLiveValue(int entryIndex, const QByteArray &bytes)
{
    if (entryIndex < 0 || entryIndex >= m_entries.size())
        return false;
    Entry &entry = m_entries[entryIndex];
    if (entry.symbol.typeInfo.kind != DebugTypeKind::Pointer)
        return false;
    auto setTarget = [&entry](quint32 value) {
        const bool valid = validPointerTarget(value);
        if (entry.pointerTargetValid == valid && (!valid || entry.targetAddress == value))
            return false;
        entry.pointerTargetValid = valid;
        entry.targetAddress = valid ? value : 0;
        return true;
    };
    quint32 target = 0;
    if (parsePointerTarget(bytes, &target) && validPointerTarget(target))
        return setTarget(target);
    if (parsePointerTarget(entry.symbol.initialBytes, &target) && validPointerTarget(target))
        return setTarget(target);
    return setTarget(0);
}

bool ArmDebugPanel::parsePointerTarget(const QByteArray &bytes, quint32 *address)
{
    if (bytes.isEmpty() || bytes.size() > 8)
        return false;
    quint64 value = 0;
    for (int i = bytes.size() - 1; i >= 0; --i)
        value = (value << 8) | quint64(quint8(bytes.at(i)));
    if (address)
        *address = quint32(value);
    return true;
}

bool ArmDebugPanel::validPointerTarget(quint32 address)
{
    return address != 0 && address != 0xFFFFFFFFu;
}

QString ArmDebugPanel::formatAddress(quint32 address)
{
    if (address == 0)
        return QStringLiteral("?");
    return QStringLiteral("0x%1").arg(address, 8, 16, QLatin1Char('0'));
}

quint32 ArmDebugPanel::arrayElementCount(const DebugTypeInfo &type)
{
    if (type.arrayCount > 0)
        return type.arrayCount;
    if (type.elementSize > 0 && type.byteSize >= type.elementSize)
        return type.byteSize / type.elementSize;
    return 0;
}

bool ArmDebugPanel::typeHasChildren(const DebugTypeInfo &type, int depth)
{
    if (!type.isKnown() || depth > 8)
        return false;
    if (type.kind == DebugTypeKind::Struct || type.kind == DebugTypeKind::Union)
        return !type.members.isEmpty();
    if (type.kind == DebugTypeKind::Array)
        return arrayElementCount(type) > 0 && type.elementSize > 0 && type.elementType
                && type.elementType->isKnown();
    if (type.kind == DebugTypeKind::Pointer)
        return type.pointeeType && typeHasChildren(*type.pointeeType, depth + 1);
    return false;
}

bool ArmDebugPanel::hasExpandableChildren(const Entry &entry) const
{
    return typeHasChildren(entry.symbol.typeInfo);
}

QString ArmDebugPanel::arrayIndexLabel(const DebugTypeInfo &type, quint32 index)
{
    if (type.dimensions.isEmpty() || type.dimensions.size() == 1)
        return QStringLiteral("[%1]").arg(index);
    QVector<quint32> parts(type.dimensions.size(), 0);
    quint32 remaining = index;
    for (int d = type.dimensions.size() - 1; d >= 0; --d) {
        const quint32 dim = type.dimensions.at(d);
        if (dim == 0)
            continue;
        parts[d] = remaining % dim;
        remaining /= dim;
    }
    QString label;
    for (quint32 part : std::as_const(parts))
        label += QStringLiteral("[%1]").arg(part);
    return label;
}

void ArmDebugPanel::createChildren(int entryIndex)
{
    if (entryIndex < 0 || entryIndex >= m_entries.size())
        return;
    if (m_entries.at(entryIndex).childrenCreated)
        return;
    m_entries[entryIndex].childrenCreated = true;

    const DebugTypeInfo type = m_entries.at(entryIndex).symbol.typeInfo;
    const bool isPointer = type.kind == DebugTypeKind::Pointer;
    if (isPointer && !type.pointeeType)
        return;
    const DebugTypeInfo targetType = isPointer ? *type.pointeeType : type;
    const bool pointerTargetKnown = !isPointer || m_entries.at(entryIndex).pointerTargetValid;
    const quint32 baseAddress = isPointer
            ? (pointerTargetKnown ? m_entries.at(entryIndex).targetAddress : 0)
            : m_entries.at(entryIndex).symbol.address;
    const QByteArray parentInitial = m_entries.at(entryIndex).symbol.initialBytes;
    const QString parentKey = m_entries.at(entryIndex).key;
    const QString parentPath = m_entries.at(entryIndex).tooltipPath;
    const int childDepth = m_entries.at(entryIndex).depth + 1;
    const QString memberSeparator = isPointer ? QStringLiteral("->") : QString::fromLatin1(".");
    QVector<int> childIndices;

    auto propagateInitial = [&](Entry *child) {
        if (isPointer)
            return;
        if (child->offset + child->symbol.size <= quint32(parentInitial.size()))
            child->symbol.initialBytes = parentInitial.mid(int(child->offset), int(child->symbol.size));
    };

    if (targetType.kind == DebugTypeKind::Struct || targetType.kind == DebugTypeKind::Union) {
        for (int i = 0; i < targetType.members.size(); ++i) {
            const DebugMember &member = targetType.members.at(i);
            Entry child;
            child.symbol.name = member.name;
            child.offset = member.offset;
            child.symbol.address = pointerTargetKnown ? baseAddress + member.offset : 0;
            child.symbol.size = member.size;
            if (member.typeInfo)
                child.symbol.typeInfo = *member.typeInfo;
            propagateInitial(&child);
            child.key = parentKey + QStringLiteral("/m%1:%2").arg(i).arg(member.name);
            child.displayName = member.name.isEmpty() ? QStringLiteral("(anonymous)") : member.name;
            child.tooltipPath = parentPath + memberSeparator + child.displayName;
            child.depth = childDepth;
            child.parent = entryIndex;
            child.format = debugDefaultFormatForType(child.symbol.typeInfo, child.symbol.size);
            childIndices.append(appendEntry(child));
        }
    } else if (targetType.kind == DebugTypeKind::Array && targetType.elementType
               && targetType.elementType->isKnown() && targetType.elementSize > 0) {
        const quint32 count = arrayElementCount(targetType);
        for (quint32 i = 0; i < count; ++i) {
            Entry child;
            const QString label = arrayIndexLabel(targetType, i);
            child.symbol.name = label;
            child.offset = i * targetType.elementSize;
            child.symbol.address = pointerTargetKnown ? baseAddress + child.offset : 0;
            child.symbol.size = targetType.elementSize;
            child.symbol.typeInfo = *targetType.elementType;
            propagateInitial(&child);
            child.key = parentKey + QStringLiteral("/a%1").arg(i);
            child.displayName = label;
            child.tooltipPath = parentPath + (isPointer ? QStringLiteral("->") : QString()) + label;
            child.depth = childDepth;
            child.parent = entryIndex;
            child.format = debugDefaultFormatForType(child.symbol.typeInfo, child.symbol.size);
            childIndices.append(appendEntry(child));
        }
    } else if (targetType.kind == DebugTypeKind::Pointer) {
        Entry child;
        child.symbol.name = QStringLiteral("*");
        child.symbol.address = pointerTargetKnown ? baseAddress : 0;
        child.offset = 0;
        child.symbol.size = targetType.byteSize;
        child.symbol.typeInfo = targetType;
        child.key = parentKey + QStringLiteral("/p");
        child.displayName = QStringLiteral("*");
        child.tooltipPath = parentPath + QStringLiteral("->*");
        child.depth = childDepth;
        child.parent = entryIndex;
        child.format = debugDefaultFormatForType(child.symbol.typeInfo, child.symbol.size);
        childIndices.append(appendEntry(child));
    }

    m_entries[entryIndex].children = childIndices;
    for (int childIdx : std::as_const(childIndices)) {
        applyPendingState(childIdx);
        if (hasPendingBelow(m_entries.at(childIdx).key)) {
            m_entries[childIdx].expanded = true;
            createChildren(childIdx);
        }
    }
}

bool ArmDebugPanel::applyPendingState(int entryIndex)
{
    if (entryIndex < 0 || entryIndex >= m_entries.size())
        return false;
    const auto it = m_restoreStates.constFind(m_entries.at(entryIndex).key);
    if (it == m_restoreStates.cend())
        return false;
    Entry &entry = m_entries[entryIndex];
    if (it->hasFormat)
        entry.format = it->format;
    const bool selectable = isSelectable(entry);
    entry.show = selectable && it->show;
    entry.refresh = entry.show && it->refresh;
    entry.plot = entry.show && it->plot;
    entry.color = it->color;
    if (!selectable) {
        entry.show = false;
        entry.refresh = false;
        entry.plot = false;
    } else if (entry.plot && (!entry.refresh || !canPlot(entry))) {
        entry.plot = false;
    }
    return true;
}

bool ArmDebugPanel::hasPendingBelow(const QString &key) const
{
    const QString prefix = key + QLatin1Char('/');
    for (auto it = m_restoreStates.cbegin(); it != m_restoreStates.cend(); ++it) {
        if (it.key().startsWith(prefix))
            return true;
    }
    return false;
}

void ArmDebugPanel::collectSelectedEntries(const QVector<int> &roots, QVector<int> *out) const
{
    if (!out)
        return;
    for (int entryIndex : roots) {
        if (entryIndex < 0 || entryIndex >= m_entries.size())
            continue;
        const Entry &entry = m_entries.at(entryIndex);
        if (entry.show && isSelectable(entry))
            out->append(entryIndex);
        collectSelectedEntries(entry.children, out);
    }
}

void ArmDebugPanel::updateCountLabel()
{
    if (!m_countLabel)
        return;
    m_countLabel->setText(tr("%1 selected / %2 symbols")
                                  .arg(m_selectedEntries.size())
                                  .arg(m_rootEntries.size()));
}

void ArmDebugPanel::buildSelectedTable()
{
    if (!m_table)
        return;
    const bool old = m_updatingTable;
    m_updatingTable = true;
    m_table->clearContents();
    m_table->setRowCount(0);
    m_selectedRows.clear();
    m_selectedEntries.clear();
    QVector<int> selected;
    collectSelectedEntries(m_rootEntries, &selected);
    for (int entryIndex : std::as_const(selected)) {
        const Entry &entry = m_entries.at(entryIndex);
        const int row = m_table->rowCount();
        m_table->insertRow(row);
        m_selectedEntries.append(entryIndex);
        m_selectedRows.insert(entryIndex, row);
        auto *symbolItem = new QTableWidgetItem(entry.tooltipPath);
        symbolItem->setData(Qt::UserRole, entryIndex);
        m_table->setItem(row, SymbolColumn, symbolItem);
        m_table->setItem(row, TypeColumn, new QTableWidgetItem);
        m_table->setItem(row, AddressColumn, new QTableWidgetItem);
        auto *refreshItem = new QTableWidgetItem;
        refreshItem->setTextAlignment(Qt::AlignCenter);
        m_table->setItem(row, RefreshColumn, refreshItem);
        m_table->setItem(row, ValueColumn, new QTableWidgetItem);
        auto *plotItem = new QTableWidgetItem;
        plotItem->setTextAlignment(Qt::AlignCenter);
        m_table->setItem(row, PlotColumn, plotItem);
        auto *formatCombo = new QComboBox(m_table);
        for (DebugValueFormat format : {DebugValueFormat::Char, DebugValueFormat::String,
                                        DebugValueFormat::Decimal, DebugValueFormat::Binary,
                                        DebugValueFormat::Hex}) {
            formatCombo->addItem(formatLabel(format), int(format));
        }
        connect(formatCombo, &QComboBox::currentIndexChanged, this,
                [this, entryIndex, formatCombo] {
            if (m_updatingTable)
                return;
            onFormatChanged(entryIndex, DebugValueFormat(formatCombo->currentData().toInt()));
        });
        m_table->setCellWidget(row, FormatColumn, formatCombo);
    }
    m_updatingTable = old;
    for (int entryIndex : std::as_const(m_selectedEntries))
        updateRowWidgets(entryIndex);
    updateCountLabel();
}

void ArmDebugPanel::applySymbolSelection(const QSet<QString> &selectedKeys)
{
    if (m_plotActive)
        return;
    for (Entry &entry : m_entries) {
        const bool show = isSelectable(entry) && selectedKeys.contains(entry.key);
        if (entry.show == show)
            continue;
        entry.show = show;
        if (!show) {
            entry.refresh = false;
            entry.plot = false;
            entry.lastBytes.clear();
            entry.hasValue = false;
            entry.valid = false;
            entry.error.clear();
        }
    }
    buildSelectedTable();
    updateWorkerSymbols();
    syncPlotGroups();
    updatePlotButton();
    saveConfig();
}

void ArmDebugPanel::showTableContextMenu(const QPoint &pos)
{
    const QModelIndex index = m_table->indexAt(pos);
    if (!index.isValid())
        return;
    const int row = index.row();
    if (row < 0 || row >= m_selectedEntries.size())
        return;
    if (QItemSelectionModel *selection = m_table->selectionModel()) {
        if (!selection->isRowSelected(row, QModelIndex())) {
            m_table->clearSelection();
            m_table->selectRow(row);
        }
    }
    QMenu menu(this);
    QAction *removeAction = menu.addAction(tr("Delete"));
    removeAction->setEnabled(!m_plotActive);
    connect(removeAction, &QAction::triggered, this, &ArmDebugPanel::removeSelectedTableRows);
    menu.exec(m_table->viewport()->mapToGlobal(pos));
}

void ArmDebugPanel::removeSelectedTableRows()
{
    if (!m_table || !m_table->selectionModel())
        return;
    QSet<int> entryIndices;
    const QModelIndexList selectedRows = m_table->selectionModel()->selectedRows();
    for (const QModelIndex &index : selectedRows) {
        const int row = index.row();
        if (row >= 0 && row < m_selectedEntries.size())
            entryIndices.insert(m_selectedEntries.at(row));
    }
    if (entryIndices.isEmpty())
        return;
    bool changed = false;
    for (int entryIndex : std::as_const(entryIndices)) {
        if (entryIndex < 0 || entryIndex >= m_entries.size())
            continue;
        Entry &entry = m_entries[entryIndex];
        if (!entry.show && !entry.refresh && !entry.plot)
            continue;
        entry.show = false;
        entry.refresh = false;
        entry.plot = false;
        entry.lastBytes.clear();
        entry.hasValue = false;
        entry.valid = false;
        entry.error.clear();
        changed = true;
    }
    if (!changed)
        return;
    buildSelectedTable();
    updateWorkerSymbols();
    syncPlotGroups();
    updatePlotButton();
    saveConfig();
}

void ArmDebugPanel::openSymbolDialog()
{
    if (m_entries.isEmpty()) {
        QMessageBox::information(this, tr("ARM Debug"), tr("Load an ELF or AXF file first"));
        return;
    }
    ArmDebugSelectDialog dialog(this, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    applySymbolSelection(dialog.selectedKeys());
}

void ArmDebugPanel::clearValues()
{
    for (Entry &entry : m_entries) {
        entry.lastBytes.clear();
        entry.hasValue = false;
        entry.valid = false;
        entry.error.clear();
    }
    for (int entryIndex : std::as_const(m_selectedEntries))
        updateValueDisplay(entryIndex);
}

bool ArmDebugPanel::isDapLink() const
{
    return m_probeCombo->currentData().toBool();
}

void ArmDebugPanel::updateProbeFields()
{
    const bool dap = isDapLink();
    m_chipLabel->setVisible(!dap);
    m_chipEdit->setVisible(!dap);
    m_chipRefreshButton->setVisible(!dap);
    m_chipEdit->setEnabled(!dap && !m_busy);
    m_chipRefreshButton->setEnabled(!dap && !m_busy && !m_deviceList->isRefreshing());
}

void ArmDebugPanel::updateConnectionWidgets()
{
    updateProbeFields();
    m_probeCombo->setEnabled(!m_busy);
    m_speedCombo->setEnabled(!m_busy);
    m_connectButton->setText(m_busy ? tr("Disconnect") : tr("Connect"));
    m_connectButton->setEnabled(!m_stopping);
}

void ArmDebugPanel::updateStatusText()
{
    if (m_stopping)
        m_statusLabel->setText(tr("Disconnecting..."));
    else if (!m_lastError.isEmpty())
        m_statusLabel->setText(tr("Error: %1")
                                       .arg(m_lastError.section(QLatin1Char('\n'), 0, 0)));
    else if (m_connected && !m_firmwareWarning.isEmpty())
        m_statusLabel->setText(tr("Connected (ELF mismatch)"));
    else if (m_connected)
        m_statusLabel->setText(tr("Connected"));
    else if (m_busy)
        m_statusLabel->setText(tr("Connecting..."));
    else
        m_statusLabel->setText(tr("Disconnected"));
    m_statusLabel->setToolTip(m_lastError.isEmpty() ? m_firmwareWarning : m_lastError);
}

void ArmDebugPanel::toggleConnection()
{
    if (m_busy) {
        m_stopping = true;
        updateStatusText();
        updateConnectionWidgets();
        if (m_worker)
            m_worker->cancel();
        return;
    }
    if (!isDapLink() && m_chipEdit->text().trimmed().isEmpty()) {
        QMessageBox::warning(this, tr("ARM Debug"),
                             tr("Enter the chip name (for example STM32F103C8)"));
        return;
    }

    saveConfig();
    m_lastError.clear();
    m_firmwareWarning.clear();
    m_stopping = false;
    m_busy = true;
    m_connected = false;
    clearValues();
    if (m_worker) {
        m_worker->resetCancel();
        m_worker->setIntervalMs(m_intervalSpin->value());
        m_worker->setFirmwareFingerprint(m_firmwareFingerprint.address,
                                         m_firmwareFingerprint.bytes);
    }
    updateWorkerSymbols();

    ArmDebugRequest request;
    request.dapLink = isDapLink();
    request.device = m_chipEdit->text().trimmed();
    request.speedKHz = m_speedCombo->currentData().toInt();
    updateStatusText();
    updateConnectionWidgets();
    emit startRequested(request);
}

void ArmDebugPanel::onConnected()
{
    m_connected = true;
    m_stopping = false;
    m_lastError.clear();
    updateStatusText();
    updateConnectionWidgets();
}

void ArmDebugPanel::onFailed(const QString &message)
{
    m_connected = false;
    m_lastError = message;
    updateStatusText();
    QMessageBox::warning(this, tr("ARM Debug"), message);
}

void ArmDebugPanel::onFirmwareMismatch(quint32 address, const QByteArray &expected,
                                       const QByteArray &actual)
{
    m_firmwareWarning = tr("Target flash at 0x%1 does not match the loaded ELF "
                           "(expected %2, read %3). Flash the firmware built from this ELF "
                           "or load the matching ELF; displayed values may be from a different build.")
                                .arg(address, 8, 16, QLatin1Char('0'))
                                .arg(QString::fromLatin1(expected.left(8).toHex(' ').toUpper()),
                                     QString::fromLatin1(actual.left(8).toHex(' ').toUpper()));
    updateStatusText();
}

void ArmDebugPanel::onFinished()
{
    m_busy = false;
    m_connected = false;
    m_stopping = false;
    m_firmwareWarning.clear();
    updateStatusText();
    updateConnectionWidgets();
}

void ArmDebugPanel::onValuesUpdated(const QVector<ArmDebugValue> &values)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    bool needWorkerUpdate = false;
    for (const ArmDebugValue &value : values) {
        const int entryIndex = m_entryByKey.value(value.key, -1);
        if (entryIndex < 0 || entryIndex >= m_entries.size())
            continue;
        Entry &entry = m_entries[entryIndex];
        const bool isPointer = entry.symbol.typeInfo.kind == DebugTypeKind::Pointer;
        const bool needed = entry.refresh
                || (isPointer && hasRefreshingDescendant(entryIndex));
        if (!needed)
            continue;
        entry.lastBytes = value.bytes;
        entry.hasValue = true;
        entry.valid = value.valid;
        entry.error = value.error;

        bool targetChanged = false;
        if (isPointer && value.valid)
            targetChanged = applyPointerLiveValue(entryIndex, value.bytes);
        updateValueDisplay(entryIndex);
        if (m_plotActive && m_activePlotKeys.contains(entry.key) && value.valid && entry.refresh
            && canPlot(entry)) {
            double number = 0;
            if (debugValueToNumber(value.bytes, &number, entry.symbol.typeInfo) && m_plotServer)
                m_plotServer->append(plotKeyFor(entry), number, now);
        }
        if (targetChanged && entry.childrenCreated) {
            updateSubtreeAddresses(entryIndex);
            clearDescendantValues(entryIndex);
            updateTreeAddresses(entryIndex);
            needWorkerUpdate = true;
        }
    }
    if (needWorkerUpdate)
        updateWorkerSymbols();
}

void ArmDebugPanel::onTableItemChanged(QTableWidgetItem *item)
{
    if (!item || (item->column() != RefreshColumn && item->column() != PlotColumn))
        return;
    const int row = item->row();
    if (row < 0 || row >= m_selectedEntries.size())
        return;
    const int entryIndex = m_selectedEntries.at(row);
    if (item->column() == RefreshColumn)
        onRefreshToggled(entryIndex, item->checkState() == Qt::Checked);
    else
        onPlotToggled(entryIndex, item->checkState() == Qt::Checked);
}

void ArmDebugPanel::onFormatChanged(int entryIndex, DebugValueFormat format)
{
    if (entryIndex < 0 || entryIndex >= m_entries.size())
        return;
    if (m_plotActive && m_activePlotKeys.contains(m_entries.at(entryIndex).key)) {
        updateRowWidgets(entryIndex);
        return;
    }
    Entry &entry = m_entries[entryIndex];
    if (entry.format == format)
        return;
    entry.format = format;
    if (entry.plot && (!entry.refresh || !canPlot(entry)))
        entry.plot = false;
    updateRowWidgets(entryIndex);
    syncPlotGroups();
    updatePlotButton();
    saveConfig();
}

void ArmDebugPanel::onRefreshToggled(int entryIndex, bool checked)
{
    if (entryIndex < 0 || entryIndex >= m_entries.size())
        return;
    if (m_plotActive && m_activePlotKeys.contains(m_entries.at(entryIndex).key)) {
        updateRowWidgets(entryIndex);
        return;
    }
    if (!isSelectable(m_entries.at(entryIndex))) {
        updateRowWidgets(entryIndex);
        return;
    }
    Entry &entry = m_entries[entryIndex];
    if (entry.refresh == checked) {
        updateRowWidgets(entryIndex);
        return;
    }
    entry.refresh = checked;
    if (!checked) {
        entry.plot = false;
        entry.lastBytes.clear();
        entry.hasValue = false;
        entry.valid = false;
        entry.error.clear();
    }
    updateRowWidgets(entryIndex);
    updateWorkerSymbols();
    syncPlotGroups();
    updatePlotButton();
    saveConfig();
}

void ArmDebugPanel::onPlotToggled(int entryIndex, bool checked)
{
    if (entryIndex < 0 || entryIndex >= m_entries.size())
        return;
    if (m_plotActive) {
        updateRowWidgets(entryIndex);
        return;
    }
    if (!isSelectable(m_entries.at(entryIndex))) {
        updateRowWidgets(entryIndex);
        return;
    }
    Entry &entry = m_entries[entryIndex];
    if (checked) {
        if (!entry.refresh || !canPlot(entry))
            entry.plot = false;
        else
            entry.plot = true;
    } else {
        entry.plot = false;
    }
    updateRowWidgets(entryIndex);
    updatePlotButton();
    saveConfig();
}

void ArmDebugPanel::onSeriesColorChanged(const QString &seriesKey, const QColor &color)
{
    for (Entry &entry : m_entries) {
        if (!entry.refresh || !entry.plot || plotKeyFor(entry) != seriesKey)
            continue;
        entry.color = color.name();
        saveConfig();
        return;
    }
}

void ArmDebugPanel::onViewerClosed(const QString &groupKey)
{
    if (groupKey != QString::fromLatin1(kGroupKey))
        return;
    if (m_plotActive || !m_activePlotKeys.isEmpty()) {
        m_plotActive = false;
        m_activePlotKeys.clear();
        syncPlotGroups();
        for (int entryIndex : std::as_const(m_selectedEntries))
            updateRowWidgets(entryIndex);
    }
    updatePlotButton();
}

void ArmDebugPanel::updateRowWidgets(int entryIndex)
{
    if (entryIndex < 0 || entryIndex >= m_entries.size())
        return;
    const int row = m_selectedRows.value(entryIndex, -1);
    if (row < 0 || row >= m_table->rowCount())
        return;
    const Entry &entry = m_entries.at(entryIndex);
    const bool old = m_updatingTable;
    m_updatingTable = true;

    if (QTableWidgetItem *symbolItem = m_table->item(row, SymbolColumn)) {
        symbolItem->setText(entry.tooltipPath);
        symbolItem->setToolTip(entry.tooltipPath);
    }
    if (QTableWidgetItem *typeItem = m_table->item(row, TypeColumn)) {
        typeItem->setText(entry.symbol.typeInfo.isKnown()
                                  ? entry.symbol.typeInfo.displayName : QString());
        typeItem->setToolTip(entry.symbol.typeInfo.isKnown()
                                     ? entry.symbol.typeInfo.describe()
                                     : tr("No DWARF type information"));
    }
    if (QTableWidgetItem *addressItem = m_table->item(row, AddressColumn)) {
        addressItem->setText(formatAddress(entry.symbol.address));
        addressItem->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    }
    const bool activeCurve = m_plotActive && m_activePlotKeys.contains(entry.key);
    if (QTableWidgetItem *refreshItem = m_table->item(row, RefreshColumn)) {
        Qt::ItemFlags flags = Qt::ItemIsSelectable | Qt::ItemIsUserCheckable;
        if (!activeCurve)
            flags |= Qt::ItemIsEnabled;
        refreshItem->setFlags(flags);
        refreshItem->setCheckState(entry.refresh ? Qt::Checked : Qt::Unchecked);
        refreshItem->setToolTip(activeCurve
                                        ? tr("Stop plotting before changing Refresh")
                                        : tr("Read this symbol from the target periodically"));
    }

    if (QComboBox *combo = qobject_cast<QComboBox *>(m_table->cellWidget(row, FormatColumn))) {
        combo->setEnabled(!activeCurve);
        const int index = combo->findData(int(entry.format));
        if (index >= 0 && combo->currentIndex() != index)
            combo->setCurrentIndex(index);
    }

    if (QTableWidgetItem *plotItem = m_table->item(row, PlotColumn)) {
        const bool plotEnabled = entry.refresh && canPlot(entry);
        if (plotEnabled) {
            Qt::ItemFlags flags = Qt::ItemIsSelectable | Qt::ItemIsUserCheckable;
            if (!m_plotActive)
                flags |= Qt::ItemIsEnabled;
            plotItem->setFlags(flags);
            plotItem->setCheckState(entry.plot ? Qt::Checked : Qt::Unchecked);
            plotItem->setToolTip(m_plotActive
                                         ? tr("Stop plotting before changing curve selection")
                                         : tr("Preselect this value as a curve; click Start Plot to draw"));
        } else {
            plotItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            plotItem->setData(Qt::CheckStateRole, QVariant());
            plotItem->setText(QString());
            plotItem->setToolTip(!entry.refresh
                                         ? tr("Enable Refresh before plotting")
                                         : tr("Use a numeric format (up to 8 bytes) to plot"));
        }
    }
    m_updatingTable = old;
    updateValueDisplay(entryIndex);
}

void ArmDebugPanel::updateValueDisplay(int entryIndex)
{
    if (entryIndex < 0 || entryIndex >= m_entries.size())
        return;
    const int row = m_selectedRows.value(entryIndex, -1);
    if (row < 0 || row >= m_table->rowCount())
        return;
    QTableWidgetItem *item = m_table->item(row, ValueColumn);
    if (!item)
        return;
    const Entry &entry = m_entries.at(entryIndex);
    const bool old = m_updatingTable;
    m_updatingTable = true;
    if (!entry.refresh || !entry.hasValue) {
        item->setText(QString());
        item->setToolTip(QString());
    } else if (!entry.valid) {
        item->setText(tr("Error"));
        item->setToolTip(entry.error);
    } else {
        item->setText(formatDebugValue(entry.lastBytes, entry.format, entry.symbol.typeInfo));
        item->setToolTip(QStringLiteral("0x")
                         + QString::fromLatin1(entry.lastBytes.toHex().toUpper()));
    }
    m_updatingTable = old;
}

void ArmDebugPanel::updateTreeAddresses(int entryIndex)
{
    if (entryIndex < 0 || entryIndex >= m_entries.size())
        return;
    if (m_selectedRows.contains(entryIndex))
        updateRowWidgets(entryIndex);
    const QVector<int> children = m_entries.at(entryIndex).children;
    for (int child : children)
        updateTreeAddresses(child);
}

void ArmDebugPanel::updateSubtreeAddresses(int entryIndex)
{
    if (entryIndex < 0 || entryIndex >= m_entries.size())
        return;
    const Entry &parent = m_entries.at(entryIndex);
    if (parent.children.isEmpty())
        return;
    const bool isPointer = parent.symbol.typeInfo.kind == DebugTypeKind::Pointer;
    const bool pointerTargetKnown = !isPointer || parent.pointerTargetValid;
    const quint32 base = isPointer ? (pointerTargetKnown ? parent.targetAddress : 0)
                                   : parent.symbol.address;
    const QVector<int> children = parent.children;
    for (int childIdx : std::as_const(children)) {
        if (childIdx < 0 || childIdx >= m_entries.size())
            continue;
        m_entries[childIdx].symbol.address =
                pointerTargetKnown ? base + m_entries.at(childIdx).offset : 0;
        updateSubtreeAddresses(childIdx);
    }
}

void ArmDebugPanel::clearDescendantValues(int entryIndex)
{
    if (entryIndex < 0 || entryIndex >= m_entries.size())
        return;
    const QVector<int> children = m_entries.at(entryIndex).children;
    for (int childIdx : std::as_const(children)) {
        if (childIdx < 0 || childIdx >= m_entries.size())
            continue;
        Entry &child = m_entries[childIdx];
        child.lastBytes.clear();
        child.hasValue = false;
        child.valid = false;
        child.error.clear();
        if (child.symbol.typeInfo.kind == DebugTypeKind::Pointer) {
            child.pointerTargetValid = false;
            child.targetAddress = 0;
            initializePointerTarget(childIdx);
        }
        clearDescendantValues(childIdx);
        updateValueDisplay(childIdx);
    }
}

bool ArmDebugPanel::hasRefreshingDescendant(int entryIndex) const
{
    if (entryIndex < 0 || entryIndex >= m_entries.size())
        return false;
    const QVector<int> children = m_entries.at(entryIndex).children;
    for (int childIdx : std::as_const(children)) {
        if (childIdx < 0 || childIdx >= m_entries.size())
            continue;
        if (m_entries.at(childIdx).refresh || hasRefreshingDescendant(childIdx))
            return true;
    }
    return false;
}

void ArmDebugPanel::updateFormatComboTexts()
{
    for (int entryIndex : std::as_const(m_selectedEntries)) {
        const int row = m_selectedRows.value(entryIndex, -1);
        if (row < 0)
            continue;
        auto *combo = qobject_cast<QComboBox *>(m_table->cellWidget(row, FormatColumn));
        if (!combo)
            continue;
        for (int i = 0; i < combo->count(); ++i) {
            const auto format = DebugValueFormat(combo->itemData(i).toInt());
            combo->setItemText(i, formatLabel(format));
        }
    }
}

QString ArmDebugPanel::formatLabel(DebugValueFormat format) const
{
    switch (format) {
    case DebugValueFormat::Char:
        return tr("Char");
    case DebugValueFormat::String:
        return tr("String");
    case DebugValueFormat::Decimal:
        return tr("Decimal");
    case DebugValueFormat::Binary:
        return tr("Binary");
    case DebugValueFormat::Hex:
        return tr("Hex");
    }
    return QString();
}

void ArmDebugPanel::updateWorkerSymbols()
{
    if (!m_worker)
        return;
    QVector<ArmDebugSymbolRequest> requests;
    for (int entryIndex = 0; entryIndex < m_entries.size(); ++entryIndex) {
        const Entry &entry = m_entries.at(entryIndex);
        const bool isPointer = entry.symbol.typeInfo.kind == DebugTypeKind::Pointer;
        const bool needed = entry.refresh
                || (isPointer && hasRefreshingDescendant(entryIndex));
        if (!needed || entry.symbol.size == 0 || entry.symbol.address == 0)
            continue;
        ArmDebugSymbolRequest request;
        request.key = entry.key;
        request.address = entry.symbol.address;
        request.size = entry.symbol.size;
        requests.append(request);
    }
    m_worker->setSymbols(requests);
}

bool ArmDebugPanel::isSelectable(const Entry &entry)
{
    if (entry.symbol.size == 0)
        return false;
    const DebugTypeInfo &type = entry.symbol.typeInfo;
    // 结构体/联合体/数组不是基本类型，行本身只作为可展开的分组，选择留给叶子成员
    if (!type.isKnown())
        return true;
    return type.kind == DebugTypeKind::Scalar || type.kind == DebugTypeKind::Enum
            || type.kind == DebugTypeKind::Pointer;
}

bool ArmDebugPanel::canPlot(const Entry &entry)
{
    return entry.symbol.size >= 1 && entry.symbol.size <= 8
            && debugTypeIsNumeric(entry.symbol.typeInfo, entry.symbol.size)
            && debugFormatIsNumeric(entry.format);
}

QString ArmDebugPanel::plotKeyFor(const Entry &entry) const
{
    return QString::fromLatin1(kGroupKey) + QLatin1Char(':') + entry.key;
}

QColor ArmDebugPanel::colorForKey(const QString &key) const
{
    const int count = int(sizeof(kSeriesColors) / sizeof(kSeriesColors[0]));
    return kSeriesColors[stableHash(key) % quint32(count)];
}

void ArmDebugPanel::startPlotting()
{
    if (m_plotActive)
        return;
    QSet<QString> keys;
    for (const Entry &entry : std::as_const(m_entries)) {
        if (entry.show && entry.refresh && entry.plot && canPlot(entry))
            keys.insert(entry.key);
    }
    if (keys.isEmpty()) {
        QMessageBox::information(this, tr("ARM Debug"),
                                 tr("Select at least one curve to plot"));
        updatePlotButton();
        return;
    }
    m_activePlotKeys = keys;
    m_plotActive = true;
    syncPlotGroups();
    for (int entryIndex : std::as_const(m_selectedEntries))
        updateRowWidgets(entryIndex);
    updatePlotButton();
}

void ArmDebugPanel::updatePlotButton()
{
    if (m_selectButton)
        m_selectButton->setEnabled(!m_plotActive);
    if (!m_plotButton)
        return;
    if (m_plotActive) {
        m_plotButton->setEnabled(false);
        m_plotButton->setToolTip(tr("Plotting in progress; close the plot window to change curves"));
        return;
    }
    bool hasPlot = false;
    for (const Entry &entry : std::as_const(m_entries)) {
        if (entry.show && entry.refresh && entry.plot && canPlot(entry)) {
            hasPlot = true;
            break;
        }
    }
    m_plotButton->setEnabled(hasPlot);
    m_plotButton->setToolTip(hasPlot
                                     ? tr("Open rts-plot for the checked curves")
                                     : tr("Check Plot on at least one refreshed numeric symbol"));
}

void ArmDebugPanel::syncPlotGroups()
{
    if (!m_plotServer)
        return;
    QVector<PlotServer::GroupDefinition> groups;
    if (m_plotActive && !m_activePlotKeys.isEmpty()) {
        PlotServer::GroupDefinition group;
        group.key = QString::fromLatin1(kGroupKey);
        group.title = tr("ARM Debug");
        for (const Entry &entry : std::as_const(m_entries)) {
            if (!m_activePlotKeys.contains(entry.key) || !entry.refresh || !canPlot(entry))
                continue;
            PlotServer::SeriesDefinition series;
            series.key = plotKeyFor(entry);
            series.title = entry.tooltipPath;
            series.color = entry.color.isEmpty() ? colorForKey(series.key) : QColor(entry.color);
            if (!series.color.isValid())
                series.color = colorForKey(series.key);
            group.series.append(series);
        }
        if (!group.series.isEmpty())
            groups.append(group);
    }
    m_plotServer->syncSeriesFor(QString::fromLatin1(kGroupKey), groups);
}

void ArmDebugPanel::loadConfig()
{
    m_loading = true;
    m_pendingStates.clear();
    const QJsonObject object = JsonStore::read(configPath()).object();
    if (!object.isEmpty()) {
        m_elfEdit->setText(object.value(QStringLiteral("elf")).toString());
        const int probeIndex = m_probeCombo->findText(object.value(QStringLiteral("probe")).toString());
        if (probeIndex >= 0)
            m_probeCombo->setCurrentIndex(probeIndex);
        const int speedIndex = m_speedCombo->findData(object.value(QStringLiteral("speedKHz")).toInt());
        if (speedIndex >= 0)
            m_speedCombo->setCurrentIndex(speedIndex);
        m_chipEdit->setText(object.value(QStringLiteral("chip")).toString());
        m_intervalSpin->setValue(object.value(QStringLiteral("intervalMs")).toInt(200));

        const QJsonArray savedSymbols = object.value(QStringLiteral("symbols")).toArray();
        for (const QJsonValue &value : savedSymbols) {
            const QJsonObject saved = value.toObject();
            QString key = saved.value(QStringLiteral("key")).toString();
            if (key.isEmpty()) {
                const QString name = saved.value(QStringLiteral("name")).toString();
                const quint32 address = quint32(saved.value(QStringLiteral("address")).toDouble());
                key = debugSymbolKey(name, address);
            }
            PendingState state;
            if (saved.contains(QStringLiteral("format"))) {
                state.format = debugFormatFromString(saved.value(QStringLiteral("format")).toString());
                state.hasFormat = true;
            }
            state.show = saved.value(QStringLiteral("show")).toBool();
            state.refresh = saved.value(QStringLiteral("refresh")).toBool();
            state.plot = saved.value(QStringLiteral("plot")).toBool();
            state.color = saved.value(QStringLiteral("color")).toString();
            m_pendingStates.insert(key, state);
        }
    }
    const QString path = m_elfEdit->text().trimmed();
    if (!path.isEmpty() && QFileInfo::exists(path))
        loadSymbolsFromFile(false);
    m_restoreStates.clear();
    m_pendingStates.clear();
    m_loading = false;
}

void ArmDebugPanel::saveConfig() const
{
    if (m_loading)
        return;
    QJsonObject object;
    object.insert(QStringLiteral("elf"), m_elfEdit->text());
    object.insert(QStringLiteral("probe"), m_probeCombo->currentText());
    object.insert(QStringLiteral("chip"), m_chipEdit->text());
    object.insert(QStringLiteral("speedKHz"), m_speedCombo->currentData().toInt());
    object.insert(QStringLiteral("intervalMs"), m_intervalSpin->value());
    QJsonArray symbols;
    for (const Entry &entry : std::as_const(m_entries)) {
        if (!entry.show && !entry.plot)
            continue;
        QJsonObject saved;
        saved.insert(QStringLiteral("key"), entry.key);
        saved.insert(QStringLiteral("name"), entry.symbol.name);
        saved.insert(QStringLiteral("address"), double(entry.symbol.address));
        saved.insert(QStringLiteral("size"), int(entry.symbol.size));
        saved.insert(QStringLiteral("format"), debugFormatToString(entry.format));
        saved.insert(QStringLiteral("show"), entry.show);
        saved.insert(QStringLiteral("refresh"), entry.refresh);
        saved.insert(QStringLiteral("plot"), entry.plot);
        if (!entry.color.isEmpty())
            saved.insert(QStringLiteral("color"), entry.color);
        symbols.append(saved);
    }
    object.insert(QStringLiteral("symbols"), symbols);
    JsonStore::write(configPath(), QJsonDocument(object), "ARM debug setting");
}

void ArmDebugPanel::retranslateUi()
{
    m_elfLabel->setText(tr("ELF/AXF file"));
    m_elfEdit->setPlaceholderText(tr("Path to .elf / .axf with symbols"));
    m_browseButton->setText(tr("Browse..."));
    m_loadButton->setText(tr("Load"));
    m_probeLabel->setText(tr("Debug probe"));
    m_speedCombo->setToolTip(tr("SWD clock speed. Lower it if reading variables is unreliable"));
    m_chipLabel->setText(tr("Chip"));
    m_chipEdit->setPlaceholderText(tr("e.g. GD32C231F8P6TR, or Cortex-M23 if not listed"));
    m_chipRefreshButton->setText(m_deviceList->isRefreshing() ? tr("Updating...") : tr("Update list"));
    m_chipRefreshButton->setToolTip(tr("Get the supported device list from J-Link"));
    m_intervalLabel->setText(tr("Refresh interval"));
    m_intervalSpin->setToolTip(tr("How often the selected symbols are read from the target"));
    m_statusLabel->setToolTip(m_lastError);
    m_selectButton->setText(tr("Select Symbols..."));
    m_plotButton->setText(tr("Start Plot"));
    m_table->setHorizontalHeaderLabels({tr("Refresh"), tr("Symbol"), tr("Type"), tr("Address"),
                                        tr("Format"), tr("Value"), tr("Plot")});
    updateCountLabel();
    updateFormatComboTexts();
    for (int entryIndex : std::as_const(m_selectedEntries))
        updateRowWidgets(entryIndex);
    updateConnectionWidgets();
    updateStatusText();
    updatePlotButton();
    syncPlotGroups();
}
