#include "mapper/cli/dwarf.h"

#include <algorithm>
#include <utility>

namespace MapperCli {
namespace {

// DWARF tags / attributes / forms 中实际会用到的那部分常量
constexpr uint32_t DW_TAG_compile_unit = 0x11;
constexpr uint32_t DW_TAG_variable = 0x34;

constexpr uint32_t DW_AT_location = 0x02;
constexpr uint32_t DW_AT_stmt_list = 0x10;
constexpr uint32_t DW_AT_decl_file = 0x3a;

constexpr uint32_t DW_FORM_addr = 0x01;
constexpr uint32_t DW_FORM_block2 = 0x03;
constexpr uint32_t DW_FORM_block4 = 0x04;
constexpr uint32_t DW_FORM_data2 = 0x05;
constexpr uint32_t DW_FORM_data4 = 0x06;
constexpr uint32_t DW_FORM_data8 = 0x07;
constexpr uint32_t DW_FORM_string = 0x08;
constexpr uint32_t DW_FORM_block = 0x09;
constexpr uint32_t DW_FORM_block1 = 0x0a;
constexpr uint32_t DW_FORM_data1 = 0x0b;
constexpr uint32_t DW_FORM_flag = 0x0c;
constexpr uint32_t DW_FORM_sdata = 0x0d;
constexpr uint32_t DW_FORM_strp = 0x0e;
constexpr uint32_t DW_FORM_udata = 0x0f;
constexpr uint32_t DW_FORM_ref_addr = 0x10;
constexpr uint32_t DW_FORM_ref1 = 0x11;
constexpr uint32_t DW_FORM_ref2 = 0x12;
constexpr uint32_t DW_FORM_ref4 = 0x13;
constexpr uint32_t DW_FORM_ref8 = 0x14;
constexpr uint32_t DW_FORM_ref_udata = 0x15;
constexpr uint32_t DW_FORM_indirect = 0x16;
constexpr uint32_t DW_FORM_sec_offset = 0x17;
constexpr uint32_t DW_FORM_exprloc = 0x18;
constexpr uint32_t DW_FORM_flag_present = 0x19;
constexpr uint32_t DW_FORM_ref_sup4 = 0x1c;
constexpr uint32_t DW_FORM_strp_sup = 0x1d;
constexpr uint32_t DW_FORM_data16 = 0x1e;
constexpr uint32_t DW_FORM_line_strp = 0x1f;
constexpr uint32_t DW_FORM_ref_sig8 = 0x20;
constexpr uint32_t DW_FORM_implicit_const = 0x21;

class Reader
{
public:
    explicit Reader(const std::string &data, uint64_t limit = ~uint64_t(0))
        : m_data(data)
        , m_limit(std::min<uint64_t>(limit, uint64_t(data.size())))
    {
    }

    bool seek(uint64_t pos)
    {
        if (pos > m_limit) {
            m_ok = false;
            return false;
        }
        m_pos = pos;
        return true;
    }
    uint64_t pos() const { return m_pos; }
    bool atEnd() const { return m_pos >= m_limit; }
    bool ok() const { return m_ok; }
    void fail() { m_ok = false; }

    uint8_t u8()
    {
        if (!ensure(1))
            return 0;
        return uint8_t(m_data[std::size_t(m_pos++)]);
    }
    uint16_t u16()
    {
        if (!ensure(2))
            return 0;
        const uint16_t value = uint16_t(uint8_t(m_data[std::size_t(m_pos)]))
                | (uint16_t(uint8_t(m_data[std::size_t(m_pos + 1)])) << 8);
        m_pos += 2;
        return value;
    }
    uint32_t u32()
    {
        if (!ensure(4))
            return 0;
        uint32_t value = 0;
        for (int i = 0; i < 4; ++i)
            value |= uint32_t(uint8_t(m_data[std::size_t(m_pos + i)])) << (8 * i);
        m_pos += 4;
        return value;
    }
    uint64_t u64()
    {
        if (!ensure(8))
            return 0;
        uint64_t value = 0;
        for (int i = 0; i < 8; ++i)
            value |= uint64_t(uint8_t(m_data[std::size_t(m_pos + i)])) << (8 * i);
        m_pos += 8;
        return value;
    }
    uint64_t addr(uint8_t size)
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
    uint64_t uleb()
    {
        uint64_t result = 0;
        int shift = 0;
        for (int i = 0; i < 10; ++i) {
            if (!ensure(1))
                return 0;
            const uint8_t byte = uint8_t(m_data[std::size_t(m_pos++)]);
            if (shift < 64)
                result |= uint64_t(byte & 0x7f) << shift;
            if (!(byte & 0x80))
                return result;
            shift += 7;
        }
        fail();
        return 0;
    }
    int64_t sleb()
    {
        uint64_t result = 0;
        int shift = 0;
        uint8_t byte = 0;
        for (int i = 0; i < 10; ++i) {
            if (!ensure(1))
                return 0;
            byte = uint8_t(m_data[std::size_t(m_pos++)]);
            if (shift < 64)
                result |= uint64_t(byte & 0x7f) << shift;
            shift += 7;
            if (!(byte & 0x80))
                break;
            if (i == 9)
                fail();
        }
        if (!m_ok)
            return 0;
        if (shift < 64 && (byte & 0x40))
            result |= (~uint64_t(0) << shift);
        return int64_t(result);
    }
    std::string cstring()
    {
        std::string out;
        while (m_pos < m_limit) {
            const char ch = m_data[std::size_t(m_pos++)];
            if (!ch)
                return out;
            out.push_back(ch);
        }
        fail();
        return {};
    }
    std::string bytes(uint64_t length)
    {
        if (length > m_limit - m_pos) {
            fail();
            return {};
        }
        std::string out(m_data.data() + m_pos, std::size_t(length));
        m_pos += length;
        return out;
    }
    bool skip(uint64_t length)
    {
        if (!ensure(length))
            return false;
        m_pos += length;
        return true;
    }

private:
    bool ensure(uint64_t n)
    {
        if (!m_ok || n > m_limit - m_pos) {
            m_ok = false;
            return false;
        }
        return true;
    }

    const std::string &m_data;
    uint64_t m_limit = 0;
    uint64_t m_pos = 0;
    bool m_ok = true;
};

std::string sectionData(const Elf32 &elf, const std::string &name)
{
    const ElfSection *section = elf.findSection(name);
    if (!section || section->type == ElfSection::kTypeNoBits)
        return {};
    if (uint64_t(section->offset) + section->size > uint64_t(elf.data.size()))
        return {};
    return elf.data.substr(std::size_t(section->offset), std::size_t(section->size));
}

struct AbbrevAttr
{
    uint32_t name = 0;
    uint32_t form = 0;
    int64_t implicitConst = 0;
};

struct Abbrev
{
    uint32_t tag = 0;
    bool hasChildren = false;
    std::vector<AbbrevAttr> attrs;
};

bool parseAbbrevTable(const std::string &abbrevData, uint32_t offset,
                      std::unordered_map<uint32_t, Abbrev> *out)
{
    Reader r(abbrevData);
    if (!r.seek(offset))
        return false;
    while (r.ok() && !r.atEnd()) {
        const uint32_t code = uint32_t(r.uleb());
        if (!r.ok())
            return false;
        if (code == 0)
            break;
        Abbrev abbrev;
        abbrev.tag = uint32_t(r.uleb());
        abbrev.hasChildren = r.u8() != 0;
        if (!r.ok())
            return false;
        while (r.ok()) {
            const uint32_t name = uint32_t(r.uleb());
            const uint32_t form = uint32_t(r.uleb());
            if (!r.ok())
                return false;
            if (name == 0 && form == 0)
                break;
            AbbrevAttr attr;
            attr.name = name;
            attr.form = form;
            if (form == DW_FORM_implicit_const)
                attr.implicitConst = r.sleb();
            abbrev.attrs.push_back(attr);
        }
        if (!r.ok())
            return false;
        out->insert_or_assign(code, std::move(abbrev));
    }
    return r.ok();
}

struct Die
{
    uint32_t offset = 0;
    uint32_t tag = 0;
    int cuIndex = 0;

    bool hasLocation = false;
    std::string location;

    bool hasDeclFile = false;
    uint32_t declFile = 0;

    bool hasStmtList = false;
    uint32_t stmtList = 0;
};

struct CuInfo
{
    uint32_t start = 0;
    uint32_t end = 0;
    uint16_t version = 4;
    uint8_t addrSize = 4;
    bool hasStmtList = false;
    uint32_t stmtList = 0;
};

struct FormValue
{
    enum class Kind { None, Unsigned, Signed, Block };
    Kind kind = Kind::None;
    uint64_t u = 0;
    int64_t s = 0;
    std::string block;
};

bool readForm(Reader &r, uint32_t form, uint8_t addrSize, uint16_t version, uint32_t cuStart,
              int64_t implicitConst, int depth, FormValue *out)
{
    if (depth > 4)
        return false;
    if (form == DW_FORM_indirect) {
        const uint32_t inner = uint32_t(r.uleb());
        if (!r.ok())
            return false;
        return readForm(r, inner, addrSize, version, cuStart, implicitConst, depth + 1, out);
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
        out->u = uint64_t(out->s);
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
        r.cstring();
        return r.ok();
    case DW_FORM_strp:
        r.u32();
        return r.ok();
    case DW_FORM_line_strp:
        r.u32();
        return r.ok();
    case DW_FORM_ref1: {
        const uint8_t value = r.u8();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Unsigned;
        out->u = cuStart + value;
        return true;
    }
    case DW_FORM_ref2: {
        const uint16_t value = r.u16();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Unsigned;
        out->u = cuStart + value;
        return true;
    }
    case DW_FORM_ref4: {
        const uint32_t value = r.u32();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Unsigned;
        out->u = cuStart + value;
        return true;
    }
    case DW_FORM_ref8: {
        const uint64_t value = r.u64();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Unsigned;
        out->u = cuStart + value;
        return true;
    }
    case DW_FORM_ref_udata: {
        const uint64_t value = r.uleb();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Unsigned;
        out->u = cuStart + value;
        return true;
    }
    case DW_FORM_ref_addr: {
        const uint64_t value = version == 2 ? r.addr(addrSize) : r.u32();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Unsigned;
        out->u = value;
        return true;
    }
    case DW_FORM_sec_offset:
        out->kind = FormValue::Kind::Unsigned;
        out->u = r.u32();
        return r.ok();
    case DW_FORM_block1: {
        const uint64_t length = r.u8();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Block;
        out->block = r.bytes(length);
        return r.ok();
    }
    case DW_FORM_block2: {
        const uint64_t length = r.u16();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Block;
        out->block = r.bytes(length);
        return r.ok();
    }
    case DW_FORM_block4: {
        const uint64_t length = r.u32();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Block;
        out->block = r.bytes(length);
        return r.ok();
    }
    case DW_FORM_block:
    case DW_FORM_exprloc: {
        const uint64_t length = r.uleb();
        if (!r.ok())
            return false;
        out->kind = FormValue::Kind::Block;
        out->block = r.bytes(length);
        return r.ok();
    }
    case DW_FORM_implicit_const:
        out->kind = FormValue::Kind::Signed;
        out->s = implicitConst;
        out->u = uint64_t(implicitConst);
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

void applyAttribute(Die *die, uint32_t name, const FormValue &value)
{
    auto asUnsigned = [&value](uint64_t *out) {
        if (value.kind == FormValue::Kind::Unsigned) {
            *out = value.u;
            return true;
        }
        if (value.kind == FormValue::Kind::Signed && value.s >= 0) {
            *out = uint64_t(value.s);
            return true;
        }
        return false;
    };

    switch (name) {
    case DW_AT_location:
        if (value.kind == FormValue::Kind::Block) {
            die->hasLocation = true;
            die->location = value.block;
        }
        break;
    case DW_AT_decl_file: {
        uint64_t file = 0;
        if (asUnsigned(&file)) {
            die->hasDeclFile = true;
            die->declFile = uint32_t(file);
        }
        break;
    }
    case DW_AT_stmt_list: {
        uint64_t offset = 0;
        if (asUnsigned(&offset)) {
            die->hasStmtList = true;
            die->stmtList = uint32_t(offset);
        }
        break;
    }
    default:
        break;
    }
}

bool locationAddress(const std::string &block, uint8_t addrSize, uint64_t *address)
{
    if (block.empty() || uint8_t(block[0]) != 0x03) // DW_OP_addr
        return false;
    if (block.size() < 1 + std::size_t(addrSize))
        return false;
    uint64_t value = 0;
    for (int i = 0; i < int(addrSize); ++i)
        value |= uint64_t(uint8_t(block[std::size_t(1 + i)])) << (8 * i);
    if (block.size() > 1 + std::size_t(addrSize)) {
        Reader expr(block.substr(std::size_t(1 + addrSize)));
        while (!expr.atEnd()) {
            // 处理紧跟 DW_OP_addr 的 DW_OP_plus_uconst（如数组切片/结构体成员定位）；
            // 后续复杂表达式（DW_OP_piece 等）仍保留基地址用于归属
            const uint8_t opcode = expr.u8();
            if (!expr.ok() || opcode != 0x23)
                break;
            const uint64_t offset = expr.uleb();
            if (!expr.ok())
                return false;
            value += offset;
        }
    }
    *address = value;
    return true;
}

struct ParsedDwarf
{
    std::vector<Die> dies;
    std::vector<CuInfo> cus;
};

ParsedDwarf parseDwarfDies(const Elf32 &elf)
{
    ParsedDwarf parsed;
    const std::string infoData = sectionData(elf, ".debug_info");
    const std::string abbrevData = sectionData(elf, ".debug_abbrev");
    if (infoData.empty() || abbrevData.empty())
        return parsed;

    std::unordered_map<uint32_t, std::unordered_map<uint32_t, Abbrev>> abbrevCache;
    std::vector<Die> &dies = parsed.dies;
    std::vector<CuInfo> &cus = parsed.cus;

    uint64_t offset = 0;
    while (offset + 4 <= uint64_t(infoData.size())) {
        Reader lengthReader(infoData);
        if (!lengthReader.seek(offset))
            break;
        const uint32_t unitLength = lengthReader.u32();
        if (!lengthReader.ok() || unitLength == 0 || unitLength == 0xffffffffu)
            break;
        const uint64_t unitEnd = offset + 4 + unitLength;
        if (unitEnd > uint64_t(infoData.size()))
            break;

        Reader r(infoData, unitEnd);
        if (!r.seek(offset + 4))
            break;
        const uint16_t version = r.u16();
        if (version < 2 || version > 4) {
            offset = unitEnd;
            continue;
        }
        const uint32_t abbrevOffset = r.u32();
        const uint8_t addrSize = r.u8();
        if (!r.ok() || (addrSize != 4 && addrSize != 8)) {
            offset = unitEnd;
            continue;
        }

        auto abbrevIt = abbrevCache.find(abbrevOffset);
        if (abbrevIt == abbrevCache.end()) {
            std::unordered_map<uint32_t, Abbrev> table;
            if (!parseAbbrevTable(abbrevData, abbrevOffset, &table)) {
                offset = unitEnd;
                continue;
            }
            abbrevIt = abbrevCache.emplace(abbrevOffset, std::move(table)).first;
        }
        const std::unordered_map<uint32_t, Abbrev> &abbrevs = abbrevIt->second;

        const int cuIndex = int(cus.size());
        CuInfo cu;
        cu.start = uint32_t(offset);
        cu.end = uint32_t(unitEnd);
        cu.version = version;
        cu.addrSize = addrSize;
        cus.push_back(cu);

        const int firstDie = int(dies.size());
        bool failed = false;
        while (!r.atEnd()) {
            const uint64_t dieOffset = r.pos();
            const uint32_t code = uint32_t(r.uleb());
            if (!r.ok()) {
                failed = true;
                break;
            }
            if (code == 0)
                continue;
            const auto abbrevForCode = abbrevs.find(code);
            if (abbrevForCode == abbrevs.end()) {
                failed = true;
                break;
            }
            const Abbrev &abbrev = abbrevForCode->second;
            Die die;
            die.offset = uint32_t(dieOffset);
            die.tag = abbrev.tag;
            die.cuIndex = cuIndex;
            for (const AbbrevAttr &attr : abbrev.attrs) {
                FormValue value;
                if (!readForm(r, attr.form, addrSize, version, cu.start,
                              attr.implicitConst, 0, &value)) {
                    failed = true;
                    break;
                }
                applyAttribute(&die, attr.name, value);
            }
            if (failed)
                break;
            dies.push_back(std::move(die));
            const Die &stored = dies.back();
            if (stored.tag == DW_TAG_compile_unit && stored.hasStmtList
                && cuIndex < int(cus.size())) {
                cus[std::size_t(cuIndex)].hasStmtList = true;
                cus[std::size_t(cuIndex)].stmtList = stored.stmtList;
            }
        }

        if (failed) {
            dies.resize(std::size_t(firstDie));
            cus.pop_back();
        }
        offset = unitEnd;
    }

    return parsed;
}

std::string baseName(std::string path)
{
    for (char &ch : path) {
        if (ch == '\\')
            ch = '/';
    }
    const std::size_t slash = path.find_last_of('/');
    return slash != std::string::npos ? path.substr(slash + 1) : path;
}

struct LineProgram
{
    std::vector<std::string> files; // 下标从 1 开始；0 为空
    std::vector<DwarfSourceRange> ranges;
};

bool parseLineProgram(const std::string &lineData, uint64_t offset, uint8_t addrSize,
                      LineProgram *out)
{
    if (offset + 4 > uint64_t(lineData.size()))
        return false;
    Reader h(lineData);
    if (!h.seek(offset))
        return false;
    const uint32_t unitLength = h.u32();
    if (!h.ok() || unitLength == 0 || unitLength == 0xffffffffu)
        return false;
    const uint64_t unitEnd = offset + 4 + unitLength;
    if (unitEnd > uint64_t(lineData.size()))
        return false;
    const uint16_t version = h.u16();
    if (version < 2 || version > 4)
        return false;
    const uint32_t headerLength = h.u32();
    if (!h.ok())
        return false;
    const uint64_t programStart = h.pos() + headerLength;
    if (programStart > unitEnd)
        return false;

    const uint8_t minInstLength = h.u8();
    const uint8_t maxOpsPerInst = version >= 4 ? h.u8() : 1;
    h.u8(); // default_is_stmt
    const int8_t lineBase = static_cast<int8_t>(h.u8());
    const uint8_t lineRange = h.u8();
    const uint8_t opcodeBase = h.u8();
    if (!h.ok() || minInstLength == 0 || maxOpsPerInst == 0 || lineRange == 0
        || opcodeBase == 0) {
        return false;
    }

    std::vector<uint8_t> standardLengths(opcodeBase > 0 ? opcodeBase - 1 : 0);
    for (int i = 0; i < int(standardLengths.size()); ++i)
        standardLengths[std::size_t(i)] = h.u8();
    if (!h.ok())
        return false;

    // include_directories：以空字符串结束，这里只需要文件表
    while (h.pos() < programStart) {
        const std::string dir = h.cstring();
        if (!h.ok())
            return false;
        if (dir.empty())
            break;
    }
    LineProgram program;
    program.files.emplace_back();
    while (h.pos() < programStart) {
        const std::string name = h.cstring();
        if (!h.ok())
            return false;
        if (name.empty())
            break;
        h.uleb(); // directory index
        h.uleb(); // mtime
        h.uleb(); // length
        if (!h.ok())
            return false;
        program.files.push_back(baseName(name));
    }

    struct State
    {
        uint32_t address = 0;
        uint32_t opIndex = 0;
        uint32_t file = 1;
        int32_t line = 1;
        uint32_t isa = 0;
    };
    struct Row
    {
        uint32_t address = 0;
        uint32_t file = 1;
        bool endSequence = false;
    };
    State state;
    std::vector<Row> rows;
    auto resetState = [&state]() { state = State(); };
    auto advanceAddress = [&state, minInstLength, maxOpsPerInst](uint64_t operationAdvance) {
        const uint64_t total = uint64_t(state.opIndex) + operationAdvance;
        state.address += uint32_t(uint64_t(minInstLength) * (total / maxOpsPerInst));
        state.opIndex = uint32_t(total % maxOpsPerInst);
    };
    auto emitRow = [&rows, &state](bool endSequence) {
        Row row;
        row.address = state.address;
        row.file = state.file;
        row.endSequence = endSequence;
        rows.push_back(row);
    };

    Reader p(lineData, unitEnd);
    if (!p.seek(programStart))
        return false;
    while (p.ok() && p.pos() < unitEnd) {
        const uint8_t opcode = p.u8();
        if (!p.ok())
            break;
        if (opcode == 0) {
            const uint64_t length = p.uleb();
            if (!p.ok() || length == 0)
                break;
            const uint64_t nextPos = p.pos() + length;
            if (nextPos > unitEnd)
                break;
            const uint8_t subOpcode = p.u8();
            if (subOpcode == 1) { // DW_LNE_end_sequence
                emitRow(true);
                resetState();
            } else if (subOpcode == 2) { // DW_LNE_set_address
                if (length >= 1 + uint64_t(addrSize)) {
                    state.address = uint32_t(p.addr(addrSize));
                    state.opIndex = 0;
                }
            } else if (subOpcode == 3) { // DW_LNE_define_file
                const std::string name = p.cstring();
                p.uleb();
                p.uleb();
                p.uleb();
                if (p.ok() && !name.empty())
                    program.files.push_back(baseName(name));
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
                state.line += int32_t(p.sleb());
                break;
            case 4: // DW_LNS_set_file
                state.file = uint32_t(p.uleb());
                break;
            case 5: // DW_LNS_set_column
                p.uleb();
                break;
            case 8: { // DW_LNS_const_add_pc
                const uint64_t adjusted = uint64_t(255 - opcodeBase);
                advanceAddress(adjusted / lineRange);
                break;
            }
            case 9: // DW_LNS_fixed_advance_pc
                state.address += p.u16();
                state.opIndex = 0;
                break;
            case 12: // DW_LNS_set_isa
                state.isa = uint32_t(p.uleb());
                break;
            default: {
                // 其余标准操作码（negate_stmt / set_basic_block 等）没有或跳过操作数
                const int index = int(opcode) - 1;
                const int operandCount = index >= 0 && index < int(standardLengths.size())
                        ? int(standardLengths[std::size_t(index)])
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

        const uint64_t adjusted = uint64_t(opcode - opcodeBase);
        advanceAddress(adjusted / lineRange);
        state.line += lineBase + int32_t(adjusted % lineRange);
        emitRow(false);
        if (!p.ok())
            break;
    }
    if (!p.ok())
        return false;

    // 把行号表中的行转换成地址区间；每个 end_sequence 结束一个序列
    int sequenceStart = 0;
    for (int i = 0; i < int(rows.size()); ++i) {
        if (!rows[std::size_t(i)].endSequence)
            continue;
        const uint32_t endAddress = rows[std::size_t(i)].address;
        for (int j = sequenceStart; j < i; ++j) {
            const Row &row = rows[std::size_t(j)];
            const uint32_t start = row.address;
            const uint32_t end = j + 1 < i ? rows[std::size_t(j + 1)].address : endAddress;
            if (start >= end || row.file == 0 || row.file >= program.files.size())
                continue;
            DwarfSourceRange range;
            range.begin = start;
            range.end = end;
            range.file = program.files[std::size_t(row.file)];
            if (!range.file.empty())
                program.ranges.push_back(std::move(range));
        }
        sequenceStart = i + 1;
    }
    if (out)
        *out = std::move(program);
    return true;
}

} // namespace

std::string DwarfSourceIndex::fileForAddress(uint32_t address) const
{
    if (ranges.empty())
        return {};
    int low = 0;
    int high = int(ranges.size());
    while (low < high) {
        const int mid = (low + high) / 2;
        if (ranges[std::size_t(mid)].begin <= address)
            low = mid + 1;
        else
            high = mid;
    }
    for (int i = low - 1; i >= 0; --i) {
        const DwarfSourceRange &range = ranges[std::size_t(i)];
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
    if (parsed.cus.empty())
        return result;

    const std::string lineData = sectionData(elf, ".debug_line");
    std::vector<LineProgram> cuPrograms(parsed.cus.size());
    std::vector<bool> cuHasProgram(parsed.cus.size(), false);
    for (int i = 0; i < int(parsed.cus.size()); ++i) {
        const CuInfo &cu = parsed.cus[std::size_t(i)];
        if (!cu.hasStmtList || lineData.empty())
            continue;
        LineProgram program;
        if (!parseLineProgram(lineData, cu.stmtList, cu.addrSize, &program))
            continue;
        cuHasProgram[std::size_t(i)] = true;
        result.ranges.insert(result.ranges.end(), program.ranges.begin(), program.ranges.end());
        cuPrograms[std::size_t(i)] = std::move(program);
    }

    for (const Die &die : parsed.dies) {
        if (die.tag != DW_TAG_variable || !die.hasLocation || !die.hasDeclFile)
            continue;
        if (die.cuIndex < 0 || die.cuIndex >= int(parsed.cus.size())
            || !cuHasProgram[std::size_t(die.cuIndex)]) {
            continue;
        }
        const LineProgram &program = cuPrograms[std::size_t(die.cuIndex)];
        if (die.declFile == 0 || die.declFile >= program.files.size())
            continue;
        const std::string file = program.files[std::size_t(die.declFile)];
        if (file.empty())
            continue;
        uint64_t address = 0;
        if (!locationAddress(die.location, parsed.cus[std::size_t(die.cuIndex)].addrSize,
                             &address)
            || address == 0 || address > 0xFFFFFFFFull) {
            continue;
        }
        result.variables[uint32_t(address)] = file;
    }

    std::sort(result.ranges.begin(), result.ranges.end(),
              [](const DwarfSourceRange &left, const DwarfSourceRange &right) {
                  if (left.begin != right.begin)
                      return left.begin < right.begin;
                  return left.end < right.end;
              });
    return result;
}

} // namespace MapperCli
