#include "analyzer/buildanalysis.h"
#include "elfbuilder.h"

#include <QtTest>

namespace {

QByteArray buildElf(bool withSymbols)
{
    QVector<ElfBuilder::Section> sections = {
        {QStringLiteral(".vectors"), 1, 6, 0x08000000, QByteArray(0x10, '\0')},
        {QStringLiteral(".text"), 1, 6, 0x08000010, QByteArray(0x40, '\0')},
        {QStringLiteral(".rodata"), 1, 2, 0x08000050, QByteArray(0x10, '\0')},
        {QStringLiteral(".data"), 1, 3, 0x20000000, QByteArray(0x20, '\0')},
        {QStringLiteral(".bss"), 8, 3, 0x20000020, QByteArray(0x30, '\0')},
        {QStringLiteral(".debug_info"), 1, 0, 0, QByteArray(0x10, '\0')},
    };
    QVector<ElfBuilder::Symbol> symbols;
    if (withSymbols) {
        symbols = {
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
    return ElfBuilder::build(sections, symbols, {});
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
            " .data          0x20000000       0x20 build/main.o\n"
            " .bss           0x20000020       0x30 build/helpers.o\n"
            " .text.long_section_name\n"
            "                0x08000060       0x08 build/wrapped.o (size before relaxing)\n");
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
    void infersRegionsWithoutMap();
    void fallsBackToMapSymbolsWhenElfStripped();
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

    // 6 个普通输入节 + 1 个换行写法的输入节；"(size before relaxing)" 要去掉
    QCOMPARE(info.inputSections.size(), 7);
    bool foundWrapped = false;
    for (const BuildAnalysis::InputSection &section : info.inputSections) {
        if (section.object == QStringLiteral("build/wrapped.o")) {
            foundWrapped = true;
            QCOMPARE(section.name, QStringLiteral(".text.long_section_name"));
            QCOMPARE(section.address, quint32(0x08000060));
            QCOMPARE(section.size, quint32(0x08));
        }
    }
    QVERIFY(foundWrapped);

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
    QCOMPARE(flash->used, quint64(0x10 + 0x40 + 0x10));
    QCOMPARE(flash->sectionIndices.size(), 3);

    const BuildAnalysis::MemoryRegion *ram = findRegion(analysis, QStringLiteral("RAM"));
    QVERIFY(ram);
    QCOMPARE(ram->used, quint64(0x20 + 0x30));
    QCOMPARE(ram->sectionIndices.size(), 2);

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
