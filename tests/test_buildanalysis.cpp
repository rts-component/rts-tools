#include "analyzer/buildanalysis.h"
#include "elfbuilder.h"

#include <QtTest>

namespace {

QVector<ElfBuilder::Section> elfSections()
{
    return {
        {QStringLiteral(".vectors"), 1, 6, 0x08000000, QByteArray(0x10, '\0')},
        {QStringLiteral(".text"), 1, 6, 0x08000010, QByteArray(0x40, '\0')},
        {QStringLiteral(".rodata"), 1, 2, 0x08000050, QByteArray(0x10, '\0')},
        {QStringLiteral(".data"), 1, 3, 0x20000000, QByteArray(0x20, '\0')},
        {QStringLiteral(".bss"), 8, 3, 0x20000020, QByteArray(0x30, '\0')},
        {QStringLiteral(".debug_info"), 1, 0, 0, QByteArray(0x10, '\0')},
    };
}

QVector<ElfBuilder::Symbol> elfSymbols()
{
    return {
        {QStringLiteral("__Vectors"), 0x08000000, 1, 1, 1, 0x10},
        {QStringLiteral("main"), 0x08000011, 2, 2, 1, 0x20}, // Thumb bit0
        {QStringLiteral("helper"), 0x08000030, 2, 2, 1, 0x10},
        {QStringLiteral("rodata_sym"), 0x08000050, 3, 1, 0, 0x10},
        {QStringLiteral("g_var"), 0x20000000, 4, 1, 0, 0x20},
        {QStringLiteral("bss_var"), 0x20000020, 5, 1, 0, 0x30},
        {QStringLiteral("debug_sym"), 0x0, 6, 1, 0, 4},
        {QStringLiteral("$t"), 0x08000010, 2, 0, 0, 0},
    };
}

QByteArray buildElf(bool withSymbols)
{
    return ElfBuilder::build(elfSections(), withSymbols ? elfSymbols()
                                                        : QVector<ElfBuilder::Symbol>{},
                             {});
}

// 让 PT_LOAD 的 p_offset 指向节数据，用来验证从 ELF 程序头提取 .data 的加载地址
QByteArray buildElfWithLoadSegments()
{
    QVector<ElfBuilder::Segment> segments(2);
    segments[0].virtualAddress = 0x08000000;
    segments[0].physicalAddress = 0x08000000;
    segments[1].virtualAddress = 0x20000000;
    segments[1].physicalAddress = 0x08000060;
    QByteArray elf = ElfBuilder::build(elfSections(), elfSymbols(), segments);

    constexpr int phHeader = 52;
    constexpr int sectionData = phHeader + 2 * 32;
    constexpr int dataOffset = 0x10 + 0x40 + 0x10; // .vectors + .text + .rodata
    ElfBuilder::set32(elf, phHeader + 4, sectionData);
    ElfBuilder::set32(elf, phHeader + 16, 0x60);
    ElfBuilder::set32(elf, phHeader + 20, 0x60);
    ElfBuilder::set32(elf, phHeader + 32 + 4, sectionData + dataOffset);
    ElfBuilder::set32(elf, phHeader + 32 + 16, 0x20);
    ElfBuilder::set32(elf, phHeader + 32 + 20, 0x50);
    return elf;
}

QByteArray sampleMap()
{
    return QByteArrayLiteral(
            "Memory Configuration\n"
            "\n"
            "Name             Origin             Length             Attributes\n"
            "FLASH            0x08000000         0x00010000         xr\n"
            "RAM              0x20000000         0x00004000         xrw\n"
            "*default*        0x00000000         0xffffffff\n"
            "\n"
            "Linker script and memory map\n"
            "\n"
            " .vectors       0x08000000       0x10 build/startup.o\n"
            "                0x08000000                __Vectors\n"
            " .text.main     0x08000010       0x20 build/main.o\n"
            "                0x08000010                main\n"
            " .text.helper   0x08000030       0x10 build/helpers.o\n"
            " .rodata.str    0x08000050       0x10 build/main.o\n"
            ".data           0x20000000       0x20 load address 0x08000060\n"
            " .data          0x20000000       0x20 build/main.o\n"
            " .bss           0x20000020       0x30 build/helpers.o\n"
            " .text.long_section_name\n"
            "                0x08000060       0x08 build/wrapped.o (size before relaxing)\n");
}

QByteArray sampleKeilMap()
{
    return QByteArrayLiteral(
            "Image Symbol Table\n"
            "\n"
            "    Local Symbols\n"
            "\n"
            "    Symbol Name                              Value     Ov Type        Size  Object(Section)\n"
            "\n"
            "    main                                    0x08000011   Thumb Code    32  main.o(.text)\n"
            "    helper                                  0x08000030   Thumb Code    16  helpers.o(.text)\n"
            "    g_var                                   0x20000000   Data          32  main.o(.data)\n"
            "    bss_var                                 0x20000020   Data          48  helpers.o(.bss)\n"
            "\n"
            "    Global Symbols\n"
            "\n"
            "    Symbol Name                              Value     Ov Type        Size  Object(Section)\n"
            "\n"
            "    __Vectors                               0x08000000   Data          16  startup.o(.vectors)\n"
            "\n"
            "==============================================================================\n"
            "\n"
            "Memory Map of the image\n"
            "\n"
            "  Image Entry point : 0x08000011\n"
            "\n"
            "  Load Region LR_IROM1 (Base: 0x08000000, Size: 0x00000060, Max: 0x00010000, ABSOLUTE)\n"
            "\n"
            "    Execution Region ER_IROM1 (Exec base: 0x08000000, Load base: 0x08000000, Size: 0x00000060, Max: 0x00010000, ABSOLUTE)\n"
            "\n"
            "    Exec Addr    Load Addr    Size         Type   Attr      Idx    E Section Name        Object\n"
            "\n"
            "    0x08000000   0x08000000   0x00000010   Data   RO            1    .vectors             startup.o\n"
            "    0x08000010   0x08000010   0x00000020   Code   RO            2  * .text.main           main.o\n"
            "    0x08000030   0x08000030   0x00000010   Code   RO            3    .text.helper         helpers.o\n"
            "    0x08000050   0x08000050   0x00000010   Data   RO            4    .rodata              main.o\n"
            "\n"
            "    Execution Region ER_RW_IRAM1 (Exec base: 0x20000000, Load base: 0x08000060, Size: 0x00000050, Max: 0x00003000, ABSOLUTE)\n"
            "\n"
            "    0x20000000   0x08000060   0x00000020   Data   RW            5    .data                main.o\n"
            "    0x20000020   0x20000020   0x00000030   Zero   RW            6    .bss                 helpers.o\n");
}

void appendU16(QByteArray &out, quint16 value)
{
    out.append(char(value & 0xff));
    out.append(char((value >> 8) & 0xff));
}

void appendU32(QByteArray &out, quint32 value)
{
    for (int i = 0; i < 4; ++i)
        out.append(char((value >> (8 * i)) & 0xff));
}

QByteArray buildDwarfElf()
{
    // 最小 DWARF4：一个编译单元（main.c），一个变量 g_var，以及行号表范围
    // 0x08000010..0x08000030 -> main.c
    QByteArray abbrev;
    abbrev.append(char(1)); // code 1: compile_unit
    abbrev.append(char(0x11));
    abbrev.append(char(1));
    abbrev.append(char(0x03));
    abbrev.append(char(0x08)); // DW_AT_name, string
    abbrev.append(char(0x10));
    abbrev.append(char(0x17)); // DW_AT_stmt_list, sec_offset
    abbrev.append(char(0));
    abbrev.append(char(0));
    abbrev.append(char(2)); // code 2: variable
    abbrev.append(char(0x34));
    abbrev.append(char(0));
    abbrev.append(char(0x03));
    abbrev.append(char(0x08)); // DW_AT_name, string
    abbrev.append(char(0x3a));
    abbrev.append(char(0x0b)); // DW_AT_decl_file, data1
    abbrev.append(char(0x02));
    abbrev.append(char(0x18)); // DW_AT_location, exprloc
    abbrev.append(char(0));
    abbrev.append(char(0));
    abbrev.append(char(0));

    QByteArray infoBody;
    appendU16(infoBody, 4); // version
    appendU32(infoBody, 0); // abbrev offset
    infoBody.append(char(4)); // address size
    infoBody.append(char(1)); // compile_unit
    infoBody.append("main.c", 6);
    infoBody.append(char(0));
    appendU32(infoBody, 0); // stmt_list
    infoBody.append(char(2)); // variable
    infoBody.append("g_var", 5);
    infoBody.append(char(0));
    infoBody.append(char(1)); // decl_file
    infoBody.append(char(5)); // DW_OP_addr + 4 字节地址
    infoBody.append(char(0x03));
    appendU32(infoBody, 0x20000000);
    infoBody.append(char(0)); // 结束 compile_unit 的子项
    QByteArray info;
    appendU32(info, quint32(infoBody.size()));
    info += infoBody;

    QByteArray lineProgram;
    lineProgram.append(char(0)); // DW_LNE_set_address
    lineProgram.append(char(5));
    lineProgram.append(char(2));
    appendU32(lineProgram, 0x08000010);
    lineProgram.append(char(1)); // DW_LNS_copy
    lineProgram.append(char(2)); // DW_LNS_advance_pc + 0x20
    lineProgram.append(char(0x20));
    lineProgram.append(char(1)); // DW_LNS_copy
    lineProgram.append(char(0)); // DW_LNE_end_sequence
    lineProgram.append(char(1));
    lineProgram.append(char(1));

    QByteArray lineHeader;
    lineHeader.append(char(1)); // min_inst_length
    lineHeader.append(char(1)); // max_ops_per_inst
    lineHeader.append(char(1)); // default_is_stmt
    lineHeader.append(char(0xfb)); // line_base = -5
    lineHeader.append(char(14)); // line_range
    lineHeader.append(char(13)); // opcode_base
    lineHeader.append(QByteArray::fromHex("000101010100000001000001")); // standard lengths
    lineHeader.append(char(0)); // include_directories 结束
    lineHeader.append("main.c", 6);
    lineHeader.append(char(0)); // 文件名字符串结束
    lineHeader.append(char(0)); // dir index
    lineHeader.append(char(0)); // mtime
    lineHeader.append(char(0)); // length
    lineHeader.append(char(0)); // file_names 结束

    QByteArray lineBody;
    appendU16(lineBody, 4);
    appendU32(lineBody, quint32(lineHeader.size()));
    lineBody += lineHeader;
    lineBody += lineProgram;
    QByteArray line;
    appendU32(line, quint32(lineBody.size()));
    line += lineBody;

    QVector<ElfBuilder::Section> sections = {
        {QStringLiteral(".text"), 1, 6, 0x08000010, QByteArray(0x30, '\0')},
        {QStringLiteral(".data"), 1, 3, 0x20000000, QByteArray(0x10, '\0')},
        {QStringLiteral(".debug_abbrev"), 1, 0, 0, abbrev},
        {QStringLiteral(".debug_info"), 1, 0, 0, info},
        {QStringLiteral(".debug_line"), 1, 0, 0, line},
    };
    QVector<ElfBuilder::Symbol> symbols = {
        {QStringLiteral("main"), 0x08000011, 1, 2, 1, 0x20}, // .text 是第 1 个节，带 Thumb bit0
        {QStringLiteral("g_var"), 0x20000000, 2, 1, 0, 4}, // .data 是第 2 个节
    };
    return ElfBuilder::build(sections, symbols, {});
}

const BuildAnalysis::FileSummary *findFile(const BuildAnalysis::BuildAnalysis &analysis,
                                           const QString &name)
{
    for (const BuildAnalysis::FileSummary &file : analysis.files) {
        if (file.file == name)
            return &file;
    }
    return nullptr;
}

const BuildAnalysis::MemoryRegion *findRegion(const BuildAnalysis::BuildAnalysis &analysis,
                                              const QString &name)
{
    for (const BuildAnalysis::MemoryRegion &region : analysis.regions) {
        if (region.name == name)
            return &region;
    }
    return nullptr;
}

} // namespace

class TestBuildAnalysis : public QObject
{
    Q_OBJECT

private slots:
    void parsesMemoryConfigurationAndInputSections();
    void analyzesElfAndMap();
    void parsesKeilMap();
    void analyzesKeilElfAndMap();
    void fallsBackToKeilMapSymbolsWhenElfStripped();
    void fallsBackToMapSymbolsWhenElfStripped();
    void attributesFilesFromDwarfWithoutMap();
    void infersRegionsWithoutMap();
    void infersLoadImageFromElfSegments();
};

void TestBuildAnalysis::parsesMemoryConfigurationAndInputSections()
{
    BuildAnalysis::MapInfo info;
    QString error;
    QVERIFY(BuildAnalysis::parseMap(sampleMap(), &info, &error));
    QVERIFY2(error.isEmpty(), qPrintable(error));

    QCOMPARE(info.regions.size(), 2);
    QCOMPARE(info.regions.at(0).name, QStringLiteral("FLASH"));
    QCOMPARE(info.regions.at(0).origin, quint32(0x08000000));
    QCOMPARE(info.regions.at(0).length, quint32(0x10000));
    QCOMPARE(info.regions.at(0).attributes, QStringLiteral("xr"));
    QCOMPARE(info.regions.at(1).name, QStringLiteral("RAM"));
    QCOMPARE(info.regions.at(1).length, quint32(0x4000));

    // 6 个普通输入节 + 1 个换行写法的输入节 + 1 个带 load address 的输出节
    QCOMPARE(info.inputSections.size(), 8);
    bool foundWrapped = false;
    bool foundLoadAddress = false;
    for (const BuildAnalysis::InputSection &section : info.inputSections) {
        if (section.object == QStringLiteral("build/wrapped.o")) {
            foundWrapped = true;
            QCOMPARE(section.name, QStringLiteral(".text.long_section_name"));
            QCOMPARE(section.address, quint32(0x08000060));
            QCOMPARE(section.size, quint32(0x08));
        }
        if (section.name == QStringLiteral(".data") && section.object.isEmpty()) {
            foundLoadAddress = true;
            QCOMPARE(section.address, quint32(0x20000000));
            QCOMPARE(section.size, quint32(0x20));
            QVERIFY(section.hasLoadAddress);
            QCOMPARE(section.loadAddress, quint32(0x08000060));
        }
    }
    QVERIFY(foundWrapped);
    QVERIFY(foundLoadAddress);

    bool foundMainSymbol = false;
    for (const BuildAnalysis::MapSymbol &symbol : info.symbols) {
        if (symbol.name == QStringLiteral("main")) {
            foundMainSymbol = true;
            QCOMPARE(symbol.address, quint32(0x08000010));
            QCOMPARE(symbol.object, QStringLiteral("build/main.o"));
        }
    }
    QVERIFY(foundMainSymbol);
}

void TestBuildAnalysis::analyzesElfAndMap()
{
    BuildAnalysis::BuildAnalysis analysis;
    QString error;
    QVERIFY2(BuildAnalysis::analyze(buildElf(true), sampleMap(), &analysis, &error),
             qPrintable(error));

    // 调试节和 $t 映射符号都要过滤掉
    QCOMPARE(analysis.symbols.size(), 6);
    QVERIFY(!analysis.sections.isEmpty());
    for (const BuildAnalysis::BuildSection &section : analysis.sections)
        QVERIFY(section.name != QStringLiteral(".debug_info"));

    bool foundMain = false;
    for (const BuildAnalysis::BuildSymbol &symbol : analysis.symbols) {
        if (symbol.name == QStringLiteral("main")) {
            foundMain = true;
            QCOMPARE(symbol.address, quint32(0x08000010)); // Thumb bit0 已清除
            QCOMPARE(symbol.size, quint64(0x20));
            QCOMPARE(symbol.kind, BuildAnalysis::SymbolKind::Text);
            QCOMPARE(symbol.file, QStringLiteral("main.o"));
            QCOMPARE(symbol.objectPath, QStringLiteral("build/main.o"));
        }
    }
    QVERIFY(foundMain);

    const BuildAnalysis::MemoryRegion *flash = findRegion(analysis, QStringLiteral("FLASH"));
    QVERIFY(flash);
    // FLASH 还要存放 .data 的初始值镜像
    QCOMPARE(flash->used, quint64(0x10 + 0x40 + 0x10 + 0x20));
    QCOMPARE(flash->sectionIndices.size(), 3);
    QCOMPARE(flash->loadSectionIndices.size(), 1);

    const BuildAnalysis::MemoryRegion *ram = findRegion(analysis, QStringLiteral("RAM"));
    QVERIFY(ram);
    QCOMPARE(ram->used, quint64(0x20 + 0x30));
    QCOMPARE(ram->sectionIndices.size(), 2);
    QCOMPARE(ram->loadSectionIndices.size(), 0);

    bool foundDataSection = false;
    for (const BuildAnalysis::BuildSection &section : analysis.sections) {
        if (section.name != QStringLiteral(".data"))
            continue;
        foundDataSection = true;
        QVERIFY(section.hasLoadAddress);
        QCOMPARE(section.address, quint32(0x20000000));
        QCOMPARE(section.loadAddress, quint32(0x08000060));
    }
    QVERIFY(foundDataSection);

    const BuildAnalysis::FileSummary *mainFile = findFile(analysis, QStringLiteral("main.o"));
    QVERIFY(mainFile);
    QCOMPARE(mainFile->text, quint64(0x30));
    QCOMPARE(mainFile->data, quint64(0x20));
    QCOMPARE(mainFile->bss, quint64(0));

    const BuildAnalysis::FileSummary *helperFile =
            findFile(analysis, QStringLiteral("helpers.o"));
    QVERIFY(helperFile);
    QCOMPARE(helperFile->text, quint64(0x10));
    QCOMPARE(helperFile->data, quint64(0));
    QCOMPARE(helperFile->bss, quint64(0x30));

    const BuildAnalysis::FileSummary *startupFile =
            findFile(analysis, QStringLiteral("startup.o"));
    QVERIFY(startupFile);
    QCOMPARE(startupFile->text, quint64(0x10));
}

void TestBuildAnalysis::parsesKeilMap()
{
    BuildAnalysis::MapInfo info;
    QString error;
    QVERIFY(BuildAnalysis::parseMap(sampleKeilMap(), &info, &error));

    QCOMPARE(info.regions.size(), 2);
    QCOMPARE(info.regions.at(0).name, QStringLiteral("ER_IROM1"));
    QCOMPARE(info.regions.at(0).origin, quint32(0x08000000));
    QCOMPARE(info.regions.at(0).length, quint32(0x10000));
    QCOMPARE(info.regions.at(1).name, QStringLiteral("ER_RW_IRAM1"));
    QCOMPARE(info.regions.at(1).origin, quint32(0x20000000));
    QCOMPARE(info.regions.at(1).length, quint32(0x3000));

    QCOMPARE(info.inputSections.size(), 6);
    QCOMPARE(info.inputSections.at(1).name, QStringLiteral(".text.main"));
    QCOMPARE(info.inputSections.at(1).address, quint32(0x08000010));
    QCOMPARE(info.inputSections.at(1).size, quint32(0x20));
    QCOMPARE(info.inputSections.at(1).object, QStringLiteral("main.o"));
    QCOMPARE(info.inputSections.at(5).object, QStringLiteral("helpers.o"));
    QVERIFY(info.inputSections.at(4).hasLoadAddress);
    QCOMPARE(info.inputSections.at(4).loadAddress, quint32(0x08000060));
    QVERIFY(info.inputSections.at(5).hasLoadAddress);
    QCOMPARE(info.inputSections.at(5).loadAddress, quint32(0x20000020));

    bool foundMain = false;
    bool foundVectors = false;
    for (const BuildAnalysis::MapSymbol &symbol : info.symbols) {
        if (symbol.name == QStringLiteral("main")) {
            foundMain = true;
            QCOMPARE(symbol.address, quint32(0x08000010)); // Thumb bit0 已清除
            QCOMPARE(symbol.size, quint64(32));
            QCOMPARE(symbol.object, QStringLiteral("main.o"));
        } else if (symbol.name == QStringLiteral("__Vectors")) {
            foundVectors = true;
            QCOMPARE(symbol.address, quint32(0x08000000));
            QCOMPARE(symbol.size, quint64(16));
            QCOMPARE(symbol.object, QStringLiteral("startup.o"));
        }
    }
    QVERIFY(foundMain);
    QVERIFY(foundVectors);
}

void TestBuildAnalysis::analyzesKeilElfAndMap()
{
    BuildAnalysis::BuildAnalysis analysis;
    QString error;
    QVERIFY2(BuildAnalysis::analyze(buildElf(true), sampleKeilMap(), &analysis, &error),
             qPrintable(error));

    const BuildAnalysis::MemoryRegion *flash = findRegion(analysis, QStringLiteral("ER_IROM1"));
    QVERIFY(flash);
    // .data 的 Load Addr 在 ER_IROM1 内，初始值镜像也要计入 FLASH
    QCOMPARE(flash->used, quint64(0x60 + 0x20));
    QCOMPARE(flash->loadSectionIndices.size(), 1);

    const BuildAnalysis::MemoryRegion *ram =
            findRegion(analysis, QStringLiteral("ER_RW_IRAM1"));
    QVERIFY(ram);
    QCOMPARE(ram->used, quint64(0x50));

    const BuildAnalysis::FileSummary *mainFile = findFile(analysis, QStringLiteral("main.o"));
    QVERIFY(mainFile);
    QCOMPARE(mainFile->text, quint64(0x30));
    QCOMPARE(mainFile->data, quint64(0x20));

    const BuildAnalysis::FileSummary *helperFile =
            findFile(analysis, QStringLiteral("helpers.o"));
    QVERIFY(helperFile);
    QCOMPARE(helperFile->text, quint64(0x10));
    QCOMPARE(helperFile->bss, quint64(0x30));

    const BuildAnalysis::FileSummary *startupFile =
            findFile(analysis, QStringLiteral("startup.o"));
    QVERIFY(startupFile);
    QCOMPARE(startupFile->text, quint64(0x10));
}

void TestBuildAnalysis::fallsBackToKeilMapSymbolsWhenElfStripped()
{
    BuildAnalysis::BuildAnalysis analysis;
    QString error;
    QVERIFY2(BuildAnalysis::analyze(buildElf(false), sampleKeilMap(), &analysis, &error),
             qPrintable(error));

    QCOMPARE(analysis.symbols.size(), 5);
    bool foundMain = false;
    for (const BuildAnalysis::BuildSymbol &symbol : analysis.symbols) {
        if (symbol.name == QStringLiteral("main")) {
            foundMain = true;
            QCOMPARE(symbol.address, quint32(0x08000010));
            QCOMPARE(symbol.size, quint64(32));
            QCOMPARE(symbol.file, QStringLiteral("main.o"));
        }
    }
    QVERIFY(foundMain);

    const BuildAnalysis::FileSummary *mainFile = findFile(analysis, QStringLiteral("main.o"));
    QVERIFY(mainFile);
    QCOMPARE(mainFile->text, quint64(0x20));
    QCOMPARE(mainFile->data, quint64(0x20));
}

void TestBuildAnalysis::attributesFilesFromDwarfWithoutMap()
{
    BuildAnalysis::BuildAnalysis analysis;
    QString error;
    QVERIFY2(BuildAnalysis::analyze(buildDwarfElf(), QByteArray(), &analysis, &error),
             qPrintable(error));

    bool foundMain = false;
    bool foundVar = false;
    for (const BuildAnalysis::BuildSymbol &symbol : analysis.symbols) {
        if (symbol.name == QStringLiteral("main")) {
            foundMain = true;
            QCOMPARE(symbol.file, QStringLiteral("main.c"));
        } else if (symbol.name == QStringLiteral("g_var")) {
            foundVar = true;
            QCOMPARE(symbol.file, QStringLiteral("main.c"));
        }
    }
    QVERIFY(foundMain);
    QVERIFY(foundVar);

    const BuildAnalysis::FileSummary *mainFile = findFile(analysis, QStringLiteral("main.c"));
    QVERIFY(mainFile);
    QCOMPARE(mainFile->text, quint64(0x20));
    QCOMPARE(mainFile->data, quint64(4));
    QCOMPARE(mainFile->bss, quint64(0));
}

void TestBuildAnalysis::infersRegionsWithoutMap()
{
    BuildAnalysis::BuildAnalysis analysis;
    QString error;
    QVERIFY2(BuildAnalysis::analyze(buildElf(true), QByteArray(), &analysis, &error),
             qPrintable(error));
    QVERIFY(!analysis.warnings.isEmpty());

    const BuildAnalysis::MemoryRegion *flash = findRegion(analysis, QStringLiteral("FLASH"));
    QVERIFY(flash);
    QCOMPARE(flash->origin, quint32(0x08000000));
    QCOMPARE(flash->length, quint64(0x60));
    QCOMPARE(flash->used, quint64(0x60));

    const BuildAnalysis::MemoryRegion *ram = findRegion(analysis, QStringLiteral("RAM"));
    QVERIFY(ram);
    QCOMPARE(ram->origin, quint32(0x20000000));
    QCOMPARE(ram->length, quint64(0x50));
    QCOMPARE(ram->used, quint64(0x50));

    // 没有 map 时所有符号归到同一个未知文件
    QCOMPARE(analysis.files.size(), 1);
    QVERIFY(analysis.files.at(0).file.isEmpty());
    QCOMPARE(analysis.files.at(0).text, quint64(0x50));
    QCOMPARE(analysis.files.at(0).data, quint64(0x20));
    QCOMPARE(analysis.files.at(0).bss, quint64(0x30));
}

void TestBuildAnalysis::infersLoadImageFromElfSegments()
{
    BuildAnalysis::BuildAnalysis analysis;
    QString error;
    QVERIFY2(BuildAnalysis::analyze(buildElfWithLoadSegments(), QByteArray(), &analysis, &error),
             qPrintable(error));

    const BuildAnalysis::MemoryRegion *flash = findRegion(analysis, QStringLiteral("FLASH"));
    QVERIFY(flash);
    QCOMPARE(flash->origin, quint32(0x08000000));
    QCOMPARE(flash->length, quint64(0x80));
    QCOMPARE(flash->used, quint64(0x80));
    QCOMPARE(flash->loadSectionIndices.size(), 1);

    const BuildAnalysis::MemoryRegion *ram = findRegion(analysis, QStringLiteral("RAM"));
    QVERIFY(ram);
    QCOMPARE(ram->origin, quint32(0x20000000));
    QCOMPARE(ram->length, quint64(0x50));
    QCOMPARE(ram->used, quint64(0x50));

    bool foundData = false;
    for (const BuildAnalysis::BuildSection &section : analysis.sections) {
        if (section.name != QStringLiteral(".data"))
            continue;
        foundData = true;
        QCOMPARE(section.loadAddress, quint32(0x08000060));
        QCOMPARE(section.address, quint32(0x20000000));
        QVERIFY(section.hasLoadAddress);
    }
    QVERIFY(foundData);
}

void TestBuildAnalysis::fallsBackToMapSymbolsWhenElfStripped()
{
    const QByteArray map = QByteArrayLiteral(
            "Linker script and memory map\n"
            " .text.main     0x08000010       0x40 build/main.o\n"
            "                0x08000010                main\n"
            "                0x08000030                helper\n");
    BuildAnalysis::BuildAnalysis analysis;
    QString error;
    QVERIFY2(BuildAnalysis::analyze(buildElf(false), map, &analysis, &error), qPrintable(error));

    QCOMPARE(analysis.symbols.size(), 2);
    for (const BuildAnalysis::BuildSymbol &symbol : analysis.symbols) {
        QCOMPARE(symbol.kind, BuildAnalysis::SymbolKind::Text);
        QCOMPARE(symbol.file, QStringLiteral("main.o"));
        QCOMPARE(symbol.size, quint64(0));
    }
    // map 没有 Memory Configuration 时仍然从 ELF 推断了区域
    QVERIFY(findRegion(analysis, QStringLiteral("FLASH")));
    QVERIFY(findRegion(analysis, QStringLiteral("RAM")));
}

QTEST_MAIN(TestBuildAnalysis)
#include "test_buildanalysis.moc"
