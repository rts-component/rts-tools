#include "flash/armdebug.h"
#include "elfbuilder.h"

#include <QtTest>

namespace {

Elf32 buildDebugElf()
{
    QVector<ElfBuilder::Section> sections = {
        {QStringLiteral(".data"), 1, 3, 0x20000000, QByteArray(16, '\0')},
        {QStringLiteral(".debug_info"), 1, 0, 0, QByteArray(16, '\0')},
        {QStringLiteral(".text"), 1, 6, 0x08000000, QByteArray(32, '\0')},
    };
    QVector<ElfBuilder::Symbol> symbols = {
        {QStringLiteral("g_var"), 0x20000000, 1, 1, 1, 4},
        {QStringLiteral("s_char"), 0x20000004, 1, 1, 0, 1},
        {QStringLiteral("fn"), 0x08000000, 3, 2, 1, 16},
        {QStringLiteral("debug_sym"), 0x0, 2, 1, 0, 4},
        {QStringLiteral("zero_sym"), 0x20000008, 1, 1, 0, 0},
        {QStringLiteral("notype_sym"), 0x20000009, 1, 0, 0, 2},
        {QStringLiteral("$t"), 0x08000000, 3, 0, 0, 2},
    };
    const QByteArray bytes = ElfBuilder::build(sections, symbols, {});
    Elf32 elf;
    QString error;
    if (!Elf32::parse(bytes, &elf, &error))
        qFatal("cannot parse test ELF: %s", qPrintable(error));
    return elf;
}

} // namespace

namespace {

void putU16(QByteArray &data, quint16 value)
{
    data.append(char(value & 0xFF)).append(char((value >> 8) & 0xFF));
}

void putU32(QByteArray &data, quint32 value)
{
    for (int i = 0; i < 4; ++i)
        data.append(char((value >> (8 * i)) & 0xFF));
}

void patchU32(QByteArray &data, int pos, quint32 value)
{
    for (int i = 0; i < 4; ++i)
        data[pos + i] = char((value >> (8 * i)) & 0xFF);
}

void putUleb(QByteArray &data, quint64 value)
{
    do {
        quint8 byte = quint8(value & 0x7F);
        value >>= 7;
        if (value)
            byte |= 0x80;
        data.append(char(byte));
    } while (value);
}

void putCString(QByteArray &data, const char *text)
{
    data.append(text);
    data.append('\0');
}

// 测试用：拼一段 DWARF4 .debug_info/.debug_abbrev/.debug_str
struct DwarfBuilder
{
    QByteArray abbrev;
    QByteArray body;
    QByteArray strSection;
    static constexpr int kHeaderSize = 11; // unit_length + version + abbrev_offset + addr_size

    void beginAbbrev(quint32 code, quint32 tag, bool hasChildren)
    {
        putUleb(abbrev, code);
        putUleb(abbrev, tag);
        abbrev.append(char(hasChildren ? 1 : 0));
    }
    void attr(quint32 name, quint32 form)
    {
        putUleb(abbrev, name);
        putUleb(abbrev, form);
    }
    void endAbbrev()
    {
        putUleb(abbrev, 0);
        putUleb(abbrev, 0);
    }

    void code(quint32 code) { putUleb(body, code); }
    int dieOffset() const { return kHeaderSize + body.size(); }
    void u8(quint8 value) { body.append(char(value)); }
    void u16(quint16 value) { putU16(body, value); }
    void u32(quint32 value) { putU32(body, value); }
    void str(const char *text) { putCString(body, text); }
    int refPlaceholder()
    {
        const int pos = body.size();
        putU32(body, 0);
        return pos;
    }
    void patchRef(int pos, int dieBodyPos) { patchU32(body, pos, quint32(kHeaderSize + dieBodyPos)); }
    void location(quint32 address)
    {
        putUleb(body, 5);
        u8(0x03); // DW_OP_addr
        u32(address);
    }
    QByteArray info() const
    {
        QByteArray out;
        putU32(out, quint32(body.size() + 7)); // unit_length
        putU16(out, 4);                        // DWARF version
        putU32(out, 0);                        // abbrev offset
        out.append(char(4));                   // address size
        out.append(body);
        return out;
    }
};

Elf32 buildTypedElf()
{
    DwarfBuilder d;
    // 1: compile_unit（无属性，有子节点）
    d.beginAbbrev(1, 0x11, true);
    d.endAbbrev();
    // 2: base_type(byte_size, encoding, name)
    d.beginAbbrev(2, 0x24, false);
    d.attr(0x0b, 0x0b);
    d.attr(0x3e, 0x0b);
    d.attr(0x03, 0x08);
    d.endAbbrev();
    // 3: typedef(name=string, type=ref4)
    d.beginAbbrev(3, 0x16, false);
    d.attr(0x03, 0x08);
    d.attr(0x49, 0x13);
    d.endAbbrev();
    // 4: array_type(type=ref4), has children
    d.beginAbbrev(4, 0x01, true);
    d.attr(0x49, 0x13);
    d.endAbbrev();
    // 5: subrange_type(upper_bound=data1)
    d.beginAbbrev(5, 0x21, false);
    d.attr(0x2f, 0x0b);
    d.endAbbrev();
    // 6: structure_type(byte_size, name), has children
    d.beginAbbrev(6, 0x13, true);
    d.attr(0x0b, 0x0b);
    d.attr(0x03, 0x08);
    d.endAbbrev();
    // 7: member(name, type=ref4, data_member_location=data1)
    d.beginAbbrev(7, 0x0d, false);
    d.attr(0x03, 0x08);
    d.attr(0x49, 0x13);
    d.attr(0x38, 0x0b);
    d.endAbbrev();
    // 8: volatile_type(type=ref4)
    d.beginAbbrev(8, 0x35, false);
    d.attr(0x49, 0x13);
    d.endAbbrev();
    // 9: pointer_type(type=ref4)
    d.beginAbbrev(9, 0x0f, false);
    d.attr(0x49, 0x13);
    d.endAbbrev();
    // 10: enumeration_type(byte_size, encoding, name)
    d.beginAbbrev(10, 0x04, false);
    d.attr(0x0b, 0x0b);
    d.attr(0x3e, 0x0b);
    d.attr(0x03, 0x08);
    d.endAbbrev();
    // 11: variable(name, type=ref4, location=exprloc)
    d.beginAbbrev(11, 0x34, false);
    d.attr(0x03, 0x08);
    d.attr(0x49, 0x13);
    d.attr(0x02, 0x18);
    d.endAbbrev();
    // 12: typedef(name=strp, type=ref4)
    d.beginAbbrev(12, 0x16, false);
    d.attr(0x03, 0x0e);
    d.attr(0x49, 0x13);
    d.endAbbrev();
    // 13: variable(name, type=ref4) —— 声明 DIE（无地址）
    d.beginAbbrev(13, 0x34, false);
    d.attr(0x03, 0x08);
    d.attr(0x49, 0x13);
    d.endAbbrev();
    // 14: variable(specification=ref4, location=exprloc) —— 定义 DIE 只引用声明
    d.beginAbbrev(14, 0x34, false);
    d.attr(0x47, 0x13);
    d.attr(0x02, 0x18);
    d.endAbbrev();
    putUleb(d.abbrev, 0);
    putCString(d.strSection, "uint32_t");
    putCString(d.strSection, "debug_t");

    d.code(1);
    auto base = [&d](quint8 size, quint8 encoding, const char *name) {
        const int pos = d.body.size();
        d.code(2);
        d.u8(size);
        d.u8(encoding);
        d.str(name);
        return pos;
    };
    const int signedInt = base(4, 5, "signed int");
    const int unsignedInt = base(4, 7, "unsigned int");
    const int floatType = base(4, 4, "float");
    const int charType = base(1, 6, "char");
    const int ucharType = base(1, 8, "unsigned char");

    auto typedefFromStrp = [&d](quint32 strOffset, int target) {
        const int pos = d.body.size();
        d.code(12);
        d.u32(strOffset);
        const int refPos = d.refPlaceholder();
        d.patchRef(refPos, target);
        return pos;
    };
    const int uint32Type = typedefFromStrp(0, unsignedInt);

    const int arrayType = d.body.size();
    d.code(4);
    {
        const int refPos = d.refPlaceholder();
        d.patchRef(refPos, charType);
    }
    d.code(5);
    d.u8(11); // 12 elements
    d.code(0);

    const int structType = d.body.size();
    d.code(6);
    d.u8(8);
    d.str("raw_struct");
    d.code(7);
    d.str("a");
    {
        const int refPos = d.refPlaceholder();
        d.patchRef(refPos, uint32Type);
    }
    d.u8(0);
    d.code(7);
    d.str("b");
    {
        const int refPos = d.refPlaceholder();
        d.patchRef(refPos, ucharType);
    }
    d.u8(4);
    d.code(0);

    const int debugType = typedefFromStrp(9, structType); // debug_t
    const int volatileType = d.body.size();
    d.code(8);
    {
        const int refPos = d.refPlaceholder();
        d.patchRef(refPos, debugType);
    }

    const int pointerType = d.body.size();
    d.code(9);
    {
        const int refPos = d.refPlaceholder();
        d.patchRef(refPos, uint32Type);
    }

    const int enumType = d.body.size();
    d.code(10);
    d.u8(1);
    d.u8(7);
    d.str("mode_t");

    auto variable = [&d](const char *name, int typeBodyPos, quint32 address) {
        d.code(11);
        d.str(name);
        const int refPos = d.refPlaceholder();
        d.patchRef(refPos, typeBodyPos);
        d.location(address);
    };
    variable("g_u32", uint32Type, 0x20000000);
    variable("g_arr", arrayType, 0x20000004);
    variable("g_struct", volatileType, 0x20000010);
    variable("g_float", floatType, 0x20000018);
    variable("g_signed", signedInt, 0x2000001c);
    variable("g_ptr", pointerType, 0x20000020);
    variable("g_char", charType, 0x20000024);
    variable("g_enum", enumType, 0x20000028);

    const int specDeclaration = d.body.size();
    d.code(13);
    d.str("g_spec");
    {
        const int refPos = d.refPlaceholder();
        d.patchRef(refPos, debugType);
    }
    d.code(14);
    {
        const int refPos = d.refPlaceholder();
        d.patchRef(refPos, specDeclaration);
    }
    d.location(0x2000002c);
    d.code(0); // 结束 compile_unit 子节点

    QVector<ElfBuilder::Section> sections = {
        {QStringLiteral(".data"), 1, 3, 0x20000000, QByteArray(64, '\0')},
        {QStringLiteral(".debug_abbrev"), 1, 0, 0, d.abbrev},
        {QStringLiteral(".debug_info"), 1, 0, 0, d.info()},
        {QStringLiteral(".debug_str"), 1, 0, 0, d.strSection},
    };
    QVector<ElfBuilder::Symbol> symbols = {
        {QStringLiteral("g_u32"), 0x20000000, 1, 1, 1, 4},
        {QStringLiteral("g_arr"), 0x20000004, 1, 1, 1, 12},
        {QStringLiteral("g_struct"), 0x20000010, 1, 1, 1, 8},
        {QStringLiteral("g_float"), 0x20000018, 1, 1, 1, 4},
        {QStringLiteral("g_signed"), 0x2000001c, 1, 1, 1, 4},
        {QStringLiteral("g_ptr"), 0x20000020, 1, 1, 1, 4},
        {QStringLiteral("g_char"), 0x20000024, 1, 1, 1, 1},
        {QStringLiteral("g_enum"), 0x20000028, 1, 1, 1, 1},
        {QStringLiteral("g_spec"), 0x2000002c, 1, 1, 1, 8},
    };
    const QByteArray bytes = ElfBuilder::build(sections, symbols, {});
    Elf32 elf;
    QString error;
    if (!Elf32::parse(bytes, &elf, &error))
        qFatal("cannot parse typed test ELF: %s", qPrintable(error));
    return elf;
}

} // namespace

class TestArmDebug : public QObject
{
    Q_OBJECT

private slots:
    void extractsDataSymbolsFromElf();
    void formatsValues();
    void convertsNumericValues();
    void formatNamesRoundTrip();
    void parsesDwarfTypes();
    void formatsByDwarfType();
    void extractsFirmwareFingerprint();
};

void TestArmDebug::extractsDataSymbolsFromElf()
{
    const Elf32 elf = buildDebugElf();
    const ElfSymbol *gvar = elf.findSymbol(QStringLiteral("g_var"));
    QVERIFY(gvar);
    QCOMPARE(gvar->type, ElfSymbol::kTypeObject);
    QCOMPARE(gvar->binding, quint8(1));
    QCOMPARE(gvar->size, quint32(4));

    const QVector<DebugSymbol> symbols = debugSymbolsFromElf(elf);
    QStringList names;
    for (const DebugSymbol &symbol : symbols)
        names.append(symbol.name);
    QCOMPARE(names, QStringList({QStringLiteral("g_var"), QStringLiteral("s_char"),
                                 QStringLiteral("notype_sym")}));
    QCOMPARE(symbols.at(0).address, quint32(0x20000000));
    QCOMPARE(symbols.at(0).size, quint32(4));
    QVERIFY(symbols.at(0).key() != symbols.at(1).key());
}

void TestArmDebug::formatsValues()
{
    QCOMPARE(formatDebugValue(QByteArray(1, 'A'), DebugValueFormat::Char), QStringLiteral("A"));
    QCOMPARE(formatDebugValue(QByteArray(1, '\x07'), DebugValueFormat::Char),
             QStringLiteral("\\x07"));

    const QByteArray text("Hi\x01\0zz", 6);
    QCOMPARE(formatDebugValue(text, DebugValueFormat::String), QStringLiteral("Hi\\x01"));

    QCOMPARE(formatDebugValue(QByteArray::fromHex("3412"), DebugValueFormat::Decimal),
             QStringLiteral("4660"));
    QCOMPARE(formatDebugValue(QByteArray::fromHex("78563412"), DebugValueFormat::Decimal),
             QStringLiteral("305419896"));
    QCOMPARE(formatDebugValue(QByteArray::fromHex("05"), DebugValueFormat::Binary),
             QStringLiteral("0b00000101"));
    QCOMPARE(formatDebugValue(QByteArray::fromHex("ff00"), DebugValueFormat::Binary),
             QStringLiteral("0b1111111100000000"));
    QCOMPARE(formatDebugValue(QByteArray::fromHex("abcd"), DebugValueFormat::Hex),
             QStringLiteral("0xABCD"));
    QCOMPARE(formatDebugValue(QByteArray(9, '\0'), DebugValueFormat::Decimal),
             QStringLiteral("--"));
}

void TestArmDebug::convertsNumericValues()
{
    double value = 0;
    QVERIFY(debugValueToNumber(QByteArray::fromHex("ff"), &value));
    QCOMPARE(value, 255.0);
    QVERIFY(debugValueToNumber(QByteArray::fromHex("78563412"), &value));
    QCOMPARE(value, 305419896.0);
    QVERIFY(debugValueToNumber(QByteArray::fromHex("0807060504030201"), &value));
    QCOMPARE(value, 72623859790382856.0);
    QVERIFY(!debugValueToNumber(QByteArray(), &value));
    QVERIFY(!debugValueToNumber(QByteArray(9, '\0'), &value));
}

void TestArmDebug::formatNamesRoundTrip()
{
    const QList<DebugValueFormat> formats = {
        DebugValueFormat::Char, DebugValueFormat::String, DebugValueFormat::Decimal,
        DebugValueFormat::Binary, DebugValueFormat::Hex,
    };
    for (DebugValueFormat format : formats)
        QCOMPARE(debugFormatFromString(debugFormatToString(format)), format);
    QVERIFY(!debugFormatIsNumeric(DebugValueFormat::Char));
    QVERIFY(!debugFormatIsNumeric(DebugValueFormat::String));
    QVERIFY(debugFormatIsNumeric(DebugValueFormat::Decimal));
    QVERIFY(debugFormatIsNumeric(DebugValueFormat::Binary));
    QVERIFY(debugFormatIsNumeric(DebugValueFormat::Hex));
}

void TestArmDebug::parsesDwarfTypes()
{
    const Elf32 elf = buildTypedElf();
    const DwarfTypeIndex index = parseDwarfTypes(elf);
    QVERIFY(index.byAddress.contains(0x20000000));
    QVERIFY(index.byAddress.contains(0x20000010));
    QVERIFY(index.byAddress.contains(0x2000002c));
    QCOMPARE(index.byAddress.value(0x2000002c).displayName, QStringLiteral("debug_t"));

    const QVector<DebugSymbol> symbols = debugSymbolsFromElf(elf);
    QHash<QString, DebugSymbol> byName;
    for (const DebugSymbol &symbol : symbols)
        byName.insert(symbol.name, symbol);
    QCOMPARE(byName.size(), 9);

    const DebugTypeInfo u32 = byName.value(QStringLiteral("g_u32")).typeInfo;
    QCOMPARE(u32.kind, DebugTypeKind::Scalar);
    QCOMPARE(u32.displayName, QStringLiteral("uint32_t"));
    QCOMPARE(u32.byteSize, quint32(4));
    QVERIFY(!u32.isSigned);
    QVERIFY(!u32.isFloat);
    QCOMPARE(debugDefaultFormatForType(u32, 4), DebugValueFormat::Decimal);
    QVERIFY(debugTypeIsNumeric(u32, 4));

    const DebugTypeInfo array = byName.value(QStringLiteral("g_arr")).typeInfo;
    QCOMPARE(array.kind, DebugTypeKind::Array);
    QCOMPARE(array.displayName, QStringLiteral("char[12]"));
    QCOMPARE(array.arrayCount, quint32(12));
    QCOMPARE(array.byteSize, quint32(12));
    QVERIFY(array.elementIsChar);
    QCOMPARE(array.dimensions, QVector<quint32>({12}));
    QVERIFY(array.elementType);
    QCOMPARE(array.elementType->displayName, QStringLiteral("char"));
    QCOMPARE(array.elementType->byteSize, quint32(1));
    QCOMPARE(debugDefaultFormatForType(array, 12), DebugValueFormat::String);
    QVERIFY(!debugTypeIsNumeric(array, 12));

    const DebugTypeInfo structure = byName.value(QStringLiteral("g_struct")).typeInfo;
    QCOMPARE(structure.kind, DebugTypeKind::Struct);
    QCOMPARE(structure.displayName, QStringLiteral("debug_t"));
    QCOMPARE(structure.byteSize, quint32(8));
    QCOMPARE(structure.members.size(), 2);
    QCOMPARE(structure.members.at(0).name, QStringLiteral("a"));
    QCOMPARE(structure.members.at(0).offset, quint32(0));
    QCOMPARE(structure.members.at(0).typeName, QStringLiteral("uint32_t"));
    QCOMPARE(structure.members.at(1).name, QStringLiteral("b"));
    QCOMPARE(structure.members.at(1).offset, quint32(4));
    QCOMPARE(structure.members.at(1).typeName, QStringLiteral("unsigned char"));
    QVERIFY(structure.members.at(0).typeInfo);
    QCOMPARE(structure.members.at(0).typeInfo->displayName, QStringLiteral("uint32_t"));
    QVERIFY(structure.members.at(1).typeInfo);
    QCOMPARE(structure.members.at(1).typeInfo->displayName, QStringLiteral("unsigned char"));
    QVERIFY(!debugTypeIsNumeric(structure, 8));
    QVERIFY(structure.describe().contains(QStringLiteral("+0x4")));

    const DebugTypeInfo floating = byName.value(QStringLiteral("g_float")).typeInfo;
    QVERIFY(floating.isFloat);
    const DebugTypeInfo signedInt = byName.value(QStringLiteral("g_signed")).typeInfo;
    QVERIFY(signedInt.isSigned);
    const DebugTypeInfo pointer = byName.value(QStringLiteral("g_ptr")).typeInfo;
    QCOMPARE(pointer.kind, DebugTypeKind::Pointer);
    QCOMPARE(pointer.displayName, QStringLiteral("uint32_t *"));
    QVERIFY(pointer.pointeeType);
    QCOMPARE(pointer.pointeeType->displayName, QStringLiteral("uint32_t"));
    QVERIFY(!debugTypeIsNumeric(pointer, 4));
    const DebugTypeInfo character = byName.value(QStringLiteral("g_char")).typeInfo;
    QVERIFY(character.isChar);
    QCOMPARE(debugDefaultFormatForType(character, 1), DebugValueFormat::Char);
    const DebugTypeInfo enumeration = byName.value(QStringLiteral("g_enum")).typeInfo;
    QCOMPARE(enumeration.kind, DebugTypeKind::Enum);
    QVERIFY(!enumeration.isSigned);
    QVERIFY(debugTypeIsNumeric(enumeration, 1));
}

void TestArmDebug::formatsByDwarfType()
{
    DebugTypeInfo signedType;
    signedType.kind = DebugTypeKind::Scalar;
    signedType.displayName = QStringLiteral("int");
    signedType.byteSize = 4;
    signedType.isSigned = true;
    QCOMPARE(formatDebugValue(QByteArray::fromHex("ffffffff"), DebugValueFormat::Decimal, signedType),
             QStringLiteral("-1"));
    double value = 0;
    QVERIFY(debugValueToNumber(QByteArray::fromHex("00000080"), &value, signedType));
    QCOMPARE(value, -2147483648.0);

    DebugTypeInfo floatType;
    floatType.kind = DebugTypeKind::Scalar;
    floatType.displayName = QStringLiteral("float");
    floatType.byteSize = 4;
    floatType.isFloat = true;
    QCOMPARE(formatDebugValue(QByteArray::fromHex("0000c03f"), DebugValueFormat::Decimal, floatType),
             QStringLiteral("1.5"));
    QVERIFY(debugValueToNumber(QByteArray::fromHex("0000c03f"), &value, floatType));
    QCOMPARE(value, 1.5);

    DebugTypeInfo arrayType;
    arrayType.kind = DebugTypeKind::Array;
    arrayType.displayName = QStringLiteral("char[12]");
    arrayType.byteSize = 12;
    arrayType.elementIsChar = true;
    QCOMPARE(debugDefaultFormatForType(arrayType, 12), DebugValueFormat::String);
    QVERIFY(!debugTypeIsNumeric(arrayType, 12));
    QVERIFY(!debugValueToNumber(QByteArray(12, 'A'), &value, arrayType));

    DebugTypeInfo pointerType;
    pointerType.kind = DebugTypeKind::Pointer;
    pointerType.displayName = QStringLiteral("uint32_t *");
    pointerType.byteSize = 4;
    // 有类型时十六进制按小端数值显示（指针值 0x20000138）
    QCOMPARE(formatDebugValue(QByteArray::fromHex("38010020"), DebugValueFormat::Hex, pointerType),
             QStringLiteral("0x20000138"));
    QCOMPARE(formatDebugValue(QByteArray::fromHex("05000000"), DebugValueFormat::Binary, pointerType),
             QStringLiteral("0b00000000000000000000000000000101"));
}

void TestArmDebug::extractsFirmwareFingerprint()
{
    QByteArray flash(80, '\0');
    for (int i = 0; i < flash.size(); ++i)
        flash[i] = char(i + 1);
    QVector<ElfBuilder::Section> sections = {
        {QStringLiteral(".text"), 1, 6, 0x08000000, flash},
    };
    QVector<ElfBuilder::Segment> segments = {
        {0x08000000, 0x08000000, flash, 0},
        {0x20000000, 0x08001000, QByteArray(16, '\x5A'), 0},
    };
    QByteArray bytes = ElfBuilder::build(sections, {}, segments);
    Elf32 elf;
    QString error;
    QVERIFY(Elf32::parse(bytes, &elf, &error));
    const ArmDebugImageFingerprint fingerprint = debugFirmwareFingerprint(elf);
    QCOMPARE(fingerprint.address, quint32(0x08000000));
    QCOMPARE(fingerprint.bytes, flash.left(64));

    // 只有 VMA != LMA 的段（例如 .data 初始值）时无法做原地比较，返回空指纹
    bytes = ElfBuilder::build(sections, {}, {{0x20000000, 0x08001000, flash.left(32), 0}});
    QVERIFY(Elf32::parse(bytes, &elf, &error));
    QVERIFY(debugFirmwareFingerprint(elf).bytes.isEmpty());
}

QTEST_MAIN(TestArmDebug)
#include "test_armdebug.moc"
