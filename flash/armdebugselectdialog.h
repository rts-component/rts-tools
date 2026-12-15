#ifndef ARMDEBUGSELECTDIALOG_H
#define ARMDEBUGSELECTDIALOG_H

#include "common/dialog.h"

#include <QHash>
#include <QSet>
#include <QString>
#include <QVector>

class ArmDebugPanel;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

// ARM Debug 符号选择弹窗：显示 ELF 的完整树形符号表（结构体/数组/指针可逐层展开），
// 勾选要监视的成员后由主界面只显示已选符号及其实时值
class ArmDebugSelectDialog : public IndependentDialog
{
    Q_OBJECT

public:
    explicit ArmDebugSelectDialog(ArmDebugPanel *panel, QWidget *parent = nullptr);

    const QSet<QString> &selectedKeys() const { return m_selectedKeys; }
    void retranslateUi();

protected:
    void changeEvent(QEvent *event) override;

private:
    void buildTree();
    QTreeWidgetItem *addItem(int entryIndex, QTreeWidgetItem *parent);
    void onItemExpanded(QTreeWidgetItem *item);
    void onItemCollapsed(QTreeWidgetItem *item);
    void onItemChanged(QTreeWidgetItem *item, int column);
    void applyFilter(const QString &text);
    bool filterItem(QTreeWidgetItem *item, const QString &needle, bool ancestorMatch);
    void updateCountLabel();
    void clearSelection();
    void collectSelectableKeys(int entryIndex, bool materialize, QVector<QString> *keys,
                               int depth = 0);
    void countSelectable(int entryIndex, int *total, int *selected, bool *complete, int depth = 0);
    Qt::CheckState groupCheckState(int entryIndex);
    void refreshItemCheckState(int entryIndex);
    void updateAncestorCheckStates(int entryIndex);

    ArmDebugPanel *m_panel = nullptr;
    QLineEdit *m_filterEdit = nullptr;
    QLabel *m_hintLabel = nullptr;
    QLabel *m_countLabel = nullptr;
    QPushButton *m_clearButton = nullptr;
    QTreeWidget *m_tree = nullptr;
    QHash<int, QTreeWidgetItem *> m_items;
    QSet<QString> m_selectedKeys;
    bool m_updating = false;
};

#endif // ARMDEBUGSELECTDIALOG_H
