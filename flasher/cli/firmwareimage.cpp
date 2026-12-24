#include "flasher/cli/firmwareimage.h"

#include "flasher/cli/elf32.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace FlasherCli {
namespace FirmwareImage {
namespace {

bool readFile(const std::string &path, std::string *data, std::string *error)
{
    errno = 0;
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file) {
        if (error)
            *error = "Cannot open " + path + ": " + std::strerror(errno);
        return false;
    }
    std::string contents;
    char buffer[65536];
    while (file) {
        file.read(buffer, sizeof(buffer));
        contents.append(buffer, std::size_t(file.gcount()));
    }
    if (!file.eof()) {
        if (error)
            *error = "Cannot read " + path + ": " + std::strerror(errno);
        return false;
    }
    *data = std::move(contents);
    return true;
}

std::string lowerSuffix(const std::string &path)
{
    std::string suffix = std::filesystem::u8path(path).extension().u8string();
    if (!suffix.empty() && suffix.front() == '.')
        suffix.erase(suffix.begin());
    for (char &ch : suffix) {
        if (ch >= 'A' && ch <= 'Z')
            ch = char(ch - 'A' + 'a');
    }
    return suffix;
}

int hexDigit(char ch)
{
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    if (ch >= 'a' && ch <= 'f')
        return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
    return -1;
}

bool decodeHex(const std::string &text, std::string *out)
{
    if (text.size() % 2 != 0)
        return false;
    std::string result;
    result.reserve(text.size() / 2);
    for (std::size_t i = 0; i < text.size(); i += 2) {
        const int hi = hexDigit(text[i]);
        const int lo = hexDigit(text[i + 1]);
        if (hi < 0 || lo < 0)
            return false;
        result.push_back(char((hi << 4) | lo));
    }
    *out = std::move(result);
    return true;
}

std::string trim(const std::string &text)
{
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '\t'
                           || text[begin] == '\r' || text[begin] == '\n')) {
        ++begin;
    }
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t'
                           || text[end - 1] == '\r' || text[end - 1] == '\n')) {
        --end;
    }
    return text.substr(begin, end - begin);
}

} // namespace

bool load(const std::string &path, uint32_t binAddress,
          std::vector<FirmwareSegment> *out, std::string *error)
{
    std::string bytes;
    if (!readFile(path, &bytes, error))
        return false;
    const std::string suffix = lowerSuffix(path);

    std::vector<FirmwareSegment> segments;
    if (suffix == "hex") {
        if (!parseIntelHex(bytes, &segments, error))
            return false;
    } else if (suffix == "elf" || suffix == "axf") {
        if (!parseElf(bytes, &segments, error))
            return false;
    } else {
        segments.push_back({binAddress, bytes});
    }

    segments = normalized(std::move(segments));
    if (segments.empty() || totalSize(segments) == 0) {
        if (error)
            *error = "Firmware file is empty";
        return false;
    }
    *out = std::move(segments);
    return true;
}

bool parseIntelHex(const std::string &text, std::vector<FirmwareSegment> *out,
                   std::string *error)
{
    auto fail = [error](int lineNumber, const std::string &message) {
        if (error)
            *error = "Intel HEX line " + std::to_string(lineNumber) + ": " + message;
        return false;
    };

    std::vector<FirmwareSegment> segments;
    uint32_t upper = 0; // 扩展段/线性地址
    bool ended = false;
    int lineNumber = 0;

    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t newline = text.find('\n', start);
        if (newline == std::string::npos)
            newline = text.size();
        const std::string rawLine = text.substr(start, newline - start);
        start = newline + 1;
        ++lineNumber;

        const std::string line = trim(rawLine);
        if (line.empty()) {
            if (newline == text.size())
                break;
            continue;
        }
        if (line[0] != ':')
            return fail(lineNumber, "missing ':'");

        std::string bin;
        if (!decodeHex(line.substr(1), &bin) || bin.size() < 5)
            return fail(lineNumber, "malformed record");

        const int length = uint8_t(bin[0]);
        const uint32_t offset = (uint32_t(uint8_t(bin[1])) << 8) | uint8_t(bin[2]);
        const int type = uint8_t(bin[3]);
        if (bin.size() != std::size_t(length) + 5)
            return fail(lineNumber, "length mismatch");

        uint8_t sum = 0;
        for (char c : bin)
            sum = uint8_t(sum + uint8_t(c));
        if (sum != 0)
            return fail(lineNumber, "checksum error");

        const std::string payload = bin.substr(4, std::size_t(length));
        switch (type) {
        case 0x00: {
            const uint32_t address = upper + offset;
            if (!segments.empty()
                && uint64_t(segments.back().address) + segments.back().data.size() == address) {
                segments.back().data.append(payload);
            } else {
                segments.push_back({address, payload});
            }
            break;
        }
        case 0x01:
            ended = true;
            break;
        case 0x02:
        case 0x04:
            if (length != 2)
                return fail(lineNumber, "bad address record");
            upper = ((uint32_t(uint8_t(payload[0])) << 8) | uint8_t(payload[1]))
                    << (type == 0x02 ? 4 : 16);
            break;
        default: // 03/05 是入口地址，烧录用不到
            break;
        }
        if (ended || newline == text.size())
            break;
    }

    if (!ended)
        return fail(lineNumber, "missing end-of-file record");
    *out = std::move(segments);
    return true;
}

bool parseElf(const std::string &bytes, std::vector<FirmwareSegment> *out,
              std::string *error)
{
    Elf32 elf;
    if (!Elf32::parse(bytes, &elf, error))
        return false;

    std::vector<FirmwareSegment> segments;
    for (const ElfSegment &seg : elf.segments) {
        if (seg.type != ElfSegment::kTypeLoad || seg.fileSize == 0)
            continue;
        const uint64_t end = uint64_t(seg.offset) + seg.fileSize;
        if (end > elf.data.size() || seg.offset > elf.data.size())
            continue;
        segments.push_back({seg.physicalAddress,
                            elf.data.substr(seg.offset, seg.fileSize)});
    }
    if (segments.empty()) {
        if (error)
            *error = "ELF file has no loadable segments";
        return false;
    }
    *out = std::move(segments);
    return true;
}

std::vector<FirmwareSegment> normalized(std::vector<FirmwareSegment> segments)
{
    segments.erase(std::remove_if(segments.begin(), segments.end(),
                                  [](const FirmwareSegment &s) { return s.data.empty(); }),
                   segments.end());
    std::stable_sort(segments.begin(), segments.end(),
                     [](const FirmwareSegment &a, const FirmwareSegment &b) {
                         return a.address < b.address;
                     });

    std::vector<FirmwareSegment> merged;
    for (const FirmwareSegment &segment : segments) {
        if (!merged.empty()
            && uint64_t(merged.back().address) + merged.back().data.size() == segment.address)
            merged.back().data.append(segment.data);
        else
            merged.push_back(segment);
    }
    return merged;
}

uint64_t totalSize(const std::vector<FirmwareSegment> &segments)
{
    uint64_t total = 0;
    for (const FirmwareSegment &segment : segments)
        total += uint64_t(segment.data.size());
    return total;
}

} // namespace FirmwareImage
} // namespace FlasherCli
