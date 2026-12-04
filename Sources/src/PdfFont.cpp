#include "PdfFont.h"

#include <algorithm>
#include <cstring>

#include "Utf.h"

namespace hanseek {

namespace {

struct GlyphName {
    const char* name;
    std::uint16_t code;
};

#include "PdfGlyphs.inc"

std::uint32_t toCode(const std::string& s) {
    std::uint32_t v = 0;
    for (unsigned char c : s) v = (v << 8) | c;
    return v;
}

std::string utf16beToUtf8(const std::string& s) {
    std::string swapped;
    for (std::size_t i = 0; i + 1 < s.size(); i += 2) {
        swapped += s[i + 1];
        swapped += s[i];
    }
    return utf16leToUtf8(reinterpret_cast<const std::uint8_t*>(swapped.data()), swapped.size());
}

std::string utf8(char32_t cp) {
    std::string s;
    appendUtf8(s, cp);
    return s;
}

bool startsWith(const std::string& s, const char* prefix) { return s.compare(0, std::strlen(prefix), prefix) == 0; }

}  // namespace

std::string glyphNameToUtf8(const std::string& full) {
    std::string name = full.substr(0, full.find('.'));  // "a.alt" -> "a"
    const GlyphName* end = kGlyphNames + sizeof(kGlyphNames) / sizeof(kGlyphNames[0]);
    const GlyphName* it = std::lower_bound(kGlyphNames, end, name,
                                           [](const GlyphName& g, const std::string& n) { return n.compare(g.name) > 0; });
    if (it != end && name == it->name) return utf8(it->code);
    std::string hex;
    if (startsWith(name, "uni") && name.size() >= 7) hex = name.substr(3, 4);
    else if (startsWith(name, "u") && name.size() >= 5 && name.size() <= 7) hex = name.substr(1);
    if (hex.empty() || hex.find_first_not_of("0123456789ABCDEFabcdef") != std::string::npos) return "";
    return utf8(static_cast<char32_t>(std::stoul(hex, nullptr, 16)));
}

// ---------------- PdfCMap ----------------

void PdfCMap::parse(const std::vector<unsigned char>& data) {
    PdfLexer lex(data.data(), data.size());
    std::vector<PdfObject> stack;
    while (!lex.atEnd()) {
        std::size_t before = lex.pos();
        PdfObject o = lex.next(false);
        if (lex.pos() == before) lex.seek(before + 1);
        if (o.type != PdfObject::Type::kKeyword) {
            stack.push_back(std::move(o));
            continue;
        }
        if (o.text == "endcodespacerange") {
            for (std::size_t i = 0; i + 1 < stack.size(); i += 2) {
                if (!stack[i].isString() || stack[i].text.empty() || stack[i].text.size() > 4) continue;
                spaces_.push_back({stack[i].text.size(), toCode(stack[i].text), toCode(stack[i + 1].text)});
            }
        } else if (o.text == "endbfchar") {
            for (std::size_t i = 0; i + 1 < stack.size(); i += 2) {
                if (!stack[i].isString()) continue;
                chars_[toCode(stack[i].text)] =
                    stack[i + 1].isName() ? glyphNameToUtf8(stack[i + 1].text) : utf16beToUtf8(stack[i + 1].text);
            }
        } else if (o.text == "endbfrange") {
            for (std::size_t i = 0; i + 2 < stack.size(); i += 3) {
                if (!stack[i].isString() || !stack[i + 1].isString()) continue;
                std::uint32_t low = toCode(stack[i].text), high = toCode(stack[i + 1].text);
                if (stack[i + 2].isArray()) {
                    for (std::uint32_t k = 0; k < stack[i + 2].items.size() && low + k <= high; ++k) {
                        chars_[low + k] = utf16beToUtf8(stack[i + 2].items[k].text);
                    }
                } else if (stack[i + 2].isString() && high >= low) {
                    ranges_.push_back({low, high, stack[i + 2].text});
                }
            }
        } else if (o.text == "endcidrange") {
            for (std::size_t i = 0; i + 2 < stack.size(); i += 3) {
                if (!stack[i].isString() || !stack[i + 1].isString()) continue;
                cids_.push_back({toCode(stack[i].text), toCode(stack[i + 1].text),
                                 static_cast<std::uint32_t>(std::max(0L, stack[i + 2].integer()))});
            }
        } else if (o.text == "endcidchar") {
            for (std::size_t i = 0; i + 1 < stack.size(); i += 2) {
                if (!stack[i].isString()) continue;
                std::uint32_t code = toCode(stack[i].text);
                cids_.push_back({code, code, static_cast<std::uint32_t>(std::max(0L, stack[i + 1].integer()))});
            }
        }
        stack.clear();
    }
}

bool PdfCMap::lookup(std::uint32_t code, std::string& out) const {
    auto it = chars_.find(code);
    if (it != chars_.end()) {
        out = it->second;
        return true;
    }
    for (const Range& r : ranges_) {
        if (code < r.low || code > r.high) continue;
        std::string s = r.base;  // 마지막 UTF-16 단위에 차이를 더함
        if (s.size() == 1) s.insert(s.begin(), '\0');
        if (s.size() < 2) return false;
        std::uint32_t last = toCode(s.substr(s.size() - 2)) + (code - r.low);
        s[s.size() - 2] = static_cast<char>((last >> 8) & 0xFF);
        s[s.size() - 1] = static_cast<char>(last & 0xFF);
        out = utf16beToUtf8(s);
        return true;
    }
    return false;
}

std::size_t PdfCMap::codeLength(const std::string& s, std::size_t pos) const {
    std::size_t longest = 1;
    for (std::size_t n = 1; n <= 4 && pos + n <= s.size(); ++n) {
        std::uint32_t code = toCode(s.substr(pos, n));
        for (const CodeSpace& c : spaces_) {
            if (c.bytes != n) continue;
            longest = std::max(longest, n);
            bool inside = true;  // 바이트마다 범위 확인
            for (std::size_t k = 0; k < n; ++k) {
                std::uint32_t b = (code >> (8 * k)) & 0xFF;
                if (b < ((c.low >> (8 * k)) & 0xFF) || b > ((c.high >> (8 * k)) & 0xFF)) inside = false;
            }
            if (inside) return n;
        }
    }
    return longest;
}

std::uint32_t PdfCMap::cid(std::uint32_t code) const {
    for (const CidRange& r : cids_) {
        if (code >= r.low && code <= r.high) return r.cid + (code - r.low);
    }
    return code;
}

// ---------------- PdfFont ----------------

PdfFont::PdfFont(PdfFile& file, const PdfObject& font) {
    simpleWidth_.fill(0.5);
    const PdfObject tu = file.get(font, "ToUnicode");
    if (tu.isStream) toUnicode_.parse(file.streamData(tu));
    composite_ = file.get(font, "Subtype").text == "Type0";
    if (composite_) loadComposite(file, font);
    else loadSimple(file, font);
}

void PdfFont::loadSimple(PdfFile& file, const PdfObject& font) {
    const PdfObject encoding = file.get(font, "Encoding");
    std::string base = encoding.isName() ? encoding.text : file.get(encoding, "BaseEncoding").text;
    for (int i = 32; i < 256; ++i) {
        char32_t cp = static_cast<char32_t>(i);
        if (i == 127) continue;
        if (base == "MacRomanEncoding") {
            if (i >= 128) cp = kMacRoman[i - 128];
        } else if (i >= 128 && i < 160) {
            cp = kWinAnsi[i - 128];
        }
        simple_[static_cast<std::size_t>(i)] = utf8(cp);
    }
    const PdfObject differences = file.get(encoding, "Differences");
    std::size_t code = 0;
    for (const PdfObject& item : differences.items) {
        const PdfObject& d = file.resolve(item);
        if (d.isNumber()) {
            code = static_cast<std::size_t>(std::max(0L, d.integer()));
        } else if (d.isName() && code < 256) {
            simple_[code++] = glyphNameToUtf8(d.text);
        }
    }

    double scale = 0.001;
    if (file.get(font, "Subtype").text == "Type3") {  // 자체 좌표계
        const PdfObject matrix = file.get(font, "FontMatrix");
        if (matrix.items.size() == 6) scale = file.resolve(matrix.items[0]).number;
    }
    const PdfObject descriptor = file.get(font, "FontDescriptor");
    if (file.get(descriptor, "MissingWidth").number > 0) simpleWidth_.fill(file.get(descriptor, "MissingWidth").number * scale);
    const PdfObject widths = file.get(font, "Widths");
    std::size_t first = static_cast<std::size_t>(std::max(0L, file.get(font, "FirstChar").integer()));
    for (std::size_t i = 0; i < widths.items.size() && first + i < 256; ++i) {
        simpleWidth_[first + i] = file.resolve(widths.items[i]).number * scale;
    }
}

void PdfFont::loadComposite(PdfFile& file, const PdfObject& font) {
    const PdfObject encoding = file.get(font, "Encoding");
    if (encoding.isStream) {
        coding_ = Coding::kEmbedded;
        encoding_.parse(file.streamData(encoding));
    } else if (startsWith(encoding.text, "UniKS-UCS2") || startsWith(encoding.text, "UniKS-UTF16") ||
               startsWith(encoding.text, "UniJIS-U") || startsWith(encoding.text, "UniGB-U") ||
               startsWith(encoding.text, "UniCNS-U")) {
        coding_ = Coding::kUtf16;
    } else if (startsWith(encoding.text, "KSC")) {  // KSCms-UHC-H, KSC-EUC-H 등
        coding_ = Coding::kCp949;
    }
    const PdfObject descendants = file.get(font, "DescendantFonts");
    if (!descendants.isArray() || descendants.items.empty()) return;
    const PdfObject cidFont = file.resolve(descendants.items[0]);
    const PdfObject dw = file.get(cidFont, "DW");
    if (dw.isNumber()) defaultWidth_ = dw.number / 1000;
    const std::vector<PdfObject> w = file.get(cidFont, "W").items;
    for (std::size_t i = 0; i + 1 < w.size();) {
        std::uint32_t first = static_cast<std::uint32_t>(std::max(0L, file.resolve(w[i]).integer()));
        const PdfObject second = file.resolve(w[i + 1]);
        if (second.isArray()) {
            for (std::size_t k = 0; k < second.items.size(); ++k) {
                cidWidth_[first + static_cast<std::uint32_t>(k)] = file.resolve(second.items[k]).number / 1000;
            }
            i += 2;
        } else if (i + 2 < w.size()) {
            std::uint32_t last = static_cast<std::uint32_t>(std::max(0L, second.integer()));
            double width = file.resolve(w[i + 2]).number / 1000;
            for (std::uint32_t c = first; c <= last && c - first < 65536; ++c) cidWidth_[c] = width;
            i += 3;
        } else {
            break;
        }
    }
}

std::string PdfFont::fallbackText(std::uint32_t code, std::size_t length) const {
    if (coding_ == Coding::kUtf16) return code >= 32 ? utf8(code) : "";
    if (coding_ == Coding::kCp949) {
        char32_t cp = length == 2 ? cp949Char(static_cast<unsigned char>(code >> 8), static_cast<unsigned char>(code & 0xFF)) : code;
        return cp >= 32 ? utf8(cp) : "";
    }
    return "";  // 글리프 번호만 있어 글자를 알 수 없음
}

std::vector<PdfGlyph> PdfFont::decode(const std::string& bytes) const {
    std::vector<PdfGlyph> out;
    for (std::size_t i = 0; i < bytes.size();) {
        PdfGlyph g;
        if (!composite_) {
            unsigned char c = static_cast<unsigned char>(bytes[i++]);
            if (!toUnicode_.lookup(c, g.text)) g.text = simple_[c];
            g.width = simpleWidth_[c];
            g.space = c == 32;
            out.push_back(std::move(g));
            continue;
        }
        std::size_t n = 2;
        if (coding_ == Coding::kCp949) n = static_cast<unsigned char>(bytes[i]) >= 0x81 ? 2 : 1;
        if (coding_ == Coding::kEmbedded && encoding_.hasCodeSpaces()) n = encoding_.codeLength(bytes, i);
        n = std::min(n, bytes.size() - i);
        std::uint32_t code = toCode(bytes.substr(i, n));
        if (!toUnicode_.lookup(code, g.text)) g.text = fallbackText(code, n);
        auto w = cidWidth_.find(coding_ == Coding::kEmbedded ? encoding_.cid(code) : code);
        g.width = w != cidWidth_.end() && (coding_ == Coding::kIdentity || coding_ == Coding::kEmbedded) ? w->second : defaultWidth_;
        if (coding_ == Coding::kCp949 && n == 1) g.width = 0.5;
        g.space = n == 1 && code == 32;
        out.push_back(std::move(g));
        i += n;
    }
    return out;
}

}  // namespace hanseek
