#include "watcher/dwarf.h"

#include <QSet>
#include <QStringList>
#include <QtGlobal>

#include <algorithm>
#include <utility>

namespace {

// DWARF tags / attributes / forms 中实际会用到的那部分常量
constexpr quint32 DW_TAG_array_type = 0x01;
constexpr quint32 DW_TAG_class_type = 0x02;
constexpr quint32 DW_TAG_enumeration_type = 0x04;
constexpr quint32 DW_TAG_member = 0x0d;
constexpr quint32 DW_TAG_pointer_type = 0x0f;
constexpr quint32 DW_TAG_reference_type = 0x10;
constexpr quint32 DW_TAG_compile_unit = 0x11;
constexpr quint32 DW_TAG_structure_type = 0x13;
constexpr quint32 DW_TAG_subroutine_type = 0x15;
constexpr quint32 DW_TAG_typedef = 0x16;
constexpr quint32 DW_TAG_union_type = 0x17;
constexpr quint32 DW_TAG_subrange_type = 0x21;
constexpr quint32 DW_TAG_base_type = 0x24;
constexpr quint32 DW_TAG_const_type = 0x26;
constexpr quint32 DW_TAG_variable = 0x34;
constexpr quint32 DW_TAG_volatile_type = 0x35;
constexpr quint32 DW_TAG_restrict_type = 0x37;
constexpr quint32 DW_TAG_unspecified_type = 0x3b;
constexpr quint32 DW_TAG_rvalue_reference_type = 0x42;
constexpr quint32 DW_TAG_atomic_type = 0x47;

constexpr quint32 DW_AT_location = 0x02;
constexpr quint32 DW_AT_name = 0x03;
constexpr quint32 DW_AT_byte_size = 0x0b;
constexpr quint32 DW_AT_stmt_list = 0x10;
constexpr quint32 DW_AT_upper_bound = 0x2f;
constexpr quint32 DW_AT_count = 0x37;
constexpr quint32 DW_AT_data_member_location = 0x38;
constexpr quint32 DW_AT_decl_file = 0x3a;
constexpr quint32 DW_AT_declaration = 0x3c;
constexpr quint32 DW_AT_encoding = 0x3e;
constexpr quint32 DW_AT_specification = 0x47;
constexpr quint32 DW_AT_type = 0x49;

constexpr quint32 DW_ATE_boolean = 0x02;
constexpr quint32 DW_ATE_float = 0x04;
constexpr quint32 DW_ATE_signed = 0x05;
constexpr quint32 DW_ATE_signed_char = 0x06;
constexpr quint32 DW_ATE_unsigned = 0x07;

constexpr quint32 DW_FORM_addr = 0x01;
constexpr quint32 DW_FORM_block2 = 0x03;
constexpr quint32 DW_FORM_block4 = 0x04;
constexpr quint32 DW_FORM_data2 = 0x05;
constexpr quint32 DW_FORM_data4 = 0x06;
constexpr quint32 DW_FORM_data8 = 0x07;
constexpr quint32 DW_FORM_string = 0x08;
constexpr quint32 DW_FORM_block = 0x09;
constexpr quint32 DW_FORM_block1 = 0x0a;
constexpr quint32 DW_FORM_data1 = 0x0b;
constexpr quint32 DW_FORM_flag = 0x0c;
constexpr quint32 DW_FORM_sdata = 0x0d;
constexpr quint32 DW_FORM_strp = 0x0e;
constexpr quint32 DW_FORM_udata = 0x0f;
constexpr quint32 DW_FORM_ref_addr = 0x10;
constexpr quint32 DW_FORM_ref1 = 0x11;
constexpr quint32 DW_FORM_ref2 = 0x12;
constexpr quint32 DW_FORM_ref4 = 0x13;
constexpr quint32 DW_FORM_ref8 = 0x14;
constexpr quint32 DW_FORM_ref_udata = 0x15;
constexpr quint32 DW_FORM_indirect = 0x16;
constexpr quint32 DW_FORM_sec_offset = 0x17;
constexpr quint32 DW_FORM_exprloc = 0x18;
constexpr quint32 DW_FORM_flag_present = 0x19;
constexpr quint32 DW_FORM_ref_sup4 = 0x1c;
constexpr quint32 DW_FORM_strp_sup = 0x1d;
constexpr quint32 DW_FORM_data16 = 0x1e;
constexpr quint32 DW_FORM_line_strp = 0x1f;
constexpr quint32 DW_FORM_ref_sig8 = 0x20;
constexpr quint32 DW_FORM_implicit_const = 0x21;

constexpr int kMaxTypeDepth = 24;

class Reader
{
public:
    explicit Reader(const QByteArray &data, quint64 limit = ~quint64(0))
        : m_data(data)
        , m_limit(qMin<quint64>(limit, quint64(data.size())))
    {
    }

    bool seek(quint64 pos)
    {
        if (pos > m_limit) {
            m_ok = false;
            return false;
        }
        m_pos = pos;
        return true;
    }
    quint64 pos() const { return m_pos; }
    bool atEnd() const { return m_pos >= m_limit; }
    bool ok() const { return m_ok; }
    void fail() { m_ok = false; }

    quint8 u8()
    {
        if (!ensure(1))
            return 0;
        return quint8(m_data.at(qsizetype(m_pos++)));
    }
    quint16 u16()
    {
        if (!ensure(2))
            return 0;
        quint16 value = quint16(quint8(m_data.at(qsizetype(m_pos))))
                | (quint16(quint8(m_data.at(qsizetype(m_pos + 1)))) << 8);
        m_pos += 2;
        return value;
    }
    quint32 u32()
    {
        if (!ensure(4))
            return 0;
        quint32 value = 0;
        for (int i = 0; i < 4; ++i)
            value |= quint32(quint8(m_data.at(qsizetype(m_pos + i)))) << (8 * i);
        m_pos += 4;
        return value;
    }
    quint64 u64()
    {
        if (!ensure(8))
            return 0;
        quint64 value = 0;
        for (int i = 0; i < 8; ++i)
            value |= quint64(quint8(m_data.at(qsizetype(m_pos + i)))) << (8 * i);
        m_pos += 8;
        return value;
    }
    quint64 addr(quint8 size)
    {
        if (size == 8)
            return u64();
        if (size == 4)
            return u32();
        if (size == 2)
            return u16();
        fail();
        return 0;
    }
    quint64 uleb()
    {
        quint64 result = 0;
        int shift = 0;
        for (int i = 0; i < 10; ++i) {
            if (!ensure(1))
                return 0;
            const quint8 byte = quint8(m_data.at(qsizetype(m_pos++)));
            if (shift < 64)
                result |= quint64(byte & 0x7f) << shift;
            if (!(byte & 0x80))
                return result;
            shift += 7;
        }
        fail();
        return 0;
    }
    qint64 sleb()
    {
        quint64 result = 0;
        int shift = 0;
        quint8 byte = 0;
        for (int i = 0; i < 10; ++i) {
            if (!ensure(1))
                return 0;
            byte = quint8(m_data.at(qsizetype(m_pos++)));
            if (shift < 64)
                result |= quint64(byte & 0x7f) << shift;
            shift += 7;
            if (!(byte & 0x80))
                break;
            if (i == 9)
                fail();
        }
        if (!m_ok)
            return 0;
        if (shift < 64 && (byte & 0x40))
            result |= (~0ULL << shift);
        return qint64(result);
    }
    QByteArray cstring()
    {
        QByteArray out;
        while (m_pos < m_limit) {
            const char ch = m_data.at(qsizetype(m_pos++));
            if (!ch)
                return out;
            out.append(ch);
        }
        fail();
        return {};
    }
    QByteArray bytes(quint64 length)
    {
        if (length > m_limit - m_pos) {
            fail();
            return {};
        }
        QByteArray out(m_data.constData() + qsizetype(m_pos), int(length));
        m_pos += length;
        return out;
    }
    bool skip(quint64 length)
    {
        if (!ensure(length))
            return false;
        m_pos += length;
        return true;
    }

private:
    bool ensure(quint64 n)
    {
        if (!m_ok || n > m_limit - m_pos) {
            m_ok = false;
            return false;
        }
        return true;
    }

    const QByteArray &m_data;
    quint64 m_limit = 0;
    quint64 m_pos = 0;
    bool m_ok = true;
};

QByteArray sectionData(const Elf32 &elf, const QString &name)
{
    const ElfSection *section = elf.findSection(name);
    if (!section || section->type == ElfSection::kTypeNoBits)
        return {};
    if (quint64(section->offset) + section->size > quint64(elf.data.size()))
        return {};
    return elf.data.mid(qsizetype(section->offset), qsizetype(section->size));
}

QString stringAt(const QByteArray &section, quint64 offset)
{
    if (offset >= quint64(section.size()))
        return {};
    QByteArray text;
    for (quint64 pos = offset; pos < quint64(section.size()); ++pos) {
        const char ch = section.at(qsizetype(pos));
        if (!ch)
            break;
        text.append(ch);
    }
    return QString::fromUtf8(text);
}

struct AbbrevAttr
{
    quint32 name = 0;
    quint32 form = 0;
    qint64 implicitConst = 0;
};

struct Abbrev
{
    quint32 tag = 0;
    bool hasChildren = false;
    QVector<AbbrevAttr> attrs;
};

bool parseAbbrevTable(const QByteArray &abbrevData, quint32 offset, QHash<quint32, Abbrev> *out)
{
    Reader r(abbrevData);
    if (!r.seek(offset))
        return false;
    while (r.ok() && !r.atEnd()) {
        const quint32 code = quint32(r.uleb());
        if (!r.ok())
            return false;
        if (code == 0)
            break;
        Abbrev abbrev;
        abbrev.tag = quint32(r.uleb());
        abbrev.hasChildren = r.u8() != 0;
        if (!r.ok())
            return false;
        while (r.ok()) {
            const quint32 name = quint32(r.uleb());
            const quint32 form = quint32(r.uleb());
            if (!r.ok())
                return false;
            if (name == 0 && form == 0)
                break;
            AbbrevAttr attr;
            attr.name = name;
            attr.form = form;
            if (form == DW_FORM_implicit_const)
                attr.implicitConst = r.sleb();
            abbrev.attrs.append(attr);
        }
        if (!r.ok())
            return false;
        out->insert(code, abbrev);
    }
    return r.ok();
}

struct Die
{
    quint32 offset = 0;
    quint32 tag = 0;
    int cuIndex = 0;
    int parent = -1;
    bool hasChildren = false;
    QVector<int> children;

    bool hasName = false;
    QString name;

    bool hasType = false;
    quint32 typeOffset = 0;

    bool hasSpecification = false;
    quint32 specificationOffset = 0;

    bool hasByteSize = false;
    quint32 byteSize = 0;

    bool hasEncoding = false;
    quint32 encoding = 0;

    bool hasUpperBound = false;
    quint64 upperBound = 0;

    bool hasCount = false;
    quint64 count = 0;

    bool hasLocation = false;
    QByteArray location;

    bool hasMemberLocation = false;
    quint32 memberLocation = 0;

    bool hasDeclFile = false;
    quint32 declFile = 0;

    bool hasStmtList = false;
    quint32 stmtList = 0;

    bool declaration = false;
};

struct CuInfo
{
    quint32 start = 0;
    quint32 end = 0;
    quint16 version = 4;
    quint8 addrSize = 4;
    bool hasStmtList = false;
    quint32 stmtList = 0;
};

struct FormValue
{
    enum class Kind { None, Unsigned, Signed, String, Block, Ref };
    Kind kind = Kind::None;
    quint64 u = 0;
    qint64 s = 0;
    QString str;
    QByteArray block;
};

bool readForm(Reader &r, quint32 form, quint8 addrSize, quint16 version, quint32 cuStart,
              const QByteArray &strData, const QByteArray &lineStrData, qint64 implicitConst,
              int depth, FormValue *out)
{
    if (depth > 4)
        return false;
    if (form == DW_FORM_indirect) {
        const quint32 inner = quint32(r.uleb());
        if (!r.ok())
            return false;
        return readForm(r, inner, addrSize, version, cuStart, strData, lineStrData,
                        implicitConst, depth + 1, out);
    }

    switch (form) {
    case DW_FORM_addr:
        out->kind = FormValue::Kind::Unsigned;
        out->u = r.addr(addrSize);
        return r.ok();
    case DW_FORM_data1:
        out->kind = FormValue::Kind::Unsigned;
        out->u = r.u8();
        return r.ok();
    case DW_FORM_data2:
        out->kind = FormValue::Kind::Unsigned;
        out->u = r.u16();
        return r.ok();
    case DW_FORM_data4:
        out->kind = FormValue::Kind::Unsigned;
        out->u = r.u32();
        return r.ok();
    case DW_FORM_data8:
        out->kind = FormValue::Kind::Unsigned;
        out->u = r.u64();
        return r.ok();
    case DW_FORM_udata:
        out->kind = FormValue::Kind::Unsigned;
        out->u = r.uleb();
        return r.ok();
    case DW_FORM_sdata:
        out->kind = FormValue::Kind::Signed;
        out->s = r.sleb();
        out->u = quint64(out->s);
        return r.ok();
    case DW_FORM_flag:
        out->kind = FormValue::Kind::Unsigned;
        out->u = r.u8();
        return r.ok();
    case DW_FORM_flag_present:
        out->kind = FormValue::Kind::Unsigned;
        out->u = 1;
        return true;
    case DW_FORM_string:
        out->kind = FormValue::Kind::String;
        out->str = QString::fromUtf8(r.cstring());
        return r.ok();
    case DW_FORM_strp: {
        const quint32 offset = r.u32();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::String;
        out->str = stringAt(strData, offset);
        return true;
    }
    case DW_FORM_line_strp: {
        const quint32 offset = r.u32();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::String;
        out->str = stringAt(lineStrData, offset);
        return true;
    }
    case DW_FORM_ref1: {
        const quint8 value = r.u8();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Ref;
        out->u = cuStart + value;
        return true;
    }
    case DW_FORM_ref2: {
        const quint16 value = r.u16();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Ref;
        out->u = cuStart + value;
        return true;
    }
    case DW_FORM_ref4: {
        const quint32 value = r.u32();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Ref;
        out->u = cuStart + value;
        return true;
    }
    case DW_FORM_ref8: {
        const quint64 value = r.u64();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Ref;
        out->u = cuStart + value;
        return true;
    }
    case DW_FORM_ref_udata: {
        const quint64 value = r.uleb();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Ref;
        out->u = cuStart + value;
        return true;
    }
    case DW_FORM_ref_addr: {
        const quint64 value = version == 2 ? r.addr(addrSize) : r.u32();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Ref;
        out->u = value;
        return true;
    }
    case DW_FORM_sec_offset:
        out->kind = FormValue::Kind::Unsigned;
        out->u = r.u32();
        return r.ok();
    case DW_FORM_block1: {
        const quint64 length = r.u8();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Block;
        out->block = r.bytes(length);
        return r.ok();
    }
    case DW_FORM_block2: {
        const quint64 length = r.u16();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Block;
        out->block = r.bytes(length);
        return r.ok();
    }
    case DW_FORM_block4: {
        const quint64 length = r.u32();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Block;
        out->block = r.bytes(length);
        return r.ok();
    }
    case DW_FORM_block:
    case DW_FORM_exprloc: {
        const quint64 length = r.uleb();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Block;
        out->block = r.bytes(length);
        return r.ok();
    }
    case DW_FORM_implicit_const:
        out->kind = FormValue::Kind::Signed;
        out->s = implicitConst;
        out->u = quint64(implicitConst);
        return true;
    case DW_FORM_ref_sup4:
    case DW_FORM_strp_sup:
        return r.skip(4);
    case DW_FORM_ref_sig8:
        return r.skip(8);
    case DW_FORM_data16:
        return r.skip(16);
    default:
        // DWARF5 的 strx/addrx 等需要额外 section，整体忽略该 CU
        return false;
    }
}

void applyAttribute(Die *die, quint32 name, const FormValue &value)
{
    auto asUnsigned = [&value](quint64 *out) {
        if (value.kind == FormValue::Kind::Unsigned) {
            *out = value.u;
            return true;
        }
        if (value.kind == FormValue::Kind::Signed && value.s >= 0) {
            *out = quint64(value.s);
            return true;
        }
        return false;
    };

    switch (name) {
    case DW_AT_name:
        if (value.kind == FormValue::Kind::String) {
            die->hasName = true;
            die->name = value.str;
        }
        break;
    case DW_AT_type:
        if (value.kind == FormValue::Kind::Ref || value.kind == FormValue::Kind::Unsigned) {
            die->hasType = true;
            die->typeOffset = quint32(value.u);
        }
        break;
    case DW_AT_specification:
        // 定义 DIE 常只带 DW_AT_specification 指向声明 DIE，需要从声明处继承名称和类型
        if (value.kind == FormValue::Kind::Ref || value.kind == FormValue::Kind::Unsigned) {
            die->hasSpecification = true;
            die->specificationOffset = quint32(value.u);
        }
        break;
    case DW_AT_byte_size: {
        quint64 size = 0;
        if (asUnsigned(&size)) {
            die->hasByteSize = true;
            die->byteSize = quint32(size);
        }
        break;
    }
    case DW_AT_encoding: {
        quint64 encoding = 0;
        if (asUnsigned(&encoding)) {
            die->hasEncoding = true;
            die->encoding = quint32(encoding);
        }
        break;
    }
    case DW_AT_upper_bound: {
        quint64 bound = 0;
        if (asUnsigned(&bound)) {
            die->hasUpperBound = true;
            die->upperBound = bound;
        }
        break;
    }
    case DW_AT_count: {
        quint64 count = 0;
        if (asUnsigned(&count)) {
            die->hasCount = true;
            die->count = count;
        }
        break;
    }
    case DW_AT_location:
        if (value.kind == FormValue::Kind::Block) {
            die->hasLocation = true;
            die->location = value.block;
        }
        break;
    case DW_AT_data_member_location:
        if (value.kind == FormValue::Kind::Block) {
            if (!value.block.isEmpty() && quint8(value.block.at(0)) == 0x23) { // DW_OP_plus_uconst
                Reader expr(QByteArray(value.block.constData() + 1, value.block.size() - 1));
                const quint32 offset = quint32(expr.uleb());
                if (expr.ok()) {
                    die->hasMemberLocation = true;
                    die->memberLocation = offset;
                }
            }
        } else {
            quint64 offset = 0;
            if (asUnsigned(&offset)) {
                die->hasMemberLocation = true;
                die->memberLocation = quint32(offset);
            }
        }
        break;
    case DW_AT_decl_file: {
        quint64 file = 0;
        if (asUnsigned(&file)) {
            die->hasDeclFile = true;
            die->declFile = quint32(file);
        }
        break;
    }
    case DW_AT_stmt_list: {
        quint64 offset = 0;
        if (asUnsigned(&offset)) {
            die->hasStmtList = true;
            die->stmtList = quint32(offset);
        }
        break;
    }
    case DW_AT_declaration:
        die->declaration = value.kind == FormValue::Kind::Unsigned && value.u != 0;
        break;
    default:
        break;
    }
}

bool locationAddress(const QByteArray &block, quint8 addrSize, quint64 *address)
{
    if (block.isEmpty() || quint8(block.at(0)) != 0x03) // DW_OP_addr
        return false;
    if (block.size() < 1 + int(addrSize))
        return false;
    quint64 value = 0;
    for (int i = 0; i < addrSize; ++i)
        value |= quint64(quint8(block.at(1 + i))) << (8 * i);
    if (block.size() > 1 + int(addrSize)) {
        Reader expr(QByteArray(block.constData() + 1 + addrSize,
                               block.size() - 1 - int(addrSize)));
        while (!expr.atEnd()) {
            // 处理紧跟 DW_OP_addr 的 DW_OP_plus_uconst（如数组切片/结构体成员定位）；
            // 后续复杂表达式（DW_OP_piece 等）仍保留基地址用于归属
            const quint8 opcode = expr.u8();
            if (!expr.ok() || opcode != 0x23)
                break;
            const quint64 offset = expr.uleb();
            if (!expr.ok())
                return false;
            value += offset;
        }
    }
    *address = value;
    return true;
}

class TypeResolver
{
public:
    TypeResolver(const QVector<Die> &dies, const QHash<quint32, int> &byOffset,
                 const QVector<CuInfo> &cus)
        : m_dies(dies)
        , m_byOffset(byOffset)
        , m_cus(cus)
    {
    }

    DebugTypeInfo resolveTypeAttrOf(const Die &die) { return resolveTypeAttr(die, 0); }

    DebugTypeInfo resolveTypeOffset(quint32 offset)
    {
        const int index = m_byOffset.value(offset, -1);
        if (index < 0)
            return {};
        return resolveDie(index, 1);
    }

private:
    DebugTypeInfo resolveTypeAttr(const Die &die, int depth)
    {
        if (!die.hasType)
            return {};
        const int index = m_byOffset.value(die.typeOffset, -1);
        if (index < 0)
            return {};
        return resolveDie(index, depth + 1);
    }

    QString dieQualifiedName(int index) const
    {
        if (index < 0 || index >= m_dies.size())
            return {};
        const Die &die = m_dies.at(index);
        if (die.name.isEmpty())
            return {};
        if (die.tag == DW_TAG_structure_type)
            return QStringLiteral("struct ") + die.name;
        if (die.tag == DW_TAG_union_type)
            return QStringLiteral("union ") + die.name;
        if (die.tag == DW_TAG_enumeration_type)
            return QStringLiteral("enum ") + die.name;
        return die.name;
    }

    DebugTypeInfo resolveDie(int index, int depth)
    {
        if (index < 0 || index >= m_dies.size() || depth > kMaxTypeDepth)
            return {};
        if (m_cache.contains(index))
            return m_cache.value(index);
        if (m_active.contains(index))
            return {};

        m_active.insert(index);
        const Die &die = m_dies.at(index);
        DebugTypeInfo info;

        switch (die.tag) {
        case DW_TAG_base_type: {
            info.byteSize = die.hasByteSize ? die.byteSize : 0;
            info.name = die.name;
            info.displayName = die.name;
            if (die.name == QLatin1String("void")) {
                info.kind = DebugTypeKind::Void;
                info.byteSize = 0;
                info.displayName = QStringLiteral("void");
                break;
            }
            info.kind = DebugTypeKind::Scalar;
            const quint32 encoding = die.hasEncoding ? die.encoding : DW_ATE_unsigned;
            info.isSigned = encoding == DW_ATE_signed || encoding == DW_ATE_signed_char;
            info.isFloat = encoding == DW_ATE_float;
            info.isBool = encoding == DW_ATE_boolean;
            // 只把真正的 char 当字符；signed/unsigned char（常被 typedef 成 intN_t/uintN_t）按数值处理
            info.isChar = die.name == QLatin1String("char");
            if (info.displayName.isEmpty())
                info.displayName = info.isFloat ? QStringLiteral("float")
                                                : (info.isSigned ? QStringLiteral("signed int")
                                                                 : QStringLiteral("unsigned int"));
            break;
        }
        case DW_TAG_typedef: {
            DebugTypeInfo base = resolveTypeAttr(die, depth);
            if (base.kind == DebugTypeKind::Unknown)
                break;
            if (!die.name.isEmpty()) {
                base.name = die.name;
                base.displayName = die.name;
            }
            info = base;
            break;
        }
        case DW_TAG_const_type:
        case DW_TAG_volatile_type:
        case DW_TAG_restrict_type:
        case DW_TAG_atomic_type:
            info = resolveTypeAttr(die, depth);
            break;
        case DW_TAG_pointer_type:
        case DW_TAG_reference_type:
        case DW_TAG_rvalue_reference_type: {
            DebugTypeInfo base = resolveTypeAttr(die, depth);
            QString baseName = base.displayName;
            if (baseName.isEmpty() && die.hasType)
                baseName = dieQualifiedName(m_byOffset.value(die.typeOffset, -1));
            if (baseName.isEmpty())
                baseName = QStringLiteral("void");
            info.kind = DebugTypeKind::Pointer;
            info.byteSize = die.cuIndex < m_cus.size() ? m_cus.at(die.cuIndex).addrSize : 4;
            info.displayName = baseName + QStringLiteral(" *");
            info.name = info.displayName;
            if (base.kind != DebugTypeKind::Unknown)
                info.pointeeType = std::make_shared<DebugTypeInfo>(base);
            break;
        }
        case DW_TAG_array_type: {
            const DebugTypeInfo element = resolveTypeAttr(die, depth);
            QVector<quint64> dimensions;
            quint64 total = 1;
            bool known = true;
            for (int childIndex : die.children) {
                if (childIndex < 0 || childIndex >= m_dies.size())
                    continue;
                const Die &child = m_dies.at(childIndex);
                if (child.tag != DW_TAG_subrange_type)
                    continue;
                quint64 count = 0;
                if (child.hasCount)
                    count = child.count;
                else if (child.hasUpperBound)
                    count = child.upperBound + 1;
                dimensions.append(count);
                if (count == 0) {
                    known = false;
                } else if (total > ~quint64(0) / count) {
                    known = false;
                    total = 0;
                } else {
                    total *= count;
                }
            }
            if (dimensions.isEmpty())
                dimensions.append(0);

            info.kind = DebugTypeKind::Array;
            info.elementKind = element.kind;
            info.elementSize = element.byteSize;
            info.elementIsChar = (element.kind == DebugTypeKind::Scalar && element.isChar)
                    || (element.kind == DebugTypeKind::Array && element.elementIsChar);
            info.elementDisplay = element.displayName;
            if (element.kind != DebugTypeKind::Unknown)
                info.elementType = std::make_shared<DebugTypeInfo>(element);
            for (quint64 count : std::as_const(dimensions))
                info.dimensions.append(count > ~quint32(0) ? 0u : quint32(count));
            info.arrayCount = known ? quint32(total) : 0;
            if (known && element.byteSize > 0 && total <= ~quint32(0) / element.byteSize)
                info.byteSize = quint32(total * element.byteSize);

            QString display = element.displayName.isEmpty() ? QStringLiteral("void")
                                                             : element.displayName;
            for (quint64 count : std::as_const(dimensions)) {
                display += QLatin1Char('[');
                if (count > 0)
                    display += QString::number(count);
                display += QLatin1Char(']');
            }
            info.displayName = display;
            info.name = display;
            break;
        }
        case DW_TAG_structure_type:
        case DW_TAG_class_type:
        case DW_TAG_union_type: {
            info.kind = die.tag == DW_TAG_union_type ? DebugTypeKind::Union
                                                      : DebugTypeKind::Struct;
            info.name = die.name;
            info.byteSize = die.hasByteSize ? die.byteSize : 0;
            const QString keyword = info.kind == DebugTypeKind::Union
                    ? QStringLiteral("union") : QStringLiteral("struct");
            info.displayName = die.name.isEmpty() ? keyword : keyword + QLatin1Char(' ') + die.name;
            quint32 computedEnd = 0;
            for (int childIndex : die.children) {
                if (childIndex < 0 || childIndex >= m_dies.size())
                    continue;
                const Die &child = m_dies.at(childIndex);
                if (child.tag != DW_TAG_member)
                    continue;
                const DebugTypeInfo memberType = resolveTypeAttr(child, depth);
                DebugMember member;
                member.name = child.hasName && !child.name.isEmpty()
                        ? child.name : QStringLiteral("(anonymous)");
                member.typeName = memberType.displayName;
                member.size = memberType.byteSize;
                member.offset = child.hasMemberLocation ? child.memberLocation : 0;
                if (memberType.kind != DebugTypeKind::Unknown)
                    member.typeInfo = std::make_shared<DebugTypeInfo>(memberType);
                computedEnd = qMax(computedEnd, member.offset + member.size);
                info.members.append(member);
            }
            if (!die.hasByteSize)
                info.byteSize = computedEnd;
            break;
        }
        case DW_TAG_enumeration_type: {
            info.kind = DebugTypeKind::Enum;
            info.name = die.name;
            info.displayName = die.name.isEmpty() ? QStringLiteral("enum")
                                                   : QStringLiteral("enum ") + die.name;
            info.byteSize = die.hasByteSize ? die.byteSize : 0;
            if (die.hasEncoding) {
                info.isSigned = die.encoding == DW_ATE_signed
                        || die.encoding == DW_ATE_signed_char;
            } else if (die.hasType) {
                const DebugTypeInfo base = resolveTypeAttr(die, depth);
                if (info.byteSize == 0)
                    info.byteSize = base.byteSize;
                info.isSigned = base.isSigned;
            }
            break;
        }
        case DW_TAG_subroutine_type:
            info.kind = DebugTypeKind::Pointer;
            info.byteSize = die.cuIndex < m_cus.size() ? m_cus.at(die.cuIndex).addrSize : 4;
            info.displayName = QStringLiteral("function *");
            info.name = info.displayName;
            break;
        case DW_TAG_unspecified_type:
            info.kind = DebugTypeKind::Void;
            info.name = die.name;
            info.displayName = die.name.isEmpty() ? QStringLiteral("void") : die.name;
            break;
        default:
            if (die.hasType)
                info = resolveTypeAttr(die, depth);
            break;
        }

        m_active.remove(index);
        m_cache.insert(index, info);
        return info;
    }

    const QVector<Die> &m_dies;
    const QHash<quint32, int> &m_byOffset;
    const QVector<CuInfo> &m_cus;
    QHash<int, DebugTypeInfo> m_cache;
    QSet<int> m_active;
};

struct ParsedDwarf
{
    QVector<Die> dies;
    QVector<CuInfo> cus;
};

ParsedDwarf parseDwarfDies(const Elf32 &elf)
{
    ParsedDwarf parsed;
    const QByteArray infoData = sectionData(elf, QStringLiteral(".debug_info"));
    const QByteArray abbrevData = sectionData(elf, QStringLiteral(".debug_abbrev"));
    const QByteArray strData = sectionData(elf, QStringLiteral(".debug_str"));
    const QByteArray lineStrData = sectionData(elf, QStringLiteral(".debug_line_str"));
    if (infoData.isEmpty() || abbrevData.isEmpty())
        return parsed;

    QHash<quint32, QHash<quint32, Abbrev>> abbrevCache;
    QVector<Die> &dies = parsed.dies;
    QVector<CuInfo> &cus = parsed.cus;

    quint64 offset = 0;
    while (offset + 4 <= quint64(infoData.size())) {
        Reader lengthReader(infoData);
        if (!lengthReader.seek(offset))
            break;
        const quint32 unitLength = lengthReader.u32();
        if (!lengthReader.ok() || unitLength == 0 || unitLength == 0xffffffffu)
            break;
        const quint64 unitEnd = offset + 4 + unitLength;
        if (unitEnd > quint64(infoData.size()))
            break;

        Reader r(infoData, unitEnd);
        if (!r.seek(offset + 4))
            break;
        const quint16 version = r.u16();
        if (version < 2 || version > 4) {
            offset = unitEnd;
            continue;
        }
        const quint32 abbrevOffset = r.u32();
        const quint8 addrSize = r.u8();
        if (!r.ok() || (addrSize != 4 && addrSize != 8)) {
            offset = unitEnd;
            continue;
        }

        auto abbrevIt = abbrevCache.find(abbrevOffset);
        if (abbrevIt == abbrevCache.end()) {
            QHash<quint32, Abbrev> table;
            if (!parseAbbrevTable(abbrevData, abbrevOffset, &table)) {
                offset = unitEnd;
                continue;
            }
            abbrevIt = abbrevCache.insert(abbrevOffset, table);
        }
        const QHash<quint32, Abbrev> &abbrevs = abbrevIt.value();

        const int cuIndex = cus.size();
        CuInfo cu;
        cu.start = quint32(offset);
        cu.end = quint32(unitEnd);
        cu.version = version;
        cu.addrSize = addrSize;
        cus.append(cu);

        const int firstDie = dies.size();
        QVector<int> stack;
        bool failed = false;
        while (!r.atEnd()) {
            const quint64 dieOffset = r.pos();
            const quint32 code = quint32(r.uleb());
            if (!r.ok()) {
                failed = true;
                break;
            }
            if (code == 0) {
                if (!stack.isEmpty())
                    stack.removeLast();
                continue;
            }
            const auto abbrevForCode = abbrevs.constFind(code);
            if (abbrevForCode == abbrevs.cend()) {
                failed = true;
                break;
            }
            const Abbrev &abbrev = abbrevForCode.value();
            Die die;
            die.offset = quint32(dieOffset);
            die.tag = abbrev.tag;
            die.cuIndex = cuIndex;
            die.parent = stack.isEmpty() ? -1 : stack.last();
            die.hasChildren = abbrev.hasChildren;
            for (const AbbrevAttr &attr : abbrev.attrs) {
                FormValue value;
                if (!readForm(r, attr.form, addrSize, version, cu.start, strData, lineStrData,
                              attr.implicitConst, 0, &value)) {
                    failed = true;
                    break;
                }
                applyAttribute(&die, attr.name, value);
            }
            if (failed)
                break;
            const int dieIndex = dies.size();
            const int parent = die.parent;
            dies.append(die);
            if (parent >= 0 && parent < dies.size())
                dies[parent].children.append(dieIndex);
            if (abbrev.hasChildren)
                stack.append(dieIndex);
            if (die.tag == DW_TAG_compile_unit && die.hasStmtList && cuIndex < cus.size()) {
                cus[cuIndex].hasStmtList = true;
                cus[cuIndex].stmtList = die.stmtList;
            }
        }

        if (failed) {
            dies.resize(firstDie);
            cus.removeLast();
        }
        offset = unitEnd;
    }

    return parsed;
}

QString baseName(QString path)
{
    path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    const int slash = path.lastIndexOf(QLatin1Char('/'));
    return slash >= 0 ? path.mid(slash + 1) : path;
}

struct LineProgram
{
    QStringList files; // 下标从 1 开始；0 为空
    QVector<DwarfSourceRange> ranges;
};

bool parseLineProgram(const QByteArray &lineData, quint64 offset, quint8 addrSize,
                      LineProgram *out)
{
    if (offset + 4 > quint64(lineData.size()))
        return false;
    Reader h(lineData);
    if (!h.seek(offset))
        return false;
    const quint32 unitLength = h.u32();
    if (!h.ok() || unitLength == 0 || unitLength == 0xffffffffu)
        return false;
    const quint64 unitEnd = offset + 4 + unitLength;
    if (unitEnd > quint64(lineData.size()))
        return false;
    const quint16 version = h.u16();
    if (version < 2 || version > 4)
        return false;
    const quint32 headerLength = h.u32();
    if (!h.ok())
        return false;
    const quint64 programStart = h.pos() + headerLength;
    if (programStart > unitEnd)
        return false;

    const quint8 minInstLength = h.u8();
    const quint8 maxOpsPerInst = version >= 4 ? h.u8() : 1;
    h.u8(); // default_is_stmt
    const qint8 lineBase = static_cast<qint8>(h.u8());
    const quint8 lineRange = h.u8();
    const quint8 opcodeBase = h.u8();
    if (!h.ok() || minInstLength == 0 || maxOpsPerInst == 0 || lineRange == 0
        || opcodeBase == 0) {
        return false;
    }

    QVector<quint8> standardLengths(opcodeBase > 0 ? opcodeBase - 1 : 0);
    for (int i = 0; i < standardLengths.size(); ++i)
        standardLengths[i] = h.u8();
    if (!h.ok())
        return false;

    // include_directories：以空字符串结束，这里只需要文件表
    while (h.pos() < programStart) {
        const QByteArray dir = h.cstring();
        if (!h.ok())
            return false;
        if (dir.isEmpty())
            break;
    }
    LineProgram program;
    program.files.append(QString());
    while (h.pos() < programStart) {
        const QByteArray name = h.cstring();
        if (!h.ok())
            return false;
        if (name.isEmpty())
            break;
        h.uleb(); // directory index
        h.uleb(); // mtime
        h.uleb(); // length
        if (!h.ok())
            return false;
        program.files.append(baseName(QString::fromUtf8(name)));
    }

    struct State
    {
        quint32 address = 0;
        quint32 opIndex = 0;
        quint32 file = 1;
        qint32 line = 1;
        quint32 isa = 0;
    };
    struct Row
    {
        quint32 address = 0;
        quint32 file = 1;
        bool endSequence = false;
    };
    State state;
    QVector<Row> rows;
    auto resetState = [&state]() { state = State(); };
    auto advanceAddress = [&state, minInstLength, maxOpsPerInst](quint64 operationAdvance) {
        const quint64 total = quint64(state.opIndex) + operationAdvance;
        state.address += quint32(minInstLength * (total / maxOpsPerInst));
        state.opIndex = quint32(total % maxOpsPerInst);
    };
    auto emitRow = [&rows, &state](bool endSequence) {
        Row row;
        row.address = state.address;
        row.file = state.file;
        row.endSequence = endSequence;
        rows.append(row);
    };

    Reader p(lineData, unitEnd);
    if (!p.seek(programStart))
        return false;
    while (p.ok() && p.pos() < unitEnd) {
        const quint8 opcode = p.u8();
        if (!p.ok())
            break;
        if (opcode == 0) {
            const quint64 length = p.uleb();
            if (!p.ok() || length == 0)
                break;
            const quint64 nextPos = p.pos() + length;
            if (nextPos > unitEnd)
                break;
            const quint8 subOpcode = p.u8();
            if (subOpcode == 1) { // DW_LNE_end_sequence
                emitRow(true);
                resetState();
            } else if (subOpcode == 2) { // DW_LNE_set_address
                if (length >= 1 + quint64(addrSize)) {
                    state.address = quint32(p.addr(addrSize));
                    state.opIndex = 0;
                }
            } else if (subOpcode == 3) { // DW_LNE_define_file
                const QByteArray name = p.cstring();
                p.uleb();
                p.uleb();
                p.uleb();
                if (p.ok() && !name.isEmpty())
                    program.files.append(baseName(QString::fromUtf8(name)));
            } else if (subOpcode == 4) { // DW_LNE_set_discriminator
                p.uleb();
            }
            if (!p.seek(nextPos))
                break;
            continue;
        }

        if (opcode < opcodeBase) {
            switch (opcode) {
            case 1: // DW_LNS_copy
                emitRow(false);
                break;
            case 2: // DW_LNS_advance_pc
                advanceAddress(p.uleb());
                break;
            case 3: // DW_LNS_advance_line
                state.line += qint32(p.sleb());
                break;
            case 4: // DW_LNS_set_file
                state.file = quint32(p.uleb());
                break;
            case 5: // DW_LNS_set_column
                p.uleb();
                break;
            case 8: { // DW_LNS_const_add_pc
                const quint64 adjusted = quint64(255 - opcodeBase);
                advanceAddress(adjusted / lineRange);
                break;
            }
            case 9: // DW_LNS_fixed_advance_pc
                state.address += p.u16();
                state.opIndex = 0;
                break;
            case 12: // DW_LNS_set_isa
                state.isa = quint32(p.uleb());
                break;
            default: {
                // 其余标准操作码（negate_stmt / set_basic_block 等）没有或跳过操作数
                const int index = int(opcode) - 1;
                const int operandCount =
                        index >= 0 && index < standardLengths.size() ? standardLengths.at(index)
                                                                     : 0;
                for (int i = 0; i < operandCount; ++i)
                    p.uleb();
                break;
            }
            }
            if (!p.ok())
                break;
            continue;
        }

        const quint64 adjusted = quint64(opcode - opcodeBase);
        advanceAddress(adjusted / lineRange);
        state.line += lineBase + qint32(adjusted % lineRange);
        emitRow(false);
        if (!p.ok())
            break;
    }
    if (!p.ok())
        return false;

    // 把行号表中的行转换成地址区间；每个 end_sequence 结束一个序列
    int sequenceStart = 0;
    for (int i = 0; i < rows.size(); ++i) {
        if (!rows.at(i).endSequence)
            continue;
        const quint32 endAddress = rows.at(i).address;
        for (int j = sequenceStart; j < i; ++j) {
            const quint32 start = rows.at(j).address;
            const quint32 end = j + 1 < i ? rows.at(j + 1).address : endAddress;
            if (start >= end || rows.at(j).file == 0 || rows.at(j).file >= program.files.size())
                continue;
            DwarfSourceRange range;
            range.begin = start;
            range.end = end;
            range.file = program.files.at(int(rows.at(j).file));
            if (!range.file.isEmpty())
                program.ranges.append(range);
        }
        sequenceStart = i + 1;
    }
    if (out)
        *out = program;
    return true;
}

} // namespace

QString DebugTypeInfo::describe() const
{
    if (!isKnown())
        return {};
    QStringList lines;
    QString head = displayName;
    if (byteSize > 0)
        head += QStringLiteral(" (%1 bytes)").arg(byteSize);
    if (kind == DebugTypeKind::Scalar) {
        if (isFloat)
            head += QStringLiteral(", float");
        else if (isSigned)
            head += QStringLiteral(", signed");
        else
            head += QStringLiteral(", unsigned");
        if (isBool)
            head += QStringLiteral(", bool");
    } else if (kind == DebugTypeKind::Array) {
        if (arrayCount > 0)
            head += QStringLiteral(", %1 element(s)").arg(arrayCount);
        if (!elementDisplay.isEmpty())
            head += QStringLiteral(", element: %1").arg(elementDisplay);
    }
    lines.append(head);
    for (const DebugMember &member : members) {
        lines.append(QStringLiteral("+0x%1  %2  %3")
                             .arg(member.offset, 0, 16)
                             .arg(member.typeName.isEmpty() ? QStringLiteral("?") : member.typeName)
                             .arg(member.name));
    }
    return lines.join(QLatin1Char('\n'));
}

DwarfTypeIndex parseDwarfTypes(const Elf32 &elf)
{
    DwarfTypeIndex result;
    ParsedDwarf parsed = parseDwarfDies(elf);
    const QVector<Die> &dies = parsed.dies;
    const QVector<CuInfo> &cus = parsed.cus;
    if (dies.isEmpty())
        return result;

    QHash<quint32, int> byOffset;
    byOffset.reserve(dies.size());
    for (int i = 0; i < dies.size(); ++i)
        byOffset.insert(dies.at(i).offset, i);

    TypeResolver resolver(dies, byOffset, cus);
    QSet<QString> ambiguousNames;
    for (const Die &die : std::as_const(dies)) {
        if (die.tag != DW_TAG_variable)
            continue;
        QString name = die.name;
        bool hasName = die.hasName;
        bool hasType = die.hasType;
        quint32 typeOffset = die.typeOffset;
        quint32 specificationOffset = die.specificationOffset;
        bool hasSpecification = die.hasSpecification;
        for (int depth = 0; depth < 4 && (!hasName || !hasType) && hasSpecification; ++depth) {
            const auto specIt = byOffset.constFind(specificationOffset);
            if (specIt == byOffset.cend())
                break;
            const Die &spec = dies.at(specIt.value());
            if (spec.tag != DW_TAG_variable)
                break;
            if (!hasName && spec.hasName) {
                name = spec.name;
                hasName = true;
            }
            if (!hasType && spec.hasType) {
                typeOffset = spec.typeOffset;
                hasType = true;
            }
            specificationOffset = spec.specificationOffset;
            hasSpecification = spec.hasSpecification;
        }
        if (!hasName || !hasType)
            continue;
        const DebugTypeInfo type = resolver.resolveTypeOffset(typeOffset);
        if (!type.isKnown())
            continue;

        if (die.hasLocation && die.cuIndex >= 0 && die.cuIndex < cus.size()) {
            quint64 address = 0;
            if (locationAddress(die.location, cus.at(die.cuIndex).addrSize, &address) && address != 0)
                result.byAddress.insert(quint32(address), type);
        }

        const auto existing = result.byName.constFind(name);
        if (existing == result.byName.cend()) {
            result.byName.insert(name, type);
        } else if (existing->displayName != type.displayName || existing->byteSize != type.byteSize) {
            ambiguousNames.insert(name);
        }
    }
    for (const QString &name : std::as_const(ambiguousNames))
        result.byName.remove(name);
    return result;
}

QString DwarfSourceIndex::fileForAddress(quint32 address) const
{
    if (ranges.isEmpty())
        return {};
    int low = 0;
    int high = ranges.size();
    while (low < high) {
        const int mid = (low + high) / 2;
        if (ranges.at(mid).begin <= address)
            low = mid + 1;
        else
            high = mid;
    }
    for (int i = low - 1; i >= 0; --i) {
        const DwarfSourceRange &range = ranges.at(i);
        if (address < range.end)
            return range.file;
        if (range.end <= address)
            break;
    }
    return {};
}

DwarfSourceIndex parseDwarfSources(const Elf32 &elf)
{
    DwarfSourceIndex result;
    ParsedDwarf parsed = parseDwarfDies(elf);
    if (parsed.cus.isEmpty())
        return result;

    const QByteArray lineData = sectionData(elf, QStringLiteral(".debug_line"));
    QVector<LineProgram> cuPrograms(parsed.cus.size());
    QVector<bool> cuHasProgram(parsed.cus.size(), false);
    for (int i = 0; i < parsed.cus.size(); ++i) {
        const CuInfo &cu = parsed.cus.at(i);
        if (!cu.hasStmtList || lineData.isEmpty())
            continue;
        LineProgram program;
        if (!parseLineProgram(lineData, cu.stmtList, cu.addrSize, &program))
            continue;
        cuHasProgram[i] = true;
        result.ranges += program.ranges;
        cuPrograms[i] = std::move(program);
    }

    for (const Die &die : std::as_const(parsed.dies)) {
        if (die.tag != DW_TAG_variable || !die.hasLocation || !die.hasDeclFile)
            continue;
        if (die.cuIndex < 0 || die.cuIndex >= parsed.cus.size() || !cuHasProgram.at(die.cuIndex))
            continue;
        const LineProgram &program = cuPrograms.at(die.cuIndex);
        if (die.declFile == 0 || die.declFile >= quint32(program.files.size()))
            continue;
        const QString file = program.files.at(int(die.declFile));
        if (file.isEmpty())
            continue;
        quint64 address = 0;
        if (!locationAddress(die.location, parsed.cus.at(die.cuIndex).addrSize, &address)
            || address == 0 || address > 0xFFFFFFFFull) {
            continue;
        }
        result.variables.insert(quint32(address), file);
    }

    std::sort(result.ranges.begin(), result.ranges.end(),
              [](const DwarfSourceRange &left, const DwarfSourceRange &right) {
                  if (left.begin != right.begin)
                      return left.begin < right.begin;
                  return left.end < right.end;
              });
    return result;
}
