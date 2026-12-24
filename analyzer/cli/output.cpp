#include "analyzer/cli/output.h"

#include <cmath>
#include <cstdio>
#include <iomanip>
#include <locale>
#include <sstream>

namespace MemCli {
namespace {

std::string trimNumber(double value)
{
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::fixed << std::setprecision(2) << value;
    std::string text = oss.str();
    while (!text.empty() && text.back() == '0')
        text.pop_back();
    if (!text.empty() && text.back() == '.')
        text.pop_back();
    return text;
}

std::string fixed2(double value)
{
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::fixed << std::setprecision(2) << value;
    return oss.str();
}

// 基本 JSON 字符串转义；非法 UTF-8 字节替换为 U+FFFD，保证输出是合法 JSON
void appendJsonString(std::string *out, const std::string &text)
{
    out->push_back('"');
    std::size_t i = 0;
    while (i < text.size()) {
        const unsigned char ch = static_cast<unsigned char>(text[i]);
        if (ch < 0x80) {
            switch (ch) {
            case '"':
                *out += "\\\"";
                break;
            case '\\':
                *out += "\\\\";
                break;
            case '\b':
                *out += "\\b";
                break;
            case '\f':
                *out += "\\f";
                break;
            case '\n':
                *out += "\\n";
                break;
            case '\r':
                *out += "\\r";
                break;
            case '\t':
                *out += "\\t";
                break;
            default:
                if (ch < 0x20) {
                    char buffer[7];
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x", unsigned(ch));
                    *out += buffer;
                } else {
                    out->push_back(char(ch));
                }
                break;
            }
            ++i;
            continue;
        }

        std::size_t length = 0;
        uint32_t codepoint = 0;
        if ((ch & 0xE0) == 0xC0) {
            length = 2;
            codepoint = ch & 0x1F;
        } else if ((ch & 0xF0) == 0xE0) {
            length = 3;
            codepoint = ch & 0x0F;
        } else if ((ch & 0xF8) == 0xF0) {
            length = 4;
            codepoint = ch & 0x07;
        }
        bool valid = length > 0 && i + length <= text.size();
        if (valid) {
            for (std::size_t k = 1; k < length; ++k) {
                const unsigned char next = static_cast<unsigned char>(text[i + k]);
                if ((next & 0xC0) != 0x80) {
                    valid = false;
                    break;
                }
                codepoint = (codepoint << 6) | (next & 0x3F);
            }
        }
        if (valid) {
            if ((length == 2 && codepoint < 0x80)
                || (length == 3 && codepoint < 0x800)
                || (length == 4 && codepoint < 0x10000) || codepoint > 0x10FFFF
                || (codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
                valid = false;
            }
        }
        if (!valid) {
            *out += "\xef\xbf\xbd";
            ++i;
            continue;
        }
        out->append(text, i, length);
        i += length;
    }
    out->push_back('"');
}

class JsonWriter
{
public:
    explicit JsonWriter(bool pretty) : m_pretty(pretty) {}

    void beginObject()
    {
        prefixValue();
        m_out.push_back('{');
        m_first.push_back(true);
        ++m_depth;
    }
    void endObject()
    {
        const bool nonEmpty = !m_first.back();
        m_first.pop_back();
        --m_depth;
        if (m_pretty && nonEmpty) {
            m_out.push_back('\n');
            appendIndent();
        }
        m_out.push_back('}');
    }
    void beginArray()
    {
        prefixValue();
        m_out.push_back('[');
        m_first.push_back(true);
        ++m_depth;
    }
    void endArray()
    {
        const bool nonEmpty = !m_first.back();
        m_first.pop_back();
        --m_depth;
        if (m_pretty && nonEmpty) {
            m_out.push_back('\n');
            appendIndent();
        }
        m_out.push_back(']');
    }
    void key(const std::string &name)
    {
        if (!m_first.back())
            m_out.push_back(',');
        m_first.back() = false;
        if (m_pretty) {
            m_out.push_back('\n');
            appendIndent();
        }
        appendJsonString(&m_out, name);
        m_out += m_pretty ? ": " : ":";
        m_afterKey = true;
    }
    void stringValue(const std::string &value)
    {
        prefixValue();
        appendJsonString(&m_out, value);
    }
    void uintValue(uint64_t value)
    {
        prefixValue();
        m_out += std::to_string(value);
    }
    void intValue(int value)
    {
        prefixValue();
        m_out += std::to_string(value);
    }
    void doubleValue(double value)
    {
        prefixValue();
        if (!std::isfinite(value)) {
            m_out += "null";
            return;
        }
        std::ostringstream oss;
        oss.imbue(std::locale::classic());
        oss << std::setprecision(15) << value;
        m_out += oss.str();
    }
    void nullValue()
    {
        prefixValue();
        m_out += "null";
    }

    std::string result() const { return m_out; }

private:
    void appendIndent()
    {
        m_out.append(std::size_t(m_depth) * 4, ' ');
    }
    void prefixValue()
    {
        if (m_afterKey) {
            m_afterKey = false;
            return;
        }
        if (!m_first.empty()) {
            if (!m_first.back())
                m_out.push_back(',');
            m_first.back() = false;
            if (m_pretty) {
                m_out.push_back('\n');
                appendIndent();
            }
        }
    }

    bool m_pretty = false;
    bool m_afterKey = false;
    int m_depth = 0;
    std::vector<bool> m_first;
    std::string m_out;
};

void writeIntArray(JsonWriter *writer, const std::vector<int> &values)
{
    writer->beginArray();
    for (int value : values)
        writer->intValue(value);
    writer->endArray();
}

std::string padRight(const std::string &text, std::size_t width)
{
    if (text.size() >= width)
        return text;
    return text + std::string(width - text.size(), ' ');
}

void appendSectionLine(std::vector<std::string> *lines, const BuildSection &section,
                       uint32_t address, bool loadImageRow)
{
    std::string line = "  ";
    line += padRight(section.name, 28);
    line += ' ';
    line += padRight(formatAddress(address), 12);
    line += ' ';
    line += padRight(formatSize(section.size), 10);
    if (loadImageRow) {
        line += "(load image; executes at " + formatAddress(section.address) + ")";
    } else if (section.hasLoadAddress && section.loadAddress != section.address) {
        line += "(load image at " + formatAddress(section.loadAddress) + ")";
    }
    lines->push_back(std::move(line));
}

} // namespace

std::string formatSize(uint64_t bytes)
{
    constexpr double kKb = 1024.0;
    constexpr double kMb = kKb * 1024.0;
    constexpr double kGb = kMb * 1024.0;
    if (double(bytes) < kKb)
        return std::to_string(bytes) + " B";
    if (double(bytes) < kMb)
        return trimNumber(double(bytes) / kKb) + " KB";
    if (double(bytes) < kGb)
        return trimNumber(double(bytes) / kMb) + " MB";
    return trimNumber(double(bytes) / kGb) + " GB";
}

std::string formatAddress(uint32_t address)
{
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "0x%08x", unsigned(address));
    return buffer;
}

std::string kindToString(SymbolKind kind)
{
    switch (kind) {
    case SymbolKind::Text:
        return "text";
    case SymbolKind::Data:
        return "data";
    case SymbolKind::Bss:
        return "bss";
    }
    return "text";
}

std::string toJson(const BuildAnalysis &analysis, const std::string &elfPath,
                   const std::string &mapPath, const std::string &toolVersion, bool compact)
{
    JsonWriter writer(!compact);
    writer.beginObject();
    writer.key("schemaVersion");
    writer.intValue(1);
    writer.key("tool");
    writer.stringValue("rts-mem-analyzer");
    writer.key("version");
    writer.stringValue(toolVersion);
    writer.key("elf");
    writer.stringValue(elfPath);
    writer.key("map");
    if (mapPath.empty())
        writer.nullValue();
    else
        writer.stringValue(mapPath);

    writer.key("summary");
    writer.beginObject();
    writer.key("regions");
    writer.uintValue(analysis.regions.size());
    writer.key("sections");
    writer.uintValue(analysis.sections.size());
    writer.key("symbols");
    writer.uintValue(analysis.symbols.size());
    writer.key("files");
    writer.uintValue(analysis.files.size());
    writer.endObject();

    writer.key("warnings");
    writer.beginArray();
    for (const std::string &warning : analysis.warnings)
        writer.stringValue(warning);
    writer.endArray();

    writer.key("regions");
    writer.beginArray();
    for (const MemoryRegion &region : analysis.regions) {
        const uint64_t freeBytes =
                region.length > region.used ? region.length - region.used : 0;
        const double percent = region.length > 0
                ? double(region.used) * 100.0 / double(region.length)
                : 0.0;
        writer.beginObject();
        writer.key("name");
        writer.stringValue(region.name);
        writer.key("origin");
        writer.stringValue(formatAddress(region.origin));
        writer.key("originValue");
        writer.uintValue(region.origin);
        writer.key("length");
        writer.uintValue(region.length);
        writer.key("used");
        writer.uintValue(region.used);
        writer.key("free");
        writer.uintValue(freeBytes);
        writer.key("usagePercent");
        writer.doubleValue(percent);
        writer.key("attributes");
        writer.stringValue(region.attributes);
        writer.key("sectionIndices");
        writeIntArray(&writer, region.sectionIndices);
        writer.key("loadSectionIndices");
        writeIntArray(&writer, region.loadSectionIndices);
        writer.endObject();
    }
    writer.endArray();

    writer.key("sections");
    writer.beginArray();
    for (int i = 0; i < int(analysis.sections.size()); ++i) {
        const BuildSection &section = analysis.sections[std::size_t(i)];
        writer.beginObject();
        writer.key("index");
        writer.intValue(i);
        writer.key("name");
        writer.stringValue(section.name);
        writer.key("address");
        writer.stringValue(formatAddress(section.address));
        writer.key("addressValue");
        writer.uintValue(section.address);
        writer.key("size");
        writer.uintValue(section.size);
        writer.key("loadAddress");
        if (section.hasLoadAddress)
            writer.stringValue(formatAddress(section.loadAddress));
        else
            writer.nullValue();
        writer.key("loadAddressValue");
        if (section.hasLoadAddress)
            writer.uintValue(section.loadAddress);
        else
            writer.nullValue();
        writer.key("region");
        writer.stringValue(section.region);
        writer.key("kind");
        writer.stringValue(kindToString(section.kind));
        writer.key("elfType");
        writer.uintValue(section.elfType);
        writer.key("flags");
        writer.uintValue(section.flags);
        writer.key("symbolIndices");
        writeIntArray(&writer, section.symbolIndices);
        writer.endObject();
    }
    writer.endArray();

    writer.key("symbols");
    writer.beginArray();
    for (int i = 0; i < int(analysis.symbols.size()); ++i) {
        const BuildSymbol &symbol = analysis.symbols[std::size_t(i)];
        writer.beginObject();
        writer.key("index");
        writer.intValue(i);
        writer.key("name");
        writer.stringValue(symbol.name);
        writer.key("address");
        writer.stringValue(formatAddress(symbol.address));
        writer.key("addressValue");
        writer.uintValue(symbol.address);
        writer.key("size");
        writer.uintValue(symbol.size);
        writer.key("kind");
        writer.stringValue(kindToString(symbol.kind));
        writer.key("section");
        writer.stringValue(symbol.section);
        writer.key("file");
        writer.stringValue(symbol.file);
        writer.key("objectPath");
        writer.stringValue(symbol.objectPath);
        writer.key("type");
        writer.uintValue(symbol.type);
        writer.key("binding");
        writer.uintValue(symbol.binding);
        writer.endObject();
    }
    writer.endArray();

    writer.key("files");
    writer.beginArray();
    for (const FileSummary &file : analysis.files) {
        writer.beginObject();
        writer.key("file");
        writer.stringValue(file.file);
        writer.key("objectPath");
        writer.stringValue(file.objectPath);
        writer.key("text");
        writer.uintValue(file.text);
        writer.key("data");
        writer.uintValue(file.data);
        writer.key("bss");
        writer.uintValue(file.bss);
        writer.key("total");
        writer.uintValue(file.text + file.data + file.bss);
        writer.key("symbolIndices");
        writeIntArray(&writer, file.symbolIndices);
        writer.endObject();
    }
    writer.endArray();

    writer.endObject();
    return writer.result();
}

std::string toText(const BuildAnalysis &analysis, const std::string &elfPath,
                   const std::string &mapPath, const std::string &toolVersion,
                   const std::string &view)
{
    const bool showLayout = view == "all" || view == "layout";
    const bool showFiles = view == "all" || view == "files";

    std::vector<std::string> lines;
    lines.push_back("rts-mem-analyzer " + toolVersion);
    lines.push_back("ELF: " + elfPath);
    lines.push_back("MAP: " + (mapPath.empty() ? std::string("(none)") : mapPath));
    lines.push_back("");

    if (showLayout) {
        lines.push_back("Memory Layout");
        lines.push_back("=============");
        for (const MemoryRegion &region : analysis.regions) {
            const uint64_t freeBytes =
                    region.length > region.used ? region.length - region.used : 0;
            const double percent = region.length > 0
                    ? double(region.used) * 100.0 / double(region.length)
                    : 0.0;
            std::string row = padRight(region.name, 16);
            row += ' ';
            row += padRight(formatAddress(region.origin), 12);
            row += " size " + formatSize(region.length);
            row += "  used " + formatSize(region.used);
            row += "  free " + formatSize(freeBytes);
            row += "  usage " + fixed2(percent) + "%";
            if (!region.attributes.empty())
                row += "  attrs " + region.attributes;
            lines.push_back(std::move(row));

            for (int sectionIndex : region.sectionIndices) {
                if (sectionIndex < 0 || sectionIndex >= int(analysis.sections.size()))
                    continue;
                const BuildSection &section = analysis.sections[std::size_t(sectionIndex)];
                appendSectionLine(&lines, section, section.address, false);
            }
            for (int sectionIndex : region.loadSectionIndices) {
                if (sectionIndex < 0 || sectionIndex >= int(analysis.sections.size()))
                    continue;
                const BuildSection &section = analysis.sections[std::size_t(sectionIndex)];
                appendSectionLine(&lines, section, section.loadAddress, true);
            }
        }
        lines.push_back("");
    }

    if (showFiles) {
        lines.push_back("Files");
        lines.push_back("=====");
        for (const FileSummary &file : analysis.files) {
            const std::string name = file.file.empty() ? std::string("(unknown)") : file.file;
            std::string row = "  " + padRight(name, 32);
            row += " text " + formatSize(file.text);
            row += "  data " + formatSize(file.data);
            row += "  bss " + formatSize(file.bss);
            row += "  total " + formatSize(file.text + file.data + file.bss);
            lines.push_back(std::move(row));
        }
        lines.push_back("");
    }

    if (!analysis.warnings.empty()) {
        lines.push_back("Warnings");
        lines.push_back("========");
        for (const std::string &warning : analysis.warnings)
            lines.push_back("- " + warning);
        lines.push_back("");
    }

    while (!lines.empty() && lines.back().empty())
        lines.pop_back();
    std::string out;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (i > 0)
            out.push_back('\n');
        out += lines[i];
    }
    out.push_back('\n');
    return out;
}

} // namespace MemCli
