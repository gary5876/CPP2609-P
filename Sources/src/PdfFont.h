// PDF 글꼴: 문자 코드 -> 유니코드, 글자 너비
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "PdfFile.h"

namespace hanseek {

// ToUnicode CMap과 내장 Encoding CMap
class PdfCMap {
public:
    void parse(const std::vector<unsigned char>& data);
    bool empty() const { return chars_.empty() && ranges_.empty(); }
    bool hasCodeSpaces() const { return !spaces_.empty(); }
    // 코드의 유니코드 문자열(UTF-8). 없으면 false
    bool lookup(std::uint32_t code, std::string& out) const;
    // pos 위치 코드의 바이트 수
    std::size_t codeLength(const std::string& s, std::size_t pos) const;
    // 코드 -> CID (Encoding CMap). 없으면 코드 그대로
    std::uint32_t cid(std::uint32_t code) const;

private:
    struct Range {
        std::uint32_t low, high;
        std::string base;  // UTF-16BE
    };
    struct CodeSpace {
        std::size_t bytes;
        std::uint32_t low, high;
    };
    struct CidRange {
        std::uint32_t low, high, cid;
    };
    std::unordered_map<std::uint32_t, std::string> chars_;  // 코드 -> UTF-8
    std::vector<Range> ranges_;
    std::vector<CodeSpace> spaces_;
    std::vector<CidRange> cids_;
};

struct PdfGlyph {
    std::string text;    // UTF-8, 알 수 없으면 빈 문자열
    double width = 0;    // 글자 크기 1 기준
    bool space = false;  // 한 바이트 공백 (단어 간격 적용 대상)
};

class PdfFont {
public:
    PdfFont(PdfFile& file, const PdfObject& font);
    std::vector<PdfGlyph> decode(const std::string& bytes) const;

private:
    enum class Coding { kIdentity, kUtf16, kCp949, kEmbedded };  // Type0 문자 코드 체계

    void loadSimple(PdfFile& file, const PdfObject& font);
    void loadComposite(PdfFile& file, const PdfObject& font);
    std::string fallbackText(std::uint32_t code, std::size_t length) const;

    bool composite_ = false;
    Coding coding_ = Coding::kIdentity;
    PdfCMap toUnicode_, encoding_;
    std::array<std::string, 256> simple_;  // 한 바이트 글꼴의 글자
    std::array<double, 256> simpleWidth_;
    std::unordered_map<std::uint32_t, double> cidWidth_;
    double defaultWidth_ = 1.0;
};

// 글리프 이름 -> UTF-8 ("eacute", "uniAC00" 등). 모르면 빈 문자열
std::string glyphNameToUtf8(const std::string& name);

}  // namespace hanseek
