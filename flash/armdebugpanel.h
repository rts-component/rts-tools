#ifndef ARMDEBUGPANEL_H
#define ARMDEBUGPANEL_H

#include "flash/armdebug.h"
#include "flash/dwarf.h"

#include <QColor>
#include <QHash>
#include <QPoint>
#include <QPointer>
#include <QSet>
#include <QVector>
#include <QWidget>

class ArmDebugSelectDialog;
class JLinkDeviceList;
class PlotLauncher;
class PlotServer;
class QLabel;
class QLineEdit;
class QPushButton;
class QComboBox;
class QSpinBox;
class QTableWidget;
class QTableWidgetItem;
class QThread;

// ARM Debug 页：加载 ELF/AXF 符号表，经 J-Link / DAPLink 周期读取选中变量的内存值，
// 支持字符/字符串/十进制/二进制/十六进制显示，并把数值型变量送到 rts-plot 画曲线。
// 符号表是树形结构：结构体成员、数组元素、指向结构体的指针都可以逐层展开并独立勾选。
class ArmDebugPanel : public QWidget
{
    Q_OBJECT
    friend class ArmDebugSelectDialog;

public:
    explicit ArmDebugPanel(QWidget *parent = nullptr);
    ~ArmDebugPanel() override;

    // 切换界面语言后重新设置所有界面文字
    void retranslateUi();
    // 与解包面板共用同一个曲线后端，避免多个 PlotServer 互相覆盖端点清单
    void setPlotBackend(PlotServer *server, PlotLauncher *launcher);

signals:
    void startRequested(const ArmDebugRequest &request);

private:
    struct PendingState
    {
        DebugValueFormat format = DebugValueFormat::Decimal;
        bool hasFormat = false;
        bool show = false;
        bool refresh = false;
        bool plot = false;
        QString color;
    };

    // 树形展开后的一个节点：根符号或结构体成员/数组元素/指针目标子行
    struct Entry
    {
        DebugSymbol symbol;
        QString key;         // 稳定路径 key（根符号 key + 子路径）
        QString displayName; // 短显示名（根符号名 / 成员名 / [i] / *）
        QString tooltipPath; // 完整路径，用于提示与曲线名
        int depth = 0;
        int parent = -1;
        quint32 offset = 0; // 相对父级基址的偏移（成员偏移或数组元素偏移）
        QVector<int> children;
        bool childrenCreated = false;
        bool expanded = false;
        quint32 targetAddress = 0; // 指针指向的地址（由指针值解析得到）
        bool pointerTargetValid = false;
        DebugValueFormat format = DebugValueFormat::Decimal;
        bool show = false;
        bool refresh = false;
        bool plot = false;
        QString color;
        QByteArray lastBytes;
        bool hasValue = false;
        bool valid = false;
        QString error;
    };

    void browseElf();
    void loadSymbolsFromFile(bool warnOnError);
    void openSymbolDialog();
    void buildSelectedTable();
    void collectSelectedEntries(const QVector<int> &roots, QVector<int> *out) const;
    void applySymbolSelection(const QSet<QString> &selectedKeys);
    void showTableContextMenu(const QPoint &pos);
    void removeSelectedTableRows();
    void updateCountLabel();
    void createChildren(int entryIndex);
    void initializePointerTarget(int entryIndex);
    bool applyPointerLiveValue(int entryIndex, const QByteArray &bytes);
    bool applyPendingState(int entryIndex);
    bool hasPendingBelow(const QString &key) const;
    int appendEntry(const Entry &entry);
    void clearValues();
    bool isDapLink() const;
    void updateProbeFields();
    void updateConnectionWidgets();
    void updateStatusText();
    void toggleConnection();
    void onConnected();
    void onFailed(const QString &message);
    void onFirmwareMismatch(quint32 address, const QByteArray &expected, const QByteArray &actual);
    void onFinished();
    void onValuesUpdated(const QVector<ArmDebugValue> &values);
    void onTableItemChanged(QTableWidgetItem *item);
    void onFormatChanged(int entryIndex, DebugValueFormat format);
    void onRefreshToggled(int entryIndex, bool checked);
    void onPlotToggled(int entryIndex, bool checked);
    void startPlotting();
    void updatePlotButton();
    void onSeriesColorChanged(const QString &seriesKey, const QColor &color);
    void onViewerClosed(const QString &groupKey);
    void updateRowWidgets(int entryIndex);
    void updateValueDisplay(int entryIndex);
    void updateTreeAddresses(int entryIndex);
    void updateSubtreeAddresses(int entryIndex);
    void clearDescendantValues(int entryIndex);
    bool hasRefreshingDescendant(int entryIndex) const;
    void updateFormatComboTexts();
    void updateWorkerSymbols();
    void syncPlotGroups();
    QString plotKeyFor(const Entry &entry) const;
    bool hasExpandableChildren(const Entry &entry) const;
    static bool typeHasChildren(const DebugTypeInfo &type, int depth = 0);
    static quint32 arrayElementCount(const DebugTypeInfo &type);
    static QString arrayIndexLabel(const DebugTypeInfo &type, quint32 index);
    static bool parsePointerTarget(const QByteArray &bytes, quint32 *address);
    static bool validPointerTarget(quint32 address);
    static QString formatAddress(quint32 address);
    static bool isSelectable(const Entry &entry);
    static bool canPlot(const Entry &entry);
    QString formatLabel(DebugValueFormat format) const;
    void loadConfig();
    void saveConfig() const;
    QColor colorForKey(const QString &key) const;

    QLabel *m_elfLabel = nullptr;
    QLineEdit *m_elfEdit = nullptr;
    QPushButton *m_browseButton = nullptr;
    QPushButton *m_loadButton = nullptr;
    QLabel *m_probeLabel = nullptr;
    QComboBox *m_probeCombo = nullptr;
    QComboBox *m_speedCombo = nullptr;
    QLabel *m_chipLabel = nullptr;
    QLineEdit *m_chipEdit = nullptr;
    QPushButton *m_chipRefreshButton = nullptr;
    JLinkDeviceList *m_deviceList = nullptr;
    QLabel *m_intervalLabel = nullptr;
    QSpinBox *m_intervalSpin = nullptr;
    QPushButton *m_connectButton = nullptr;
    QLabel *m_statusLabel = nullptr;
    QPushButton *m_selectButton = nullptr;
    QPushButton *m_plotButton = nullptr;
    QLabel *m_countLabel = nullptr;
    QTableWidget *m_table = nullptr;

    QThread *m_thread = nullptr;
    ArmDebugWorker *m_worker = nullptr;
    QPointer<PlotServer> m_plotServer;
    QPointer<PlotLauncher> m_plotLauncher;

    QVector<Entry> m_entries;
    QVector<int> m_rootEntries;
    QHash<QString, int> m_entryByKey;
    QHash<int, int> m_selectedRows;
    QVector<int> m_selectedEntries;
    QHash<QString, PendingState> m_pendingStates; // 配置文件里保存的选中状态
    QHash<QString, PendingState> m_restoreStates; // 本次加载 ELF 时用来恢复的合并状态
    bool m_updatingTable = false;
    bool m_loading = false;
    bool m_busy = false;
    bool m_connected = false;
    bool m_stopping = false;
    bool m_plotActive = false;
    QSet<QString> m_activePlotKeys;
    QString m_lastError;
    ArmDebugImageFingerprint m_firmwareFingerprint;
    QString m_firmwareWarning;
};

#endif // ARMDEBUGPANEL_H
