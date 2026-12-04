#include "Utf.h"

namespace hanseek {

void appendUtf8(std::string& out, char32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x110000) {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        appendUtf8(out, 0xFFFD);
    }
}

std::u32string utf8ToU32(const std::string& s) {
    std::u32string out;
    out.reserve(s.size());
    std::size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        char32_t cp = 0;
        int extra = 0;
        if (c < 0x80) {
            cp = c;
        } else if ((c & 0xE0) == 0xC0) {
            cp = c & 0x1F;
            extra = 1;
        } else if ((c & 0xF0) == 0xE0) {
            cp = c & 0x0F;
            extra = 2;
        } else if ((c & 0xF8) == 0xF0) {
            cp = c & 0x07;
            extra = 3;
        } else {
            out += 0xFFFD;
            ++i;
            continue;
        }
        if (i + extra >= s.size()) {  // 문자열 끝에서 잘린 글자
            out += 0xFFFD;
            break;
        }
        bool ok = true;
        for (int k = 1; k <= extra; ++k) {
            unsigned char cc = static_cast<unsigned char>(s[i + k]);
            if ((cc & 0xC0) != 0x80) {
                ok = false;
                break;
            }
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (!ok) {
            out += 0xFFFD;
            ++i;
            continue;
        }
        out += cp;
        i += extra + 1;
    }
    return out;
}

std::string u32ToUtf8(const std::u32string& s) {
    std::string out;
    out.reserve(s.size() * 3);
    for (char32_t cp : s) appendUtf8(out, cp);
    return out;
}

std::string utf16leToUtf8(const std::uint8_t* data, std::size_t byteLength) {
    std::string out;
    std::size_t n = byteLength / 2;
    for (std::size_t i = 0; i < n; ++i) {
        char32_t u = data[2 * i] | (data[2 * i + 1] << 8);
        if (u >= 0xD800 && u <= 0xDBFF && i + 1 < n) {
            char32_t lo = data[2 * (i + 1)] | (data[2 * (i + 1) + 1] << 8);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                ++i;
            }
        }
        appendUtf8(out, u);
    }
    return out;
}

bool isValidUtf8(const std::string& s) {
    for (std::size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        std::size_t extra = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 4;
        if (extra == 4 || i + extra >= s.size() + (extra == 0)) return false;
        char32_t cp = extra == 0 ? c : c & (0x3F >> extra);
        for (std::size_t k = 1; k <= extra; ++k) {
            unsigned char cc = static_cast<unsigned char>(s[i + k]);
            if ((cc & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cc & 0x3F);
        }
        const char32_t smallest[] = {0, 0x80, 0x800, 0x10000};
        if (cp < smallest[extra] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += extra + 1;
    }
    return true;
}

namespace {

const std::uint16_t kCp949[126][190] = {
#include "Cp949Table.inc"
};

}  // namespace

char32_t cp949Char(unsigned char lead, unsigned char trail) {
    if (lead < 0x81 || lead > 0xFE || trail < 0x41 || trail > 0xFE) return 0;
    return kCp949[lead - 0x81][trail - 0x41];
}

std::string cp949ToUtf8(const std::string& s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            out += s[i];
            continue;
        }
        char32_t cp = i + 1 < s.size() ? cp949Char(c, static_cast<unsigned char>(s[i + 1])) : 0;
        appendUtf8(out, cp == 0 ? 0xFFFD : cp);
        if (cp != 0) ++i;
    }
    return out;
}

std::string composeHangul(const std::string& s) {
    // 첫가끝 자모(U+1100~U+11FF)는 UTF-8에서 E1 84~E1 87로 시작
    bool found = false;
    for (std::size_t i = 0; i + 1 < s.size() && !found; ++i) {
        unsigned char b = static_cast<unsigned char>(s[i + 1]);
        found = static_cast<unsigned char>(s[i]) == 0xE1 && b >= 0x84 && b <= 0x87;
    }
    if (!found) return s;
    std::u32string in = utf8ToU32(s), out;
    for (std::size_t i = 0; i < in.size(); ++i) {
        char32_t c = in[i];
        if (!out.empty()) {
            char32_t& last = out.back();
            if (last >= 0x1100 && last <= 0x1112 && c >= 0x1161 && c <= 0x1175) {  // 초성 + 중성
                last = 0xAC00 + ((last - 0x1100) * 21 + (c - 0x1161)) * 28;
                continue;
            }
            bool noFinal = last >= 0xAC00 && last <= 0xD7A3 && (last - 0xAC00) % 28 == 0;
            if (noFinal && c >= 0x11A8 && c <= 0x11C2) {  // + 종성
                last += c - 0x11A7;
                continue;
            }
        }
        out += c;
    }
    return u32ToUtf8(out);
}

std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string pathToUtf8(const std::filesystem::path& p) {
    return p.u8string();
}

std::filesystem::path utf8ToPath(const std::string& s) {
    return std::filesystem::u8path(s);
}

}  // namespace hanseek
