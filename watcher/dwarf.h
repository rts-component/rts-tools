#ifndef DWARF_H
#define DWARF_H

#include "watcher/elf32.h"

#include <QHash>
#include <QString>
#include <QVector>

#include <memory>

// 变量类型分类：来自 ELF 的 DWARF .debug_info（没有调试信息时为 Unknown）
enum class DebugTypeKind {
    Unknown,
    Void,
    Scalar,
    Enum,
    Pointer,
    Array,
    Struct,
    Union,
};

struct DebugTypeInfo;

struct DebugMember
{
    QString name;
    quint32 offset = 0;
    quint32 size = 0;
    QString typeName;
    std::shared_ptr<const DebugTypeInfo> typeInfo;
};

struct DebugTypeInfo
{
    DebugTypeKind kind = DebugTypeKind::Unknown;
    QString name;
    QString displayName; // 例如 uint32_t、char[12]、debug_main_t、struct foo
    quint32 byteSize = 0;
    bool isSigned = false;
    bool isFloat = false;
    bool isBool = false;
    bool isChar = false;

    QVector<quint32> dimensions; // 数组各维长度
    quint32 arrayCount = 0; // 数组元素总数（多维时为各维乘积）
    quint32 elementSize = 0;
    DebugTypeKind elementKind = DebugTypeKind::Unknown;
    bool elementIsChar = false;
    QString elementDisplay;
    std::shared_ptr<const DebugTypeInfo> elementType;
    std::shared_ptr<const DebugTypeInfo> pointeeType; // Pointer 指向的类型

    QVector<DebugMember> members;

    bool isKnown() const { return kind != DebugTypeKind::Unknown; }
    QString describe() const;
};

struct DwarfTypeIndex
{
    QHash<quint32, DebugTypeInfo> byAddress; // 带绝对地址的变量定义
    QHash<QString, DebugTypeInfo> byName;    // 仅声明/找不到地址时按名字回退
};

struct DwarfSourceRange
{
    quint32 begin = 0;
    quint32 end = 0;
    QString file;
};

struct DwarfSourceIndex
{
    QVector<DwarfSourceRange> ranges; // 代码地址范围到源文件（来自 .debug_line）
    QHash<quint32, QString> variables; // 变量地址到源文件（来自 .debug_info）
    QString fileForAddress(quint32 address) const;
};

// 解析 ELF 里的 DWARF 调试信息，建立变量地址 / 名字到类型的索引。
// 没有调试信息、版本不支持或解析失败时返回空索引（调用方退回只看符号表大小）。
DwarfTypeIndex parseDwarfTypes(const Elf32 &elf);

// 解析 ELF 里的 DWARF 调试信息，建立代码/变量地址到源文件的索引。
// 用于没有 MAP 文件时给 ELF 符号提供源文件归属；没有调试信息时返回空索引。
DwarfSourceIndex parseDwarfSources(const Elf32 &elf);

#endif // DWARF_H
