#include "analyzer/armmemoryanalyzerpanel.h"

#include "common/jsonstore.h"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTreeWidget>
#include <QStringList>
#include <QTreeWidgetItem>

#include <cstddef>
#include <string>
#include <utility>

namespace {

enum LayoutColumn {
    LayoutSelect = 0,
    LayoutName,
    LayoutAddress,
    LayoutSize,
    LayoutUsed,
    LayoutFree,
    LayoutColumnCount,
};

enum FileColumn {
    FileName = 0,
    FileText,
    FileData,
    FileBss,
    FileColumnCount,
};

enum class RowType {
    Region,
    Section,
    Symbol,
};

constexpr int PercentRole = Qt::UserRole + 1;
constexpr int SortRole = Qt::UserRole + 2;
constexpr int RowTypeRole = Qt::UserRole + 3;

QString configPath()
{
    return JsonStore::settingsPath(QStringLiteral("arm_memory_analyzer.json"));
}

QString fromStd(const std::string &text)
{
    return QString::fromStdString(text);
}

QString formatSize(quint64 bytes)
{
    auto trimNumber = [](double value) {
        QString text = QString::number(value, 'f', 2);
        while (text.endsWith(QLatin1Char('0')))
            text.chop(1);
        if (text.endsWith(QLatin1Char('.')))
            text.chop(1);
        return text;
    };
    constexpr double kKb = 1024.0;
    constexpr double kMb = kKb * 1024.0;
    constexpr double kGb = kMb * 1024.0;
    if (double(bytes) < kKb)
        return QStringLiteral("%1 B").arg(bytes);
    if (double(bytes) < kMb)
        return trimNumber(double(bytes) / kKb) + QStringLiteral(" KB");
    if (double(bytes) < kGb)
        return trimNumber(double(bytes) / kMb) + QStringLiteral(" MB");
    return trimNumber(double(bytes) / kGb) + QStringLiteral(" GB");
}

QString formatAddress(quint32 address)
{
    return QStringLiteral("0x%1").arg(address, 8, 16, QLatin1Char('0'));
}

// 数值列按 SortRole 比较，文本列按不区分大小写的本地化顺序比较
class SortableTreeItem : public QTreeWidgetItem
{
public:
    using QTreeWidgetItem::QTreeWidgetItem;

    bool operator<(const QTreeWidgetItem &other) const override
    {
        const QTreeWidget *tree = treeWidget();
        const int column = tree ? tree->sortColumn() : 0;
        const QVariant left = data(column, SortRole);
        const QVariant right = other.data(column, SortRole);
        if (left.isValid() && right.isValid()) {
            if (left.metaType().id() == QMetaType::QString
                && right.metaType().id() == QMetaType::QString) {
                return QString::localeAwareCompare(left.toString(), right.toString()) < 0;
            }
            return left.toDouble() < right.toDouble();
        }
        return QTreeWidgetItem::operator<(other);
    }
};

// 区域行的第一列画使用率进度条和百分比
class UsageBarDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        const QVariant percentValue = index.data(PercentRole);
        if (!percentValue.isValid()) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }
        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, index);
        opt.text.clear();
        const QWidget *widget = opt.widget;
        QStyle *style = widget ? widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, widget);

        const QRect barRect = option.rect.adjusted(5, 4, -5, -4);
        if (barRect.width() <= 0 || barRect.height() <= 0)
            return;
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setPen(Qt::NoPen);
        const QRectF outer(barRect);
        painter->setBrush(QColor(0xe4, 0xe7, 0xeb));
        painter->drawRoundedRect(outer, 3, 3);
        const double percent = qBound(0.0, percentValue.toDouble(), 100.0);
        QRectF inner(outer.x(), outer.y(), outer.width() * percent / 100.0, outer.height());
        if (inner.width() > 0.5) {
            painter->setBrush(QColor(0x4a, 0xa3, 0xe8));
            painter->drawRoundedRect(inner, 3, 3);
        }
        painter->setPen(QColor(0x1f, 0x29, 0x37));
        QFont font = option.font;
        if (font.pointSizeF() > 0)
            font.setPointSizeF(qMax(6.0, font.pointSizeF() * 0.88));
        painter->setFont(font);
        painter->drawText(barRect, Qt::AlignCenter,
                          QString::number(percent, 'f', 2) + QLatin1Char('%'));
        painter->restore();
    }
};

void setSortValue(QTreeWidgetItem *item, int column, double value)
{
    item->setData(column, SortRole, value);
}

void setTextValue(QTreeWidgetItem *item, int column, const QString &text)
{
    item->setText(column, text);
    item->setData(column, SortRole, text.toLower());
}

} // namespace

ArmMemoryAnalyzerPanel::ArmMemoryAnalyzerPanel(QWidget *parent)
    : QWidget(parent)
{
    m_elfLabel = new QLabel(this);
    m_elfEdit = new QLineEdit(this);
    m_elfBrowseButton = new QPushButton(this);
    m_mapLabel = new QLabel(this);
    m_mapEdit = new QLineEdit(this);
    m_mapBrowseButton = new QPushButton(this);
    m_analyzeButton = new QPushButton(this);
    m_viewLabel = new QLabel(this);
    m_modeCombo = new QComboBox(this);
    m_modeCombo->addItem(QString(), 0);
    m_modeCombo->addItem(QString(), 1);
    m_statusLabel = new QLabel(this);
    m_statusLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_statusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

    m_stack = new QStackedWidget(this);

    m_layoutTree = new QTreeWidget(this);
    m_layoutTree->setColumnCount(LayoutColumnCount);
    m_layoutTree->setAlternatingRowColors(true);
    m_layoutTree->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_layoutTree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_layoutTree->setItemDelegateForColumn(LayoutSelect, new UsageBarDelegate(m_layoutTree));
    m_layoutTree->header()->setSectionResizeMode(LayoutSelect, QHeaderView::Fixed);
    m_layoutTree->setColumnWidth(LayoutSelect, 96);
    m_layoutTree->header()->setSectionResizeMode(LayoutName, QHeaderView::Stretch);
    m_layoutTree->header()->setSectionResizeMode(LayoutAddress, QHeaderView::ResizeToContents);
    m_layoutTree->header()->setSectionResizeMode(LayoutSize, QHeaderView::ResizeToContents);
    m_layoutTree->header()->setSectionResizeMode(LayoutUsed, QHeaderView::ResizeToContents);
    m_layoutTree->header()->setSectionResizeMode(LayoutFree, QHeaderView::ResizeToContents);
    m_layoutTree->setSortingEnabled(true);
    m_layoutTree->sortByColumn(LayoutAddress, Qt::AscendingOrder);

    m_fileTree = new QTreeWidget(this);
    m_fileTree->setColumnCount(FileColumnCount);
    m_fileTree->setAlternatingRowColors(true);
    m_fileTree->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_fileTree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_fileTree->header()->setSectionResizeMode(FileName, QHeaderView::Stretch);
    m_fileTree->header()->setSectionResizeMode(FileText, QHeaderView::ResizeToContents);
    m_fileTree->header()->setSectionResizeMode(FileData, QHeaderView::ResizeToContents);
    m_fileTree->header()->setSectionResizeMode(FileBss, QHeaderView::ResizeToContents);
    m_fileTree->setSortingEnabled(true);
    m_fileTree->sortByColumn(FileName, Qt::AscendingOrder);

    m_stack->addWidget(m_layoutTree);
    m_stack->addWidget(m_fileTree);

    auto *form = new QGridLayout;
    form->setColumnStretch(1, 1);
    form->addWidget(m_elfLabel, 0, 0);
    form->addWidget(m_elfEdit, 0, 1);
    form->addWidget(m_elfBrowseButton, 0, 2);
    form->addWidget(m_mapLabel, 1, 0);
    form->addWidget(m_mapEdit, 1, 1);
    form->addWidget(m_mapBrowseButton, 1, 2);

    auto *toolbar = new QHBoxLayout;
    toolbar->addWidget(m_analyzeButton);
    toolbar->addSpacing(12);
    toolbar->addWidget(m_viewLabel);
    toolbar->addWidget(m_modeCombo);
    toolbar->addStretch(1);
    toolbar->addWidget(m_statusLabel);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    layout->addLayout(form);
    layout->addLayout(toolbar);
    layout->addWidget(m_stack, 1);

    connect(m_elfBrowseButton, &QPushButton::clicked, this, &ArmMemoryAnalyzerPanel::browseElf);
    connect(m_mapBrowseButton, &QPushButton::clicked, this, &ArmMemoryAnalyzerPanel::browseMap);
    connect(m_analyzeButton, &QPushButton::clicked, this, [this] { loadFiles(true); });
    connect(m_elfEdit, &QLineEdit::returnPressed, this, [this] { loadFiles(true); });
    connect(m_mapEdit, &QLineEdit::returnPressed, this, [this] { loadFiles(true); });
    connect(m_elfEdit, &QLineEdit::textChanged, this, [this] { saveConfig(); });
    connect(m_mapEdit, &QLineEdit::textChanged, this, [this] { saveConfig(); });
    connect(m_modeCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_stack->setCurrentIndex(index);
        saveConfig();
    });
    connect(m_layoutTree, &QTreeWidget::itemChanged, this,
            &ArmMemoryAnalyzerPanel::onLayoutItemChanged);

    loadConfig();
    retranslateUi();
    if (!m_hasAnalysis && m_summaryText.isEmpty())
        m_summaryText = tr("Select an ELF and MAP file to analyze");
    updateStatusText();
}

void ArmMemoryAnalyzerPanel::retranslateUi()
{
    m_elfLabel->setText(tr("ELF/AXF file"));
    m_elfEdit->setPlaceholderText(tr("Path to .elf / .axf with symbols"));
    m_elfBrowseButton->setText(tr("Browse..."));
    m_mapLabel->setText(tr("MAP file"));
    m_mapEdit->setPlaceholderText(tr("Path to linker .map file"));
    m_mapBrowseButton->setText(tr("Browse..."));
    m_analyzeButton->setText(tr("Analyze"));
    m_viewLabel->setText(tr("View"));
    m_modeCombo->setItemText(0, tr("Memory Layout"));
    m_modeCombo->setItemText(1, tr("By File"));
    m_layoutTree->setHeaderLabels({tr("Sel"), tr("Name"), tr("Address"), tr("Size"),
                                   tr("Used"), tr("Free")});
    m_fileTree->setHeaderLabels({tr("File"), tr("Text"), tr("Data"), tr("BSS")});
    if (m_hasAnalysis)
        rebuildTrees();
    updateStatusText();
}

void ArmMemoryAnalyzerPanel::browseElf()
{
    QString start = m_elfEdit->text().trimmed();
    if (start.isEmpty())
        start = QDir::homePath();
    else
        start = QFileInfo(start).absolutePath();
    const QString path = QFileDialog::getOpenFileName(
            this, tr("Select ELF/AXF file"), start,
            tr("ELF / AXF (*.elf *.axf *.out *.ELF *.AXF);;All files (*)"));
    if (path.isEmpty())
        return;
    m_elfEdit->setText(path);
    loadFiles(true);
}

void ArmMemoryAnalyzerPanel::browseMap()
{
    QString start = m_mapEdit->text().trimmed();
    if (start.isEmpty())
        start = QDir::homePath();
    else
        start = QFileInfo(start).absolutePath();
    const QString path = QFileDialog::getOpenFileName(
            this, tr("Select MAP file"), start,
            tr("MAP files (*.map *.MAP);;All files (*)"));
    if (path.isEmpty())
        return;
    m_mapEdit->setText(path);
    loadFiles(true);
}

bool ArmMemoryAnalyzerPanel::loadFiles(bool warnOnError)
{
    const QString elfPath = m_elfEdit->text().trimmed();
    const QString mapPath = m_mapEdit->text().trimmed();
    auto fail = [this, warnOnError](const QString &message) {
        m_hasAnalysis = false;
        m_analysis = {};
        m_updatingTree = true;
        m_layoutTree->clear();
        m_fileTree->clear();
        m_updatingTree = false;
        m_summaryText = message;
        updateStatusText();
        if (warnOnError)
            QMessageBox::warning(this, tr("ARM Memory Analyzer"), message);
        return false;
    };

    if (elfPath.isEmpty())
        return fail(tr("Select an ELF or AXF file"));

    QFile elfFile(elfPath);
    if (!elfFile.open(QIODevice::ReadOnly))
        return fail(tr("Cannot open %1: %2").arg(elfPath, elfFile.errorString()));
    const QByteArray elfData = elfFile.readAll();

    QByteArray mapData;
    if (!mapPath.isEmpty()) {
        QFile mapFile(mapPath);
        if (!mapFile.open(QIODevice::ReadOnly))
            return fail(tr("Cannot open %1: %2").arg(mapPath, mapFile.errorString()));
        mapData = mapFile.readAll();
    }

    MemCli::BuildAnalysis result;
    std::string error;
    const std::string elfBytes(elfData.constData(), std::size_t(elfData.size()));
    const std::string mapBytes(mapData.constData(), std::size_t(mapData.size()));
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool ok = MemCli::analyze(elfBytes, mapBytes, &result, &error);
    QApplication::restoreOverrideCursor();
    if (!ok)
        return fail(fromStd(error));

    m_analysis = std::move(result);
    m_hasAnalysis = true;
    rebuildTrees();

    QString summary = tr("Loaded %1 symbols, %2 sections, %3 files")
                              .arg(m_analysis.symbols.size())
                              .arg(m_analysis.sections.size())
                              .arg(m_analysis.files.size());
    if (!m_analysis.warnings.empty()) {
        QStringList warnings;
        for (const std::string &warning : m_analysis.warnings)
            warnings.append(fromStd(warning));
        summary += QStringLiteral("  |  ") + warnings.join(QStringLiteral("; "));
    }
    m_summaryText = summary;
    saveConfig();
    updateStatusText();
    return true;
}

void ArmMemoryAnalyzerPanel::rebuildTrees()
{
    rebuildLayoutTree();
    rebuildFileTree();
}

void ArmMemoryAnalyzerPanel::rebuildLayoutTree()
{
    const int sortColumn = m_layoutTree->sortColumn() >= 0 ? m_layoutTree->sortColumn()
                                                           : int(LayoutAddress);
    const Qt::SortOrder sortOrder = m_layoutTree->header()->sortIndicatorOrder();
    m_updatingTree = true;
    m_layoutTree->setSortingEnabled(false);
    m_layoutTree->clear();

    for (const MemCli::MemoryRegion &region : m_analysis.regions) {
        auto *regionItem = new SortableTreeItem(m_layoutTree);
        const double percent =
                region.length > 0 ? double(region.used) * 100.0 / double(region.length) : 0.0;
        const quint64 freeBytes = region.length > region.used ? region.length - region.used : 0;
        regionItem->setData(LayoutSelect, PercentRole, percent);
        setSortValue(regionItem, LayoutSelect, percent);
        regionItem->setData(LayoutSelect, RowTypeRole, int(RowType::Region));
        setTextValue(regionItem, LayoutName, fromStd(region.name));
        regionItem->setText(LayoutAddress, formatAddress(region.origin));
        setSortValue(regionItem, LayoutAddress, double(region.origin));
        regionItem->setText(LayoutSize, formatSize(region.length));
        setSortValue(regionItem, LayoutSize, double(region.length));
        regionItem->setText(LayoutUsed, formatSize(region.used));
        setSortValue(regionItem, LayoutUsed, double(region.used));
        regionItem->setText(LayoutFree, formatSize(freeBytes));
        setSortValue(regionItem, LayoutFree, double(freeBytes));
        if (!region.attributes.empty())
            regionItem->setToolTip(LayoutName, tr("Attributes: %1").arg(fromStd(region.attributes)));
        QFont bold = regionItem->font(LayoutName);
        bold.setBold(true);
        regionItem->setFont(LayoutName, bold);

        for (int sectionIndex : region.sectionIndices) {
            if (sectionIndex < 0 || std::size_t(sectionIndex) >= m_analysis.sections.size())
                continue;
            const MemCli::BuildSection &section = m_analysis.sections.at(sectionIndex);
            auto *sectionItem = new SortableTreeItem(regionItem);
            sectionItem->setData(LayoutSelect, RowTypeRole, int(RowType::Section));
            setSortValue(sectionItem, LayoutSelect, 0.0);
            setTextValue(sectionItem, LayoutName, fromStd(section.name));
            sectionItem->setText(LayoutAddress, formatAddress(section.address));
            setSortValue(sectionItem, LayoutAddress, double(section.address));
            sectionItem->setText(LayoutSize, formatSize(section.size));
            setSortValue(sectionItem, LayoutSize, double(section.size));
            sectionItem->setText(LayoutUsed, QString());
            setSortValue(sectionItem, LayoutUsed, 0.0);
            sectionItem->setText(LayoutFree, QString());
            setSortValue(sectionItem, LayoutFree, 0.0);
            if (section.hasLoadAddress && section.loadAddress != section.address) {
                sectionItem->setToolTip(
                        LayoutName,
                        tr("Initial values stored at %1")
                                .arg(formatAddress(section.loadAddress)));
            }

            for (int symbolIndex : section.symbolIndices) {
                if (symbolIndex < 0 || std::size_t(symbolIndex) >= m_analysis.symbols.size())
                    continue;
                const MemCli::BuildSymbol &symbol =
                        m_analysis.symbols.at(symbolIndex);
                auto *symbolItem = new SortableTreeItem(sectionItem);
                symbolItem->setFlags(symbolItem->flags() | Qt::ItemIsUserCheckable);
                symbolItem->setCheckState(LayoutSelect, Qt::Unchecked);
                symbolItem->setData(LayoutSelect, RowTypeRole, int(RowType::Symbol));
                setSortValue(symbolItem, LayoutSelect, 0.0);
                setTextValue(symbolItem, LayoutName, fromStd(symbol.name));
                symbolItem->setText(LayoutAddress, formatAddress(symbol.address));
                setSortValue(symbolItem, LayoutAddress, double(symbol.address));
                symbolItem->setText(LayoutSize, formatSize(symbol.size));
                setSortValue(symbolItem, LayoutSize, double(symbol.size));
                symbolItem->setText(LayoutUsed, QString());
                setSortValue(symbolItem, LayoutUsed, 0.0);
                symbolItem->setText(LayoutFree, QString());
                setSortValue(symbolItem, LayoutFree, 0.0);
                const QString file = symbol.file.empty() ? tr("(unknown)") : fromStd(symbol.file);
                symbolItem->setToolTip(
                        LayoutName,
                        tr("%1\nSection: %2\nFile: %3\nAddress: %4")
                                .arg(fromStd(symbol.name), fromStd(symbol.section), file,
                                     formatAddress(symbol.address)));
            }
        }

        // 有初始值的节（如 .data）执行在 RAM，但初始值镜像存放在 FLASH
        for (int sectionIndex : region.loadSectionIndices) {
            if (sectionIndex < 0 || std::size_t(sectionIndex) >= m_analysis.sections.size())
                continue;
            const MemCli::BuildSection &section = m_analysis.sections.at(sectionIndex);
            auto *sectionItem = new SortableTreeItem(regionItem);
            sectionItem->setData(LayoutSelect, RowTypeRole, int(RowType::Section));
            setSortValue(sectionItem, LayoutSelect, 0.0);
            setTextValue(sectionItem, LayoutName, fromStd(section.name));
            sectionItem->setText(LayoutAddress, formatAddress(section.loadAddress));
            setSortValue(sectionItem, LayoutAddress, double(section.loadAddress));
            sectionItem->setText(LayoutSize, formatSize(section.size));
            setSortValue(sectionItem, LayoutSize, double(section.size));
            sectionItem->setText(LayoutUsed, QString());
            setSortValue(sectionItem, LayoutUsed, 0.0);
            sectionItem->setText(LayoutFree, QString());
            setSortValue(sectionItem, LayoutFree, 0.0);
            sectionItem->setToolTip(
                    LayoutName,
                    tr("Load image of %1 (executes at %2)")
                            .arg(fromStd(section.name), formatAddress(section.address)));
        }
    }

    m_layoutTree->setSortingEnabled(true);
    m_layoutTree->sortByColumn(sortColumn, sortOrder);
    for (int i = 0; i < m_layoutTree->topLevelItemCount(); ++i)
        m_layoutTree->topLevelItem(i)->setExpanded(true);
    m_updatingTree = false;
}

void ArmMemoryAnalyzerPanel::rebuildFileTree()
{
    const int sortColumn =
            m_fileTree->sortColumn() >= 0 ? m_fileTree->sortColumn() : int(FileName);
    const Qt::SortOrder sortOrder = m_fileTree->header()->sortIndicatorOrder();
    m_updatingTree = true;
    m_fileTree->setSortingEnabled(false);
    m_fileTree->clear();

    for (const MemCli::FileSummary &summary : m_analysis.files) {
        auto *fileItem = new SortableTreeItem(m_fileTree);
        const QString displayName =
                summary.file.empty() ? tr("(unknown)") : fromStd(summary.file);
        setTextValue(fileItem, FileName, displayName);
        fileItem->setToolTip(FileName,
                             summary.objectPath.empty() ? displayName : fromStd(summary.objectPath));
        fileItem->setText(FileText, formatSize(summary.text));
        setSortValue(fileItem, FileText, double(summary.text));
        fileItem->setText(FileData, formatSize(summary.data));
        setSortValue(fileItem, FileData, double(summary.data));
        fileItem->setText(FileBss, formatSize(summary.bss));
        setSortValue(fileItem, FileBss, double(summary.bss));
        QFont bold = fileItem->font(FileName);
        bold.setBold(true);
        fileItem->setFont(FileName, bold);

        for (int symbolIndex : summary.symbolIndices) {
            if (symbolIndex < 0 || std::size_t(symbolIndex) >= m_analysis.symbols.size())
                continue;
            const MemCli::BuildSymbol &symbol = m_analysis.symbols.at(symbolIndex);
            auto *symbolItem = new SortableTreeItem(fileItem);
            setTextValue(symbolItem, FileName, fromStd(symbol.name));
            symbolItem->setToolTip(
                    FileName,
                    tr("%1\nSection: %2\nAddress: %3")
                            .arg(fromStd(symbol.name), fromStd(symbol.section), formatAddress(symbol.address)));
            symbolItem->setText(FileText, QString());
            setSortValue(symbolItem, FileText, 0.0);
            symbolItem->setText(FileData, QString());
            setSortValue(symbolItem, FileData, 0.0);
            symbolItem->setText(FileBss, QString());
            setSortValue(symbolItem, FileBss, 0.0);
            int categoryColumn = FileText;
            if (symbol.kind == MemCli::SymbolKind::Data)
                categoryColumn = FileData;
            else if (symbol.kind == MemCli::SymbolKind::Bss)
                categoryColumn = FileBss;
            symbolItem->setText(categoryColumn, formatSize(symbol.size));
            setSortValue(symbolItem, categoryColumn, double(symbol.size));
        }
    }

    m_fileTree->setSortingEnabled(true);
    m_fileTree->sortByColumn(sortColumn, sortOrder);
    m_updatingTree = false;
}

void ArmMemoryAnalyzerPanel::onLayoutItemChanged(QTreeWidgetItem *item, int column)
{
    if (m_updatingTree || !item || column != LayoutSelect)
        return;
    if (item->data(LayoutSelect, RowTypeRole).toInt() == int(RowType::Symbol))
        updateStatusText();
}

void ArmMemoryAnalyzerPanel::updateStatusText()
{
    QString text = m_summaryText;
    if (m_hasAnalysis) {
        int selected = 0;
        quint64 selectedBytes = 0;
        auto visit = [&](auto &&self, QTreeWidgetItem *item) -> void {
            if (item->data(LayoutSelect, RowTypeRole).toInt() == int(RowType::Symbol)
                && item->checkState(LayoutSelect) == Qt::Checked) {
                ++selected;
                selectedBytes += quint64(item->data(LayoutSize, SortRole).toDouble());
            }
            for (int i = 0; i < item->childCount(); ++i)
                self(self, item->child(i));
        };
        for (int i = 0; i < m_layoutTree->topLevelItemCount(); ++i)
            visit(visit, m_layoutTree->topLevelItem(i));
        if (selected > 0) {
            text += QStringLiteral("  |  ")
                    + tr("Selected: %1 symbols (%2)")
                              .arg(selected)
                              .arg(formatSize(selectedBytes));
        }
    }
    m_statusLabel->setText(text);
    m_statusLabel->setToolTip(text);
}

void ArmMemoryAnalyzerPanel::loadConfig()
{
    m_loading = true;
    const QJsonObject object = JsonStore::read(configPath()).object();
    if (!object.isEmpty()) {
        m_elfEdit->setText(object.value(QStringLiteral("elf")).toString());
        m_mapEdit->setText(object.value(QStringLiteral("map")).toString());
        const int modeIndex =
                m_modeCombo->findData(object.value(QStringLiteral("mode")).toInt(0));
        if (modeIndex >= 0)
            m_modeCombo->setCurrentIndex(modeIndex);
    }
    m_loading = false;

    const QString elfPath = m_elfEdit->text().trimmed();
    if (!elfPath.isEmpty() && QFileInfo::exists(elfPath))
        loadFiles(false);
}

void ArmMemoryAnalyzerPanel::saveConfig() const
{
    if (m_loading)
        return;
    QJsonObject object;
    object.insert(QStringLiteral("elf"), m_elfEdit->text());
    object.insert(QStringLiteral("map"), m_mapEdit->text());
    object.insert(QStringLiteral("mode"), m_modeCombo->currentData().toInt());
    JsonStore::write(configPath(), QJsonDocument(object), "ARM memory analyzer setting");
}
