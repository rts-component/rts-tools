#include "flash/armdebugselectdialog.h"

#include "flash/armdebugpanel.h"

#include <QDialogButtonBox>
#include <QEvent>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QProxyStyle>
#include <QPushButton>
#include <QStyle>
#include <QStyleOption>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

namespace {

enum SelectColumn {
    SelectColumn = 0,
    SymbolColumn,
    TypeColumn,
    AddressColumn,
    SizeColumn,
    ColumnCount,
};

// 树形展开指示器用 + / - 表示折叠与展开，保留原生的缩进和点击热区
class PlusMinusStyle : public QProxyStyle
{
public:
    void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter,
                       const QWidget *widget) const override
    {
        if (element == PE_IndicatorBranch && option && (option->state & State_Children)) {
            painter->save();
            painter->setRenderHint(QPainter::Antialiasing, true);
            const QRectF rect = option->rect;
            const qreal cx = rect.center().x();
            const qreal cy = rect.center().y();
            const qreal arm = qMin<qreal>(4.5, qMin(rect.width(), rect.height()) / 4.0);
            const QColor color = (option->state & State_MouseOver)
                    ? QColor(0x1e, 0x88, 0xe5) : QColor(0x4a, 0x58, 0x66);
            QPen pen(color, 1.7);
            pen.setCapStyle(Qt::RoundCap);
            painter->setPen(pen);
            painter->drawLine(QPointF(cx - arm, cy), QPointF(cx + arm, cy));
            if (!(option->state & State_Open))
                painter->drawLine(QPointF(cx, cy - arm), QPointF(cx, cy + arm));
            painter->restore();
            return;
        }
        QProxyStyle::drawPrimitive(element, option, painter, widget);
    }
};

} // namespace

ArmDebugSelectDialog::ArmDebugSelectDialog(ArmDebugPanel *panel, QWidget *parent)
    : IndependentDialog(parent)
    , m_panel(panel)
{
    setModal(true);

    m_filterEdit = new QLineEdit(this);
    m_hintLabel = new QLabel(this);
    m_countLabel = new QLabel(this);
    m_clearButton = new QPushButton(this);
    m_tree = new QTreeWidget(this);
    auto *branchStyle = new PlusMinusStyle;
    branchStyle->setParent(m_tree);
    m_tree->setStyle(branchStyle);
    m_tree->setColumnCount(ColumnCount);
    m_tree->setRootIsDecorated(true);
    m_tree->setIndentation(18);
    m_tree->setUniformRowHeights(true);
    m_tree->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
    m_tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_tree->header()->setSectionResizeMode(SymbolColumn, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(SelectColumn, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(TypeColumn, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(AddressColumn, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(SizeColumn, QHeaderView::ResizeToContents);

    auto *filterRow = new QHBoxLayout;
    filterRow->addWidget(m_filterEdit, 1);
    filterRow->addWidget(m_clearButton);
    filterRow->addWidget(m_countLabel);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(6);
    layout->addWidget(m_hintLabel);
    layout->addLayout(filterRow);
    layout->addWidget(m_tree, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    if (m_panel) {
        for (const auto &entry : std::as_const(m_panel->m_entries)) {
            if (entry.show)
                m_selectedKeys.insert(entry.key);
        }
    }

    connect(m_filterEdit, &QLineEdit::textChanged, this, &ArmDebugSelectDialog::applyFilter);
    connect(m_clearButton, &QPushButton::clicked, this, &ArmDebugSelectDialog::clearSelection);
    connect(m_tree, &QTreeWidget::itemChanged, this, &ArmDebugSelectDialog::onItemChanged);
    connect(m_tree, &QTreeWidget::itemExpanded, this, &ArmDebugSelectDialog::onItemExpanded);
    connect(m_tree, &QTreeWidget::itemCollapsed, this, &ArmDebugSelectDialog::onItemCollapsed);

    retranslateUi();
    buildTree();
    resize(840, 600);
    m_filterEdit->setFocus();
}

void ArmDebugSelectDialog::changeEvent(QEvent *event)
{
    if (event && event->type() == QEvent::LanguageChange)
        retranslateUi();
    IndependentDialog::changeEvent(event);
}

void ArmDebugSelectDialog::retranslateUi()
{
    setWindowTitle(tr("Select Symbols"));
    m_hintLabel->setText(tr("Check the symbols to monitor. Expand structures, arrays and pointers "
                            "to select their members."));
    m_filterEdit->setPlaceholderText(tr("Filter symbols by name"));
    m_clearButton->setText(tr("Clear Selection"));
    m_tree->setHeaderLabels({tr("Select"), tr("Symbol"), tr("Type"), tr("Address"), tr("Size")});
    updateCountLabel();
}

void ArmDebugSelectDialog::updateCountLabel()
{
    m_countLabel->setText(tr("%1 selected / %2 symbols")
                                  .arg(m_selectedKeys.size())
                                  .arg(m_panel ? m_panel->m_rootEntries.size() : 0));
}

void ArmDebugSelectDialog::clearSelection()
{
    m_selectedKeys.clear();
    const bool old = m_updating;
    m_updating = true;
    for (auto it = m_items.cbegin(); it != m_items.cend(); ++it) {
        QTreeWidgetItem *item = it.value();
        if (item && (item->flags() & Qt::ItemIsUserCheckable)
            && item->checkState(SelectColumn) != Qt::Unchecked) {
            item->setCheckState(SelectColumn, Qt::Unchecked);
        }
    }
    m_updating = old;
    updateCountLabel();
}

void ArmDebugSelectDialog::buildTree()
{
    if (!m_panel)
        return;
    const bool old = m_updating;
    m_updating = true;
    m_tree->clear();
    m_items.clear();
    const QVector<int> roots = m_panel->m_rootEntries;
    for (int root : roots)
        addItem(root, nullptr);
    m_updating = old;
    updateCountLabel();
    applyFilter(m_filterEdit->text());
}

QTreeWidgetItem *ArmDebugSelectDialog::addItem(int entryIndex, QTreeWidgetItem *parent)
{
    if (!m_panel || entryIndex < 0 || entryIndex >= m_panel->m_entries.size())
        return nullptr;
    const ArmDebugPanel::Entry &entry = m_panel->m_entries.at(entryIndex);
    QTreeWidgetItem *item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
    m_items.insert(entryIndex, item);
    item->setData(SymbolColumn, Qt::UserRole, entryIndex);
    item->setText(SymbolColumn, entry.displayName);
    item->setToolTip(SymbolColumn, entry.tooltipPath);
    item->setText(TypeColumn, entry.symbol.typeInfo.isKnown()
                                  ? entry.symbol.typeInfo.displayName : QString());
    item->setToolTip(TypeColumn, entry.symbol.typeInfo.isKnown()
                                        ? entry.symbol.typeInfo.describe()
                                        : tr("No DWARF type information"));
    item->setText(AddressColumn, ArmDebugPanel::formatAddress(entry.symbol.address));
    item->setTextAlignment(AddressColumn, Qt::AlignRight | Qt::AlignVCenter);
    item->setText(SizeColumn, QString::number(entry.symbol.size));
    item->setTextAlignment(SizeColumn, Qt::AlignRight | Qt::AlignVCenter);

    const bool expandable = m_panel->hasExpandableChildren(entry);
    if (ArmDebugPanel::isSelectable(entry)) {
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        item->setCheckState(SelectColumn,
                            m_selectedKeys.contains(entry.key) ? Qt::Checked : Qt::Unchecked);
    } else if (expandable) {
        // 结构体/数组等分组行：勾选表示选中其全部可选择的子符号，部分选中显示半选状态
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        item->setCheckState(SelectColumn, groupCheckState(entryIndex));
    } else {
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    }
    item->setChildIndicatorPolicy(expandable && !entry.childrenCreated
                                  ? QTreeWidgetItem::ShowIndicator
                                  : QTreeWidgetItem::DontShowIndicatorWhenChildless);
    if (expandable) {
        QFont font = item->font(SymbolColumn);
        font.setBold(true);
        for (int column = 0; column < ColumnCount; ++column) {
            item->setFont(column, font);
            item->setBackground(column, QColor(0xea, 0xf2, 0xfb));
        }
    } else if (entry.depth > 0) {
        for (int column = 0; column < ColumnCount; ++column)
            item->setBackground(column, QColor(0xf8, 0xfa, 0xfd));
    }

    if (entry.childrenCreated) {
        const QVector<int> children = entry.children;
        for (int child : children)
            addItem(child, item);
        if (entry.expanded)
            item->setExpanded(true);
    }
    return item;
}

void ArmDebugSelectDialog::onItemExpanded(QTreeWidgetItem *item)
{
    if (m_updating || !item || !m_panel)
        return;
    const int entryIndex = item->data(SymbolColumn, Qt::UserRole).toInt();
    if (entryIndex < 0 || entryIndex >= m_panel->m_entries.size())
        return;
    m_panel->m_entries[entryIndex].expanded = true;
    const bool old = m_updating;
    m_updating = true;
    if (!m_panel->m_entries.at(entryIndex).childrenCreated)
        m_panel->createChildren(entryIndex);
    const QVector<int> children = m_panel->m_entries.at(entryIndex).children;
    for (int child : children) {
        if (!m_items.contains(child))
            addItem(child, item);
    }
    m_updating = old;
    item->setChildIndicatorPolicy(QTreeWidgetItem::DontShowIndicatorWhenChildless);
    if (!m_filterEdit->text().trimmed().isEmpty())
        applyFilter(m_filterEdit->text());
}

void ArmDebugSelectDialog::onItemCollapsed(QTreeWidgetItem *item)
{
    if (m_updating || !item || !m_panel)
        return;
    const int entryIndex = item->data(SymbolColumn, Qt::UserRole).toInt();
    if (entryIndex >= 0 && entryIndex < m_panel->m_entries.size())
        m_panel->m_entries[entryIndex].expanded = false;
}

void ArmDebugSelectDialog::onItemChanged(QTreeWidgetItem *item, int column)
{
    if (m_updating || !item || !m_panel || column != SelectColumn)
        return;
    const int entryIndex = item->data(SymbolColumn, Qt::UserRole).toInt();
    if (entryIndex < 0 || entryIndex >= m_panel->m_entries.size())
        return;
    const ArmDebugPanel::Entry &entry = m_panel->m_entries.at(entryIndex);
    if (ArmDebugPanel::isSelectable(entry)) {
        if (item->checkState(SelectColumn) == Qt::Checked)
            m_selectedKeys.insert(entry.key);
        else
            m_selectedKeys.remove(entry.key);
        updateAncestorCheckStates(entryIndex);
        updateCountLabel();
        return;
    }
    if (!m_panel->hasExpandableChildren(entry))
        return;
    const bool select = item->checkState(SelectColumn) != Qt::Unchecked;
    QVector<QString> keys;
    collectSelectableKeys(entryIndex, true, &keys);
    const bool old = m_updating;
    m_updating = true;
    for (const QString &key : std::as_const(keys)) {
        if (select)
            m_selectedKeys.insert(key);
        else
            m_selectedKeys.remove(key);
    }
    m_updating = old;
    refreshItemCheckState(entryIndex);
    updateAncestorCheckStates(entryIndex);
    updateCountLabel();
}

void ArmDebugSelectDialog::collectSelectableKeys(int entryIndex, bool materialize,
                                                 QVector<QString> *keys, int depth)
{
    if (!m_panel || !keys || entryIndex < 0 || entryIndex >= m_panel->m_entries.size()
        || depth > 16) {
        return;
    }
    const ArmDebugPanel::Entry &entry = m_panel->m_entries.at(entryIndex);
    if (ArmDebugPanel::isSelectable(entry))
        keys->append(entry.key);
    bool childrenCreated = entry.childrenCreated;
    const bool isPointer = entry.symbol.typeInfo.kind == DebugTypeKind::Pointer;
    if (!childrenCreated && materialize && !isPointer
        && m_panel->hasExpandableChildren(entry)) {
        m_panel->createChildren(entryIndex);
        childrenCreated = m_panel->m_entries.at(entryIndex).childrenCreated;
    }
    if (!childrenCreated)
        return;
    const QVector<int> children = m_panel->m_entries.at(entryIndex).children;
    for (int child : children)
        collectSelectableKeys(child, materialize, keys, depth + 1);
}

void ArmDebugSelectDialog::countSelectable(int entryIndex, int *total, int *selected,
                                           bool *complete, int depth)
{
    if (!m_panel || entryIndex < 0 || entryIndex >= m_panel->m_entries.size() || depth > 16) {
        if (complete)
            *complete = false;
        return;
    }
    const ArmDebugPanel::Entry &entry = m_panel->m_entries.at(entryIndex);
    if (ArmDebugPanel::isSelectable(entry)) {
        ++(*total);
        if (m_selectedKeys.contains(entry.key))
            ++(*selected);
    }
    const bool isPointer = entry.symbol.typeInfo.kind == DebugTypeKind::Pointer;
    if (!entry.childrenCreated) {
        if (m_panel->hasExpandableChildren(entry) && !isPointer && complete)
            *complete = false;
        return;
    }
    const QVector<int> children = entry.children;
    for (int child : children)
        countSelectable(child, total, selected, complete, depth + 1);
}

Qt::CheckState ArmDebugSelectDialog::groupCheckState(int entryIndex)
{
    int total = 0;
    int selected = 0;
    bool complete = true;
    countSelectable(entryIndex, &total, &selected, &complete);
    if (selected <= 0)
        return Qt::Unchecked;
    if (complete && selected >= total)
        return Qt::Checked;
    return Qt::PartiallyChecked;
}

void ArmDebugSelectDialog::refreshItemCheckState(int entryIndex)
{
    if (!m_panel || entryIndex < 0 || entryIndex >= m_panel->m_entries.size())
        return;
    const ArmDebugPanel::Entry &entry = m_panel->m_entries.at(entryIndex);
    if (QTreeWidgetItem *item = m_items.value(entryIndex, nullptr)) {
        const bool old = m_updating;
        m_updating = true;
        if (ArmDebugPanel::isSelectable(entry)) {
            const Qt::CheckState state = m_selectedKeys.contains(entry.key)
                    ? Qt::Checked : Qt::Unchecked;
            if (item->checkState(SelectColumn) != state)
                item->setCheckState(SelectColumn, state);
        } else if (m_panel->hasExpandableChildren(entry)) {
            const Qt::CheckState state = groupCheckState(entryIndex);
            if (item->checkState(SelectColumn) != state)
                item->setCheckState(SelectColumn, state);
        }
        m_updating = old;
    }
    const QVector<int> children = entry.children;
    for (int child : children)
        refreshItemCheckState(child);
}

void ArmDebugSelectDialog::updateAncestorCheckStates(int entryIndex)
{
    if (!m_panel || entryIndex < 0 || entryIndex >= m_panel->m_entries.size())
        return;
    int parent = m_panel->m_entries.at(entryIndex).parent;
    while (parent >= 0 && parent < m_panel->m_entries.size()) {
        const ArmDebugPanel::Entry &entry = m_panel->m_entries.at(parent);
        if (QTreeWidgetItem *item = m_items.value(parent, nullptr)) {
            if (!ArmDebugPanel::isSelectable(entry) && m_panel->hasExpandableChildren(entry)) {
                const bool old = m_updating;
                m_updating = true;
                const Qt::CheckState state = groupCheckState(parent);
                if (item->checkState(SelectColumn) != state)
                    item->setCheckState(SelectColumn, state);
                m_updating = old;
            }
        }
        parent = entry.parent;
    }
}

void ArmDebugSelectDialog::applyFilter(const QString &text)
{
    const QString needle = text.trimmed();
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
        filterItem(m_tree->topLevelItem(i), needle, false);
}

bool ArmDebugSelectDialog::filterItem(QTreeWidgetItem *item, const QString &needle,
                                      bool ancestorMatch)
{
    if (!item)
        return false;
    const bool selfMatch = ancestorMatch || needle.isEmpty()
            || item->text(SymbolColumn).contains(needle, Qt::CaseInsensitive)
            || item->text(TypeColumn).contains(needle, Qt::CaseInsensitive);
    bool anyChild = false;
    for (int i = 0; i < item->childCount(); ++i)
        anyChild = filterItem(item->child(i), needle, selfMatch) || anyChild;
    const bool visible = selfMatch || anyChild;
    item->setHidden(!visible);
    return visible;
}
