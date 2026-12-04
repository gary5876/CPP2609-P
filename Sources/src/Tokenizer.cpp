#include "Tokenizer.h"

#include <algorithm>

#include "Utf.h"

namespace hanseek {

bool isCjk(char32_t cp) {
    return (cp >= 0xAC00 && cp <= 0xD7A3) ||  // 한글 음절
           (cp >= 0x1100 && cp <= 0x11FF) ||  // 한글 자모
           (cp >= 0x3130 && cp <= 0x318F) ||  // 호환 자모
           (cp >= 0x4E00 && cp <= 0x9FFF) ||  // 한자
           (cp >= 0x3040 && cp <= 0x30FF);    // 가나
}

namespace {

bool isWordChar(char32_t cp) {
    return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || (cp >= '0' && cp <= '9') ||
           (cp >= 0xC0 && cp <= 0x24F && cp != 0xD7 && cp != 0xF7);  // 라틴 확장 문자
}

char32_t lower(char32_t cp) {
    return (cp >= 'A' && cp <= 'Z') ? cp - 'A' + 'a' : cp;
}

}  // namespace

std::vector<std::string> tokenize(const std::string& text) {
    // 글자마다 (코드포인트, 시작 바이트) 해석 후 원문 바이트를 그대로 잘라 토큰 생성
    std::vector<std::string> tokens;
    std::vector<std::size_t> starts;  // 현재 한글 구간의 글자 시작 위치
    std::string word;
    auto flushCjk = [&](std::size_t end) {
        if (starts.size() == 1) tokens.emplace_back(text, starts[0], end - starts[0]);
        for (std::size_t k = 0; k + 1 < starts.size(); ++k) {
            std::size_t to = k + 2 < starts.size() ? starts[k + 2] : end;
            tokens.emplace_back(text, starts[k], to - starts[k]);
        }
        starts.clear();
    };
    auto flushWord = [&] {
        if (!word.empty()) tokens.push_back(std::move(word));
        word.clear();
    };
    std::size_t i = 0;
    while (i < text.size()) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        std::size_t len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
        if (i + len > text.size()) len = 1;
        char32_t cp = len == 1 ? c : c & (0x7F >> len);
        for (std::size_t k = 1; k < len; ++k) cp = (cp << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
        if (isCjk(cp)) {
            flushWord();
            starts.push_back(i);
        } else {
            flushCjk(i);
            if (isWordChar(cp)) {
                if (len == 1) word += static_cast<char>(lower(cp));
                else word.append(text, i, len);
            } else {
                flushWord();
            }
        }
        i += len;
    }
    flushCjk(text.size());
    flushWord();
    return tokens;
}

std::vector<std::string> uniqueTokens(const std::string& text) {
    std::vector<std::string> t = tokenize(text);
    std::sort(t.begin(), t.end());
    t.erase(std::unique(t.begin(), t.end()), t.end());
    return t;
}

}  // namespace hanseek
