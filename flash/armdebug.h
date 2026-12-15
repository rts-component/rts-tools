#ifndef ARMDEBUG_H
#define ARMDEBUG_H

#include "flash/dwarf.h"
#include "flash/elf32.h"

#include <QByteArray>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QVector>
#include <QtGlobal>

#include <atomic>

// 在线变量监视的取值显示格式
enum class DebugValueFormat {
    Char,
    String,
    Decimal,
    Binary,
    Hex,
};

// 从 ELF 符号表里挑出的可监视数据符号
struct DebugSymbol
{
    QString name;
    quint32 address = 0;
    quint32 size = 0;
    quint8 type = 0;
    DebugTypeInfo typeInfo; // 来自 ELF 的 DWARF；没有调试信息时为空
    QByteArray initialBytes; // ELF 中该符号的初始内容（用于指针目标回退）

    QString key() const;
};

// 数据符号：有大小、位于可加载节（.data/.bss/.rodata 等），排除函数和调试节符号
QVector<DebugSymbol> debugSymbolsFromElf(const Elf32 &elf);

// 取 ELF 中原地加载段（VMA == LMA，通常是 flash 上的向量表/代码）开头的字节，
// 连接目标后与真实内存比较，用来发现加载的 ELF 与板上固件不是同一版本
struct ArmDebugImageFingerprint
{
    quint32 address = 0;
    QByteArray bytes;
};
ArmDebugImageFingerprint debugFirmwareFingerprint(const Elf32 &elf);

// 同一名字的静态变量可能有多个地址，key 用地址 + 名字区分
QString debugSymbolKey(const QString &name, quint32 address);

QString debugFormatToString(DebugValueFormat format);
DebugValueFormat debugFormatFromString(const QString &text);
// 数值格式（十进制/二进制/十六进制）才允许画曲线
bool debugFormatIsNumeric(DebugValueFormat format);
// 有 DWARF 类型时按类型判断是否数值（标量/枚举、1~8 字节）；否则退回按大小判断
bool debugTypeIsNumeric(const DebugTypeInfo &type, quint32 symbolSize);
// 根据 DWARF 类型选择默认显示格式（字符数组默认字符串、数值默认十进制、结构体/数组默认十六进制）
DebugValueFormat debugDefaultFormatForType(const DebugTypeInfo &type, quint32 symbolSize);
// 数值最多 8 字节，按小端解释；有类型时按有符号/浮点/无符号转换
bool debugValueToNumber(const QByteArray &bytes, double *value,
                        const DebugTypeInfo &type = DebugTypeInfo());
QString formatDebugValue(const QByteArray &bytes, DebugValueFormat format,
                         const DebugTypeInfo &type = DebugTypeInfo());

struct ArmDebugRequest
{
    bool dapLink = false;
    QString device;
    int speedKHz = 4000;
};

struct ArmDebugSymbolRequest
{
    QString key;
    quint32 address = 0;
    quint32 size = 0;
};

struct ArmDebugValue
{
    QString key;
    QByteArray bytes;
    QString error;
    bool valid = false;
};

// 在独立线程里启动 GDB Server、连接探针并按周期读取选中的符号内存。
// 目标保持运行（J-Link 启动时带 -nohalt，连接后主动 resume），不打断被调试程序。
class ArmDebugWorker : public QObject
{
    Q_OBJECT

public:
    explicit ArmDebugWorker(QObject *parent = nullptr);

    // 可从界面线程直接调用：只访问受互斥锁/原子保护的数据
    void cancel() { m_cancel = true; }
    void resetCancel() { m_cancel = false; }
    void setSymbols(const QVector<ArmDebugSymbolRequest> &symbols);
    void setFirmwareFingerprint(quint32 address, const QByteArray &bytes);
    void setIntervalMs(int intervalMs);

public slots:
    void run(const ArmDebugRequest &request);

signals:
    void connected();
    void failed(const QString &message);
    void firmwareMismatch(quint32 address, const QByteArray &expected, const QByteArray &actual);
    void valuesUpdated(const QVector<ArmDebugValue> &values);
    void finished();

private:
    QMutex m_mutex;
    QVector<ArmDebugSymbolRequest> m_symbols;
    quint32 m_fingerprintAddress = 0;
    QByteArray m_fingerprintBytes;
    bool m_hasFingerprint = false;
    std::atomic<int> m_intervalMs{200};
    std::atomic_bool m_cancel{false};
};

Q_DECLARE_METATYPE(ArmDebugRequest)
Q_DECLARE_METATYPE(ArmDebugSymbolRequest)
Q_DECLARE_METATYPE(ArmDebugValue)
Q_DECLARE_METATYPE(QVector<ArmDebugValue>)

#endif // ARMDEBUG_H
