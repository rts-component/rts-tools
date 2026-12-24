#include "analyzer/cli/analysis.h"
#include "analyzer/cli/output.h"
#include "analyzer/cli/elf32.h"


#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace MemCli;

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "CHECK failed at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        return 1; \
    } \
} while (0)


namespace {

struct Section { std::string name; uint32_t type=1, flags=2, address=0; std::string data; };
struct Symbol { std::string name; uint32_t value=0; int sectionIndex=1; uint8_t type=2, binding=1; uint32_t size=0; };
struct Segment { uint32_t virtualAddress=0, physicalAddress=0; std::string data; uint32_t memorySize=0; };

void put16(std::string &b, uint16_t v) { b.push_back(char(v & 0xFF)); b.push_back(char(v >> 8)); }
void put32(std::string &b, uint32_t v) { for (int i=0;i<4;++i) b.push_back(char((v>>(8*i))&0xFF)); }
void set32(std::string &b, size_t pos, uint32_t v) { for (int i=0;i<4;++i) b[pos+i]=char((v>>(8*i))&0xFF); }

std::string buildElf(const std::vector<Section> &sections, const std::vector<Symbol> &symbols,
                     const std::vector<Segment> &segments)
{
    std::string out;
    out += std::string("\x7f" "ELF", 4);
    out.push_back(1); out.push_back(1); out.push_back(1);
    out += std::string(9, '\0');
    put16(out, 2); put16(out, 40); put32(out, 1); put32(out, 0); put32(out, 0); put32(out, 0);
    put32(out, 0); put16(out, 52); put16(out, 32); put16(out, uint16_t(segments.size()));
    put16(out, 40); put16(out, 0); put16(out, 0);
    const uint32_t phOffset = uint32_t(out.size());
    const uint32_t segDataStart = phOffset + uint32_t(segments.size()) * 32;
    uint32_t segData = segDataStart;
    for (const Segment &seg : segments) {
        put32(out, 1); put32(out, segData); put32(out, seg.virtualAddress);
        put32(out, seg.physicalAddress); put32(out, uint32_t(seg.data.size()));
        put32(out, seg.memorySize ? seg.memorySize : uint32_t(seg.data.size()));
        put32(out, 7); put32(out, 4);
        segData += uint32_t(seg.data.size());
    }
    for (const Segment &seg : segments) out += seg.data;
    std::vector<uint32_t> sectionOffsets;
    for (const Section &sec : sections) {
        sectionOffsets.push_back(uint32_t(out.size()));
        out += sec.data;
    }
    std::string shstr(1, '\0');
    std::vector<uint32_t> nameOffsets;
    auto addName = [&shstr](const std::string &name) {
        uint32_t pos = uint32_t(shstr.size());
        shstr += name; shstr.push_back('\0');
        return pos;
    };
    for (const Section &sec : sections) nameOffsets.push_back(addName(sec.name));
    const uint32_t symtabName = addName(".symtab");
    const uint32_t strtabName = addName(".strtab");
    const uint32_t shstrName = addName(".shstrtab");
    std::string strtab(1, '\0');
    std::string symtab(16, '\0');
    for (const Symbol &sym : symbols) {
        put32(symtab, uint32_t(strtab.size()));
        strtab += sym.name; strtab.push_back('\0');
        put32(symtab, sym.value); put32(symtab, sym.size);
        symtab.push_back(char(((sym.binding & 0x0F) << 4) | (sym.type & 0x0F)));
        symtab.push_back(char(0));
        put16(symtab, uint16_t(sym.sectionIndex));
    }
    const uint32_t symtabOffset = uint32_t(out.size()); out += symtab;
    const uint32_t strtabOffset = uint32_t(out.size()); out += strtab;
    const uint32_t shstrOffset = uint32_t(out.size()); out += shstr;
    while (out.size() % 4) out.push_back('\0');
    const uint32_t shOffset = uint32_t(out.size());
    auto header = [&out](uint32_t name, uint32_t type, uint32_t flags, uint32_t addr,
                         uint32_t offset, uint32_t size, uint32_t link) {
        put32(out, name); put32(out, type); put32(out, flags); put32(out, addr);
        put32(out, offset); put32(out, size); put32(out, link); put32(out, 0);
        put32(out, 4); put32(out, type == 2 ? 16 : 0);
    };
    header(0,0,0,0,0,0,0);
    for (size_t i=0;i<sections.size();++i)
        header(nameOffsets[i], sections[i].type, sections[i].flags, sections[i].address,
               sectionOffsets[i], uint32_t(sections[i].data.size()), 0);
    const uint32_t strtabIndex = uint32_t(sections.size()) + 2;
    header(symtabName, 2, 0, 0, symtabOffset, uint32_t(symtab.size()), strtabIndex);
    header(strtabName, 3, 0, 0, strtabOffset, uint32_t(strtab.size()), 0);
    header(shstrName, 3, 0, 0, shstrOffset, uint32_t(shstr.size()), 0);
    set32(out, 28, phOffset); set32(out, 32, shOffset);
    uint16_t shNum = uint16_t(sections.size() + 4);
    out[48]=char(shNum & 0xFF); out[49]=char(shNum >> 8);
    uint16_t shStrIndex = uint16_t(sections.size() + 3);
    out[50]=char(shStrIndex & 0xFF); out[51]=char(shStrIndex >> 8);
    return out;
}

std::vector<Section> elfSections()
{
    return {
        {".vectors", 1, 6, 0x08000000, std::string(0x10, '\0')},
        {".text", 1, 6, 0x08000010, std::string(0x40, '\0')},
        {".rodata", 1, 2, 0x08000050, std::string(0x10, '\0')},
        {".data", 1, 3, 0x20000000, std::string(0x20, '\0')},
        {".bss", 8, 3, 0x20000020, std::string(0x30, '\0')},
        {".debug_info", 1, 0, 0, std::string(0x10, '\0')},
    };
}
std::vector<Symbol> elfSymbols()
{
    return {
        {"__Vectors", 0x08000000, 1, 1, 1, 0x10},
        {"main", 0x08000011, 2, 2, 1, 0x20},
        {"helper", 0x08000030, 2, 2, 1, 0x10},
        {"rodata_sym", 0x08000050, 3, 1, 0, 0x10},
        {"g_var", 0x20000000, 4, 1, 0, 0x20},
        {"bss_var", 0x20000020, 5, 1, 0, 0x30},
        {"debug_sym", 0x0, 6, 1, 0, 4},
        {"$t", 0x08000010, 2, 0, 0, 0},
    };
}
std::string buildElf(bool withSymbols)
{
    return buildElf(elfSections(), withSymbols ? elfSymbols() : std::vector<Symbol>{}, {});
}
std::string sampleMap()
{
    return std::string(
        "Memory Configuration\n\n"
        "Name             Origin             Length             Attributes\n"
        "FLASH            0x08000000         0x00010000         xr\n"
        "RAM              0x20000000         0x00004000         xrw\n"
        "*default*        0x00000000         0xffffffff\n\n"
        "Linker script and memory map\n\n"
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
std::string sampleKeilMap()
{
    return std::string(
        "Image Symbol Table\n\n"
        "    Local Symbols\n\n"
        "    Symbol Name                              Value     Ov Type        Size  Object(Section)\n\n"
        "    main                                    0x08000011   Thumb Code    32  main.o(.text)\n"
        "    helper                                  0x08000030   Thumb Code    16  helpers.o(.text)\n"
        "    g_var                                   0x20000000   Data          32  main.o(.data)\n"
        "    bss_var                                 0x20000020   Data          48  helpers.o(.bss)\n\n"
        "    Global Symbols\n\n"
        "    Symbol Name                              Value     Ov Type        Size  Object(Section)\n\n"
        "    __Vectors                               0x08000000   Data          16  startup.o(.vectors)\n\n"
        "==============================================================================\n\n"
        "Memory Map of the image\n\n"
        "  Image Entry point : 0x08000011\n\n"
        "  Load Region LR_IROM1 (Base: 0x08000000, Size: 0x00000060, Max: 0x00010000, ABSOLUTE)\n\n"
        "    Execution Region ER_IROM1 (Exec base: 0x08000000, Load base: 0x08000000, Size: 0x00000060, Max: 0x00010000, ABSOLUTE)\n\n"
        "    Exec Addr    Load Addr    Size         Type   Attr      Idx    E Section Name        Object\n\n"
        "    0x08000000   0x08000000   0x00000010   Data   RO            1    .vectors             startup.o\n"
        "    0x08000010   0x08000010   0x00000020   Code   RO            2  * .text.main           main.o\n"
        "    0x08000030   0x08000030   0x00000010   Code   RO            3    .text.helper         helpers.o\n"
        "    0x08000050   0x08000050   0x00000010   Data   RO            4    .rodata              main.o\n\n"
        "    Execution Region ER_RW_IRAM1 (Exec base: 0x20000000, Load base: 0x08000060, Size: 0x00000050, Max: 0x00003000, ABSOLUTE)\n\n"
        "    0x20000000   0x08000060   0x00000020   Data   RW            5    .data                main.o\n"
        "    0x20000020   0x20000020   0x00000030   Zero   RW            6    .bss                 helpers.o\n");
}
const FileSummary *findFile(const BuildAnalysis &a, const std::string &n)
{
    for (const auto &f : a.files) if (f.file == n) return &f;
    return nullptr;
}
const MemoryRegion *findRegion(const BuildAnalysis &a, const std::string &n)
{
    for (const auto &r : a.regions) if (r.name == n) return &r;
    return nullptr;
}

std::string buildDwarfElf()
{
    std::string abbrev;
    abbrev.push_back(char(1)); abbrev.push_back(char(0x11)); abbrev.push_back(char(1));
    abbrev.push_back(char(0x03)); abbrev.push_back(char(0x08));
    abbrev.push_back(char(0x10)); abbrev.push_back(char(0x17));
    abbrev.push_back(char(0)); abbrev.push_back(char(0));
    abbrev.push_back(char(2)); abbrev.push_back(char(0x34)); abbrev.push_back(char(0));
    abbrev.push_back(char(0x03)); abbrev.push_back(char(0x08));
    abbrev.push_back(char(0x3a)); abbrev.push_back(char(0x0b));
    abbrev.push_back(char(0x02)); abbrev.push_back(char(0x18));
    abbrev.push_back(char(0)); abbrev.push_back(char(0)); abbrev.push_back(char(0));

    std::string infoBody;
    put16(infoBody, 4); put32(infoBody, 0); infoBody.push_back(char(4));
    infoBody.push_back(char(1)); infoBody += "main.c"; infoBody.push_back('\0');
    put32(infoBody, 0);
    infoBody.push_back(char(2)); infoBody += "g_var"; infoBody.push_back('\0');
    infoBody.push_back(char(1));
    infoBody.push_back(char(5)); infoBody.push_back(char(0x03));
    put32(infoBody, 0x20000000);
    infoBody.push_back(char(0));
    std::string info; put32(info, uint32_t(infoBody.size())); info += infoBody;

    std::string lineProgram;
    lineProgram.push_back(char(0)); lineProgram.push_back(char(5)); lineProgram.push_back(char(2));
    put32(lineProgram, 0x08000010);
    lineProgram.push_back(char(1));
    lineProgram.push_back(char(2)); lineProgram.push_back(char(0x20));
    lineProgram.push_back(char(1));
    lineProgram.push_back(char(0)); lineProgram.push_back(char(1)); lineProgram.push_back(char(1));

    std::string lineHeader;
    lineHeader.push_back(char(1)); lineHeader.push_back(char(1)); lineHeader.push_back(char(1));
    lineHeader.push_back(char(0xfb)); lineHeader.push_back(char(14)); lineHeader.push_back(char(13));
    const char stdlens[] = {0,1,1,1,1,0,0,0,1,0,0,1};
    for (char c : stdlens) lineHeader.push_back(c);
    lineHeader.push_back(char(0)); lineHeader += "main.c"; lineHeader.push_back('\0');
    lineHeader.push_back(char(0)); lineHeader.push_back(char(0)); lineHeader.push_back(char(0));
    lineHeader.push_back(char(0));

    std::string lineBody;
    put16(lineBody, 4); put32(lineBody, uint32_t(lineHeader.size()));
    lineBody += lineHeader; lineBody += lineProgram;
    std::string line; put32(line, uint32_t(lineBody.size())); line += lineBody;

    std::vector<Section> sections = {
        {".text", 1, 6, 0x08000010, std::string(0x30, '\0')},
        {".data", 1, 3, 0x20000000, std::string(0x10, '\0')},
        {".debug_abbrev", 1, 0, 0, abbrev},
        {".debug_info", 1, 0, 0, info},
        {".debug_line", 1, 0, 0, line},
    };
    std::vector<Symbol> symbols = {
        {"main", 0x08000011, 1, 2, 1, 0x20},
        {"g_var", 0x20000000, 2, 1, 0, 4},
    };
    return buildElf(sections, symbols, {});
}

} // namespace

int main()
{
    // 1. parse sample map
    MapInfo info; std::string err;
    CHECK(parseMap(sampleMap(), &info, &err));
    CHECK(info.regions.size() == 2);
    CHECK(info.regions[0].name == "FLASH" && info.regions[0].origin == 0x08000000 && info.regions[0].length == 0x10000 && info.regions[0].attributes == "xr");
    CHECK(info.regions[1].name == "RAM" && info.regions[1].length == 0x4000);
    CHECK(info.inputSections.size() == 8);
    bool foundWrapped=false, foundLoad=false, foundMainSym=false;
    for (const auto &s : info.inputSections) {
        if (s.object == "build/wrapped.o") { foundWrapped=true; CHECK(s.name==".text.long_section_name"); CHECK(s.address==0x08000060); CHECK(s.size==0x08); }
        if (s.name == ".data" && s.object.empty()) { foundLoad=true; CHECK(s.address==0x20000000); CHECK(s.size==0x20); CHECK(s.hasLoadAddress); CHECK(s.loadAddress==0x08000060); }
    }
    CHECK(foundWrapped && foundLoad);
    for (const auto &s : info.symbols) if (s.name=="main") { foundMainSym=true; CHECK(s.address==0x08000010); CHECK(s.object=="build/main.o"); }
    CHECK(foundMainSym);

    // 2. analyze ELF + map
    BuildAnalysis a;
    CHECK(analyze(buildElf(true), sampleMap(), &a, &err));
    CHECK(a.symbols.size() == 6);
    for (const auto &s : a.sections) CHECK(s.name != ".debug_info");
    bool foundMain=false;
    for (const auto &s : a.symbols) if (s.name=="main") { foundMain=true; CHECK(s.address==0x08000010); CHECK(s.size==0x20); CHECK(s.kind==SymbolKind::Text); CHECK(s.file=="main.o"); CHECK(s.objectPath=="build/main.o"); }
    CHECK(foundMain);
    const MemoryRegion *flash = findRegion(a, "FLASH");
    CHECK(flash && flash->used == 0x10+0x40+0x10+0x20 && flash->sectionIndices.size()==3 && flash->loadSectionIndices.size()==1);
    const MemoryRegion *ram = findRegion(a, "RAM");
    CHECK(ram && ram->used == 0x20+0x30 && ram->sectionIndices.size()==2 && ram->loadSectionIndices.empty());
    bool foundData=false;
    for (const auto &s : a.sections) if (s.name==".data") { foundData=true; CHECK(s.hasLoadAddress); CHECK(s.address==0x20000000); CHECK(s.loadAddress==0x08000060); }
    CHECK(foundData);
    const FileSummary *mainFile = findFile(a, "main.o");
    CHECK(mainFile && mainFile->text==0x30 && mainFile->data==0x20 && mainFile->bss==0);
    const FileSummary *helperFile = findFile(a, "helpers.o");
    CHECK(helperFile && helperFile->text==0x10 && helperFile->data==0 && helperFile->bss==0x30);
    const FileSummary *startupFile = findFile(a, "startup.o");
    CHECK(startupFile && startupFile->text==0x10);

    // 3. Keil map parse
    MapInfo kinfo;
    CHECK(parseMap(sampleKeilMap(), &kinfo, &err));
    CHECK(kinfo.regions.size()==2);
    CHECK(kinfo.regions[0].name=="ER_IROM1" && kinfo.regions[0].origin==0x08000000 && kinfo.regions[0].length==0x10000);
    CHECK(kinfo.regions[1].name=="ER_RW_IRAM1" && kinfo.regions[1].origin==0x20000000 && kinfo.regions[1].length==0x3000);
    CHECK(kinfo.inputSections.size()==6);
    CHECK(kinfo.inputSections[1].name==".text.main" && kinfo.inputSections[1].address==0x08000010 && kinfo.inputSections[1].size==0x20 && kinfo.inputSections[1].object=="main.o");
    CHECK(kinfo.inputSections[4].hasLoadAddress && kinfo.inputSections[4].loadAddress==0x08000060);
    CHECK(kinfo.inputSections[5].hasLoadAddress && kinfo.inputSections[5].loadAddress==0x20000020);
    bool kmain=false, kvec=false;
    for (const auto &s : kinfo.symbols) {
        if (s.name=="main") { kmain=true; CHECK(s.address==0x08000010); CHECK(s.size==32); CHECK(s.object=="main.o"); }
        if (s.name=="__Vectors") { kvec=true; CHECK(s.address==0x08000000); CHECK(s.size==16); CHECK(s.object=="startup.o"); }
    }
    CHECK(kmain && kvec);

    // 4. Keil analyze
    BuildAnalysis ka;
    CHECK(analyze(buildElf(true), sampleKeilMap(), &ka, &err));
    flash = findRegion(ka, "ER_IROM1");
    CHECK(flash && flash->used == 0x60+0x20 && flash->loadSectionIndices.size()==1);
    ram = findRegion(ka, "ER_RW_IRAM1");
    CHECK(ram && ram->used == 0x50);
    mainFile = findFile(ka, "main.o"); CHECK(mainFile && mainFile->text==0x30 && mainFile->data==0x20);
    helperFile = findFile(ka, "helpers.o"); CHECK(helperFile && helperFile->text==0x10 && helperFile->bss==0x30);
    startupFile = findFile(ka, "startup.o"); CHECK(startupFile && startupFile->text==0x10);

    // 5. Keil stripped
    BuildAnalysis ks;
    CHECK(analyze(buildElf(false), sampleKeilMap(), &ks, &err));
    CHECK(ks.symbols.size()==5);
    foundMain=false;
    for (const auto &s : ks.symbols) if (s.name=="main") { foundMain=true; CHECK(s.address==0x08000010); CHECK(s.size==32); CHECK(s.file=="main.o"); }
    CHECK(foundMain);
    mainFile = findFile(ks, "main.o"); CHECK(mainFile && mainFile->text==0x20 && mainFile->data==0x20);

    // 6. DWARF without map
    BuildAnalysis da;
    CHECK(analyze(buildDwarfElf(), "", &da, &err));
    bool dMain=false, dVar=false;
    for (const auto &s : da.symbols) {
        if (s.name=="main") { dMain=true; CHECK(s.file=="main.c"); }
        if (s.name=="g_var") { dVar=true; CHECK(s.file=="main.c"); }
    }
    CHECK(dMain && dVar);
    mainFile = findFile(da, "main.c"); CHECK(mainFile && mainFile->text==0x20 && mainFile->data==4 && mainFile->bss==0);

    // 7. infer regions no map
    BuildAnalysis ia;
    CHECK(analyze(buildElf(true), "", &ia, &err));
    CHECK(!ia.warnings.empty());
    flash = findRegion(ia, "FLASH"); CHECK(flash && flash->origin==0x08000000 && flash->length==0x60 && flash->used==0x60);
    ram = findRegion(ia, "RAM"); CHECK(ram && ram->origin==0x20000000 && ram->length==0x50 && ram->used==0x50);
    CHECK(ia.files.size()==1 && ia.files[0].file.empty() && ia.files[0].text==0x50 && ia.files[0].data==0x20 && ia.files[0].bss==0x30);

    // 8. infer load image from ELF segments
    std::vector<Segment> segs(2);
    segs[0].virtualAddress = segs[0].physicalAddress = 0x08000000;
    segs[1].virtualAddress = 0x20000000; segs[1].physicalAddress = 0x08000060;
    std::string elf = buildElf(elfSections(), elfSymbols(), segs);
    constexpr int phHeader = 52;
    constexpr int sectionData = phHeader + 2*32;
    constexpr int dataOffset = 0x10 + 0x40 + 0x10;
    auto set32s = [&elf](int pos, uint32_t v){ set32(elf, size_t(pos), v); };
    set32s(phHeader+4, sectionData);
    set32s(phHeader+16, 0x60);
    set32s(phHeader+20, 0x60);
    set32s(phHeader+32+4, sectionData + dataOffset);
    set32s(phHeader+32+16, 0x20);
    set32s(phHeader+32+20, 0x50);
    BuildAnalysis la;
    CHECK(analyze(elf, "", &la, &err));
    flash = findRegion(la, "FLASH");
    CHECK(flash && flash->origin==0x08000000 && flash->length==0x80 && flash->used==0x80 && flash->loadSectionIndices.size()==1);
    ram = findRegion(la, "RAM");
    CHECK(ram && ram->origin==0x20000000 && ram->length==0x50 && ram->used==0x50);
    foundData=false;
    for (const auto &s : la.sections) if (s.name==".data") { foundData=true; CHECK(s.loadAddress==0x08000060); CHECK(s.address==0x20000000); CHECK(s.hasLoadAddress); }
    CHECK(foundData);

    // 9. stripped map symbols fallback
    const std::string map = "Linker script and memory map\n"
        " .text.main     0x08000010       0x40 build/main.o\n"
        "                0x08000010                main\n"
        "                0x08000030                helper\n";
    BuildAnalysis ma;
    CHECK(analyze(buildElf(false), map, &ma, &err));
    CHECK(ma.symbols.size()==2);
    for (const auto &s : ma.symbols) { CHECK(s.kind==SymbolKind::Text); CHECK(s.file=="main.o"); CHECK(s.size==0); }
    CHECK(findRegion(ma, "FLASH") && findRegion(ma, "RAM"));

    // JSON sanity
    std::string json = toJson(a, "/x/a.elf", "/x/a.map", "1.2.3", false);
    CHECK(json.find("\"schemaVersion\": 1") != std::string::npos);
    CHECK(json.find("\"name\": \"FLASH\"") != std::string::npos);
    std::string compact = toJson(a, "/x/a.elf", "", "1.2.3", true);
    CHECK(compact.find('\n') == std::string::npos);
    CHECK(compact.find("\"map\":null") != std::string::npos);

    std::printf("all pure CLI core checks passed\n");
    return 0;
}
