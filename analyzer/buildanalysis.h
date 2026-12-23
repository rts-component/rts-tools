#ifndef BUILDANALYSIS_H
#define BUILDANALYSIS_H

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

namespace BuildAnalysis {

enum class SymbolKind {
    Text,
    Data,
    Bss,
};

struct MemoryRegionConfig
{
    QString name;
    quint32 origin = 0;
    quint32 length = 0;
    QString attributes;
};

struct InputSection
{
    QString name;
    quint32 address = 0;
    quint32 size = 0;
    quint32 loadAddress = 0;
    bool hasLoadAddress = false;
    QString object;
};

struct MapSymbol
{
    QString name;
    quint32 address = 0;
    quint64 size = 0; // Keil 符号表带大小；GNU ld map 的符号行只有地址
    QString object;
};

// GNU ld map 文件里对分析有用的部分：内存配置、输入节到目标文件的映射、符号行
struct MapInfo
{
    QVector<MemoryRegionConfig> regions;
    QVector<InputSection> inputSections;
    QVector<MapSymbol> symbols;
};

struct BuildSection
{
    QString name;
    quint32 address = 0;
    quint64 size = 0;
    quint32 loadAddress = 0; // .data 等有初始值节的加载地址（通常在 FLASH）
    bool hasLoadAddress = false;
    quint32 elfType = 0;
    quint32 flags = 0;
    SymbolKind kind = SymbolKind::Text;
    QString region;
    QVector<int> symbolIndices;
};

struct BuildSymbol
{
    QString name;
    quint32 address = 0;
    quint64 size = 0;
    SymbolKind kind = SymbolKind::Text;
    QString section;
    QString file;       // 显示用的目标文件名（仅 basename）
    QString objectPath; // map 中的原始目标文件路径
    quint8 type = 0;
    quint8 binding = 0;
};

struct MemoryRegion
{
    QString name;
    quint32 origin = 0;
    quint64 length = 0;
    QString attributes;
    quint64 used = 0;
    QVector<int> sectionIndices;     // 执行地址落在本区域的节
    QVector<int> loadSectionIndices; // 初始值镜像存放在本区域的节（如 FLASH 中的 .data）
};

struct FileSummary
{
    QString file;       // 显示用的目标文件名；空表示无法归属
    QString objectPath; // 分组键，map 中的原始路径
    quint64 text = 0;
    quint64 data = 0;
    quint64 bss = 0;
    QVector<int> symbolIndices;
};

struct BuildAnalysis
{
    QVector<BuildSymbol> symbols;
    QVector<BuildSection> sections;
    QVector<MemoryRegion> regions;
    QVector<FileSummary> files;
    QStringList warnings;
};

// 解析 GNU ld map 文本。不是所有 map 都有 Memory Configuration，缺少时仍会解析输入节和符号
bool parseMap(const QByteArray &data, MapInfo *out, QString *error = nullptr);

// 解析 ELF（必需）与 map（可选，传空表示没有），生成符号、内存区域和按文件汇总
bool analyze(const QByteArray &elfData, const QByteArray &mapData, BuildAnalysis *out,
             QString *error = nullptr);

} // namespace BuildAnalysis

#endif // BUILDANALYSIS_H
