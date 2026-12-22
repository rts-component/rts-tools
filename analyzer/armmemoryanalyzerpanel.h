#ifndef ARMMEMORYANALYZERPANEL_H
#define ARMMEMORYANALYZERPANEL_H

#include "analyzer/buildanalysis.h"

#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QTreeWidget;
class QTreeWidgetItem;

// ARM Memory Analyzer：加载 ELF + MAP，列出内存布局（区域/节/符号）和按目标文件汇总的
// text/data/bss，可点击表头排序
class ArmMemoryAnalyzerPanel : public QWidget
{
    Q_OBJECT

public:
    explicit ArmMemoryAnalyzerPanel(QWidget *parent = nullptr);

    // 切换界面语言后重新设置所有界面文字
    void retranslateUi();

private:
    void browseElf();
    void browseMap();
    bool loadFiles(bool warnOnError);
    void rebuildTrees();
    void rebuildLayoutTree();
    void rebuildFileTree();
    void updateStatusText();
    void loadConfig();
    void saveConfig() const;
    void onLayoutItemChanged(QTreeWidgetItem *item, int column);

    QLabel *m_elfLabel = nullptr;
    QLineEdit *m_elfEdit = nullptr;
    QPushButton *m_elfBrowseButton = nullptr;
    QLabel *m_mapLabel = nullptr;
    QLineEdit *m_mapEdit = nullptr;
    QPushButton *m_mapBrowseButton = nullptr;
    QPushButton *m_analyzeButton = nullptr;
    QLabel *m_viewLabel = nullptr;
    QComboBox *m_modeCombo = nullptr;
    QLabel *m_statusLabel = nullptr;
    QStackedWidget *m_stack = nullptr;
    QTreeWidget *m_layoutTree = nullptr;
    QTreeWidget *m_fileTree = nullptr;

    BuildAnalysis::BuildAnalysis m_analysis;
    bool m_hasAnalysis = false;
    bool m_loading = false;
    bool m_updatingTree = false;
    QString m_summaryText;
};

#endif // ARMMEMORYANALYZERPANEL_H
