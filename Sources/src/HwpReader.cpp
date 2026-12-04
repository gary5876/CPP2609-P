#include <algorithm>
#include <cstdint>
#include <cstring>

#include "CfbReader.h"
#include "Crypto.h"
#include "Readers.h"
#include "Utf.h"
#include "miniz.h"

namespace hanseek {

namespace {

const int kTagParaText = 67;  // HWPTAG_BEGIN(16) + 51

// deflate로 저장된 섹션을 푼다. HWP는 zlib 헤더가 없는 raw deflate를 쓴다.
std::vector<unsigned char> inflateRaw(const std::vector<unsigned char>& in) {
    std::size_t outLen = 0;
    void* p = tinfl_decompress_mem_to_heap(in.data(), in.size(), &outLen, 0);
    if (p == nullptr) throw ReadError("HWP: 본문 스트림의 deflate를 풀지 못했습니다");
    std::vector<unsigned char> out(static_cast<unsigned char*>(p), static_cast<unsigned char*>(p) + outLen);
    mz_free(p);
    return out;
}

const int kTagDistributeData = 28;  // HWPTAG_BEGIN(16) + 12

// 배포용 문서: 첫 레코드(256바이트)를 MSVC rand()로 풀어 AES-128 키를 얻고 나머지를 ECB로 복호화
std::vector<unsigned char> decryptDistribution(const std::vector<unsigned char>& stream) {
    if (stream.size() < 260) throw ReadError("배포용 문서: 섹션이 너무 짧습니다");
    std::uint32_t header;
    std::memcpy(&header, stream.data(), 4);
    if ((header & 0x3FF) != kTagDistributeData || ((header >> 20) & 0xFFF) != 256) {
        throw ReadError("배포용 문서: 배포 정보 레코드가 없습니다");
    }
    std::vector<unsigned char> data(stream.begin() + 4, stream.begin() + 260);
    std::uint32_t seed = data[0] | (data[1] << 8) | (data[2] << 16) | (static_cast<std::uint32_t>(data[3]) << 24);
    std::uint32_t state = seed;
    auto rand = [&state] {
        state = state * 214013u + 2531011u;
        return (state >> 16) & 0x7FFF;
    };
    unsigned char key = 0;
    int left = 0;
    for (std::size_t i = 0; i < data.size(); ++i) {
        if (left == 0) {
            key = static_cast<unsigned char>(rand() & 0xFF);
            left = static_cast<int>(rand() & 0xF) + 1;
        }
        if (i >= 4) data[i] ^= key;
        --left;
    }
    std::size_t offset = 4 + (seed & 0xF);
    Bytes aesKey(data.begin() + static_cast<std::ptrdiff_t>(offset), data.begin() + static_cast<std::ptrdiff_t>(offset + 16));
    return aesEcbDecrypt(aesKey, Bytes(stream.begin() + 260, stream.end()));
}

int sectionNumber(const std::string& path) {
    // "BodyText/Section12" -> 12
    std::size_t pos = path.find("Section");
    if (pos == std::string::npos) return -1;
    try {
        return std::stoi(path.substr(pos + 7));
    } catch (...) {
        return -1;
    }
}

}  // namespace

std::string HwpReader::decodeParaText(const unsigned char* data, std::size_t length) {
    std::string out;
    std::size_t n = length / 2;
    std::size_t i = 0;
    while (i < n) {
        char32_t ch = data[2 * i] | (data[2 * i + 1] << 8);
        if (ch < 32) {
            // 제어 문자: 한 글자짜리(char)와 8글자 묶음(inline, extended)이 있다.
            bool single = (ch == 0 || ch == 10 || ch == 13 || (ch >= 24 && ch <= 31));
            if (ch == 10 || ch == 30 || ch == 31) out += ' ';  // 줄바꿈, 묶음 빈칸, 고정폭 빈칸
            if (ch == 9) out += ' ';                           // 탭
            i += single ? 1 : 8;
            continue;
        }
        if (ch >= 0xD800 && ch <= 0xDBFF && i + 1 < n) {
            char32_t lo = data[2 * (i + 1)] | (data[2 * (i + 1) + 1] << 8);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                appendUtf8(out, 0x10000 + ((ch - 0xD800) << 10) + (lo - 0xDC00));
                i += 2;
                continue;
            }
        }
        appendUtf8(out, ch);
        ++i;
    }
    return out;
}

void HwpReader::parseSection(const std::vector<unsigned char>& records, Document& doc) {
    // 레코드 헤더 4바이트: 태그 10비트, 레벨 10비트, 크기 12비트 (0xFFF면 뒤 4바이트가 크기)
    std::size_t pos = 0;
    while (pos + 4 <= records.size()) {
        std::uint32_t header;
        std::memcpy(&header, records.data() + pos, 4);
        pos += 4;
        int tag = header & 0x3FF;
        std::uint32_t size = (header >> 20) & 0xFFF;
        if (size == 0xFFF) {
            if (pos + 4 > records.size()) break;
            std::memcpy(&size, records.data() + pos, 4);
            pos += 4;
        }
        if (pos + size > records.size()) break;  // 잘린 레코드
        if (tag == kTagParaText) {
            addParagraph(doc, decodeParaText(records.data() + pos, size));
        }
        pos += size;
    }
}

Document HwpReader::parse(const std::filesystem::path& file, std::vector<unsigned char> bytes) const {
    CfbReader cfb(std::move(bytes));
    if (!cfb.hasStream("FileHeader")) throw ReadError("HWP: FileHeader가 없습니다");
    std::vector<unsigned char> header = cfb.readStream("FileHeader");
    if (header.size() < 40 || std::memcmp(header.data(), "HWP Document File", 17) != 0) {
        throw ReadError("HWP 5.x 문서가 아닙니다");
    }
    std::uint32_t flags;
    std::memcpy(&flags, header.data() + 36, 4);
    bool compressed = flags & 0x1;
    if (flags & 0x2) throw ReadError("암호가 걸린 문서입니다");
    bool distribution = flags & 0x4;  // 본문이 ViewText 아래 암호화되어 있음
    const std::string prefix = distribution ? "ViewText/Section" : "BodyText/Section";

    std::vector<std::string> sections;
    for (const std::string& p : cfb.streamPaths()) {
        if (p.rfind(prefix, 0) == 0) sections.push_back(p);
    }
    std::sort(sections.begin(), sections.end(), [](const std::string& a, const std::string& b) {
        return sectionNumber(a) < sectionNumber(b);
    });
    if (sections.empty()) throw ReadError("HWP: 본문 섹션이 없습니다");

    Document doc;
    doc.path = pathToUtf8(file);
    doc.format = format();
    for (const std::string& s : sections) {
        std::vector<unsigned char> raw = cfb.readStream(s);
        if (distribution) raw = decryptDistribution(raw);
        parseSection(compressed ? inflateRaw(raw) : raw, doc);
    }
    return doc;
}

}  // namespace hanseek
