#include "PdfFile.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "Document.h"
#include "PdfCrypt.h"
#include "miniz.h"

namespace hanseek {

namespace {

const int kMaxDepth = 64;                        // 중첩 한도
const std::size_t kMaxStream = 256u << 20;       // 푼 스트림 크기 한도
const int kMaxObject = 8 * 1000 * 1000;          // 객체 번호 한도
const PdfObject kNullObject;

using Type = PdfObject::Type;

bool isSpace(unsigned char c) { return c == 0 || c == 9 || c == 10 || c == 12 || c == 13 || c == 32; }
bool isDelimiter(unsigned char c) {
    return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' || c == '/' ||
           c == '%';
}
bool isDigit(unsigned char c) { return c >= '0' && c <= '9'; }

int hexValue(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// zlib 스트림 해제. 끝이 잘렸거나 깨져도 그때까지 푼 내용 반환
Bytes inflateZlib(const Bytes& in) {
    Bytes out;
    for (int flags : {static_cast<int>(TINFL_FLAG_PARSE_ZLIB_HEADER), 0}) {  // 머리부가 없는 파일도 있음
        out.clear();
        std::size_t inPos = 0;
        std::vector<unsigned char> window(TINFL_LZ_DICT_SIZE);
        std::size_t windowPos = 0;
        tinfl_decompressor d;
        tinfl_init(&d);
        while (out.size() < kMaxStream) {
            std::size_t inSize = in.size() - inPos, outSize = window.size() - windowPos;
            tinfl_status status = tinfl_decompress(&d, in.data() + inPos, &inSize, window.data(),
                                                   window.data() + windowPos, &outSize, static_cast<mz_uint32>(flags));
            inPos += inSize;
            out.insert(out.end(), window.begin() + static_cast<std::ptrdiff_t>(windowPos),
                       window.begin() + static_cast<std::ptrdiff_t>(windowPos + outSize));
            windowPos = (windowPos + outSize) & (TINFL_LZ_DICT_SIZE - 1);
            if (status != TINFL_STATUS_HAS_MORE_OUTPUT) break;
        }
        if (!out.empty()) break;
    }
    return out;
}

Bytes decodeLzw(const Bytes& in, bool earlyChange) {
    Bytes out;
    std::vector<std::pair<int, unsigned char>> table;  // (앞 부호, 마지막 바이트)
    auto reset = [&] {
        table.clear();
        for (int i = 0; i < 258; ++i) table.emplace_back(-1, static_cast<unsigned char>(i));
    };
    auto expand = [&](int code) {
        Bytes s;
        for (; code >= 0 && s.size() <= 4096; code = table[static_cast<std::size_t>(code)].first) {
            s.push_back(table[static_cast<std::size_t>(code)].second);
        }
        std::reverse(s.begin(), s.end());
        return s;
    };
    reset();
    std::uint32_t buffer = 0;
    int bits = 0, width = 9, prev = -1;
    for (unsigned char b : in) {
        buffer = (buffer << 8) | b;
        bits += 8;
        if (bits < width) continue;
        int code = static_cast<int>((buffer >> (bits - width)) & ((1u << width) - 1));
        bits -= width;
        if (code == 257 || out.size() > kMaxStream) break;
        if (code == 256) {
            reset();
            width = 9;
            prev = -1;
            continue;
        }
        int size = static_cast<int>(table.size());
        if (code > size || (code == size && prev < 0)) break;
        Bytes s = expand(code < size ? code : prev);
        if (code == size) s.push_back(s[0]);
        out.insert(out.end(), s.begin(), s.end());
        if (prev >= 0 && table.size() < 4096) table.emplace_back(prev, s[0]);
        prev = code;
        int limit = static_cast<int>(table.size()) + (earlyChange ? 1 : 0);
        width = limit >= 2048 ? 12 : limit >= 1024 ? 11 : limit >= 512 ? 10 : 9;
    }
    return out;
}

Bytes decodeAsciiHex(const Bytes& in) {
    Bytes out;
    int high = -1;
    for (unsigned char c : in) {
        if (c == '>') break;
        int v = hexValue(c);
        if (v < 0) continue;
        if (high < 0) {
            high = v;
        } else {
            out.push_back(static_cast<unsigned char>(high * 16 + v));
            high = -1;
        }
    }
    if (high >= 0) out.push_back(static_cast<unsigned char>(high * 16));
    return out;
}

Bytes decodeAscii85(const Bytes& in) {
    Bytes out;
    std::uint32_t value = 0;
    int n = 0;
    for (unsigned char c : in) {
        if (c == '~') break;
        if (c == 'z' && n == 0) {
            out.insert(out.end(), 4, 0);
            continue;
        }
        if (c < '!' || c > 'u') continue;
        value = value * 85 + (c - '!');
        if (++n == 5) {
            for (int i = 3; i >= 0; --i) out.push_back(static_cast<unsigned char>(value >> (8 * i)));
            value = 0;
            n = 0;
        }
    }
    if (n > 1) {
        for (int i = n; i < 5; ++i) value = value * 85 + 84;
        for (int i = 0; i < n - 1; ++i) out.push_back(static_cast<unsigned char>(value >> (24 - 8 * i)));
    }
    return out;
}

// PNG, TIFF 예측자 되돌리기
Bytes undoPredictor(const Bytes& in, int predictor, long colors, long bits, long columns) {
    if (predictor < 2) return in;
    colors = std::min(std::max(colors, 1L), 32L);
    bits = std::min(std::max(bits, 1L), 16L);
    columns = std::min(std::max(columns, 1L), 1000000L);
    std::size_t bpp = static_cast<std::size_t>(std::max(1L, colors * bits / 8));
    std::size_t row = static_cast<std::size_t>((colors * bits * columns + 7) / 8);
    Bytes out;
    if (predictor == 2) {
        out = in;
        if (bits != 8) return out;
        for (std::size_t r = 0; r < out.size(); r += row) {
            for (std::size_t i = bpp; i < row && r + i < out.size(); ++i) {
                out[r + i] = static_cast<unsigned char>(out[r + i] + out[r + i - bpp]);
            }
        }
        return out;
    }
    Bytes prev(row, 0), cur(row, 0);
    for (std::size_t pos = 0; pos < in.size(); pos += row + 1) {
        int filter = in[pos];
        std::size_t n = std::min(row, in.size() - pos - 1);
        std::fill(cur.begin(), cur.end(), static_cast<unsigned char>(0));
        for (std::size_t i = 0; i < n; ++i) {
            int a = i >= bpp ? cur[i - bpp] : 0, b = prev[i], c = i >= bpp ? prev[i - bpp] : 0;
            int add = 0;
            if (filter == 1) add = a;
            if (filter == 2) add = b;
            if (filter == 3) add = (a + b) / 2;
            if (filter == 4) {
                int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                add = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            }
            cur[i] = static_cast<unsigned char>(in[pos + 1 + i] + add);
        }
        out.insert(out.end(), cur.begin(), cur.begin() + static_cast<std::ptrdiff_t>(n));
        prev = cur;
    }
    return out;
}

}  // namespace

const PdfObject& PdfObject::get(const std::string& key) const {
    auto it = dict.find(key);
    return it == dict.end() ? kNullObject : it->second;
}

// ---------------- PdfLexer ----------------

void PdfLexer::skipSpace() {
    while (pos_ < size_) {
        if (isSpace(data_[pos_])) {
            ++pos_;
        } else if (data_[pos_] == '%') {
            while (pos_ < size_ && data_[pos_] != '\n' && data_[pos_] != '\r') ++pos_;
        } else {
            return;
        }
    }
}

bool PdfLexer::atEnd() {
    skipSpace();
    return pos_ >= size_;
}

PdfObject PdfLexer::readNumber() {
    PdfObject o;
    o.type = Type::kNumber;
    bool negative = false;
    while (pos_ < size_ && (data_[pos_] == '+' || data_[pos_] == '-')) negative = data_[pos_++] == '-';
    double v = 0, scale = 0;
    while (pos_ < size_ && (isDigit(data_[pos_]) || data_[pos_] == '.' || data_[pos_] == '-')) {
        unsigned char c = data_[pos_++];
        if (c == '-') continue;  // "12-34" 같은 잘못된 숫자
        if (c == '.') {
            if (scale == 0) scale = 1;
        } else if (scale > 0) {
            scale /= 10;
            v += (c - '0') * scale;
        } else {
            v = v * 10 + (c - '0');
        }
    }
    o.number = negative ? -v : v;
    return o;
}

PdfObject PdfLexer::readString() {
    PdfObject o;
    o.type = Type::kString;
    int depth = 1;
    ++pos_;
    while (pos_ < size_) {
        unsigned char c = data_[pos_++];
        if (c == '(') ++depth;
        if (c == ')' && --depth == 0) break;
        if (c != '\\') {
            if (c == '\r') {  // 줄바꿈 통일
                if (pos_ < size_ && data_[pos_] == '\n') ++pos_;
                c = '\n';
            }
            o.text += static_cast<char>(c);
            continue;
        }
        if (pos_ >= size_) break;
        c = data_[pos_++];
        switch (c) {
            case 'n': o.text += '\n'; break;
            case 'r': o.text += '\r'; break;
            case 't': o.text += '\t'; break;
            case 'b': o.text += '\b'; break;
            case 'f': o.text += '\f'; break;
            case '\r':
                if (pos_ < size_ && data_[pos_] == '\n') ++pos_;
                break;
            case '\n': break;
            default:
                if (c >= '0' && c <= '7') {
                    int v = c - '0';
                    for (int i = 0; i < 2 && pos_ < size_ && data_[pos_] >= '0' && data_[pos_] <= '7'; ++i) {
                        v = v * 8 + (data_[pos_++] - '0');
                    }
                    o.text += static_cast<char>(v & 0xFF);
                } else {
                    o.text += static_cast<char>(c);
                }
        }
    }
    return o;
}

PdfObject PdfLexer::readHexString() {
    PdfObject o;
    o.type = Type::kString;
    ++pos_;
    Bytes hex;
    while (pos_ < size_ && data_[pos_] != '>') hex.push_back(data_[pos_++]);
    if (pos_ < size_) ++pos_;
    Bytes b = decodeAsciiHex(hex);
    o.text.assign(b.begin(), b.end());
    return o;
}

PdfObject PdfLexer::readName() {
    PdfObject o;
    o.type = Type::kName;
    ++pos_;
    while (pos_ < size_ && !isSpace(data_[pos_]) && !isDelimiter(data_[pos_])) {
        if (data_[pos_] == '#' && pos_ + 2 < size_ && hexValue(data_[pos_ + 1]) >= 0 && hexValue(data_[pos_ + 2]) >= 0) {
            o.text += static_cast<char>(hexValue(data_[pos_ + 1]) * 16 + hexValue(data_[pos_ + 2]));
            pos_ += 3;
        } else {
            o.text += static_cast<char>(data_[pos_++]);
        }
    }
    return o;
}

PdfObject PdfLexer::next(bool allowRefs, int depth) {
    skipSpace();
    PdfObject o;
    if (pos_ >= size_) return o;
    if (depth > kMaxDepth) throw ReadError("PDF: 객체 중첩이 너무 깊습니다");
    unsigned char c = data_[pos_];
    if (isDigit(c) || c == '+' || c == '-' || c == '.') {
        o = readNumber();
        if (!allowRefs || !isDigit(c) || o.number != std::floor(o.number)) return o;
        // "12 0 R" 형태의 참조인지 미리 확인
        std::size_t save = pos_, p = pos_;
        while (p < size_ && isSpace(data_[p])) ++p;
        std::size_t digits = p;
        int generation = 0;
        while (p < size_ && isDigit(data_[p]) && p - digits < 5) generation = generation * 10 + (data_[p++] - '0');
        if (p > digits) {
            std::size_t gap = p;
            while (p < size_ && isSpace(data_[p])) ++p;
            if (p > gap && p < size_ && data_[p] == 'R' &&
                (p + 1 == size_ || isSpace(data_[p + 1]) || isDelimiter(data_[p + 1]))) {
                o.type = Type::kRef;
                o.generation = generation;
                pos_ = p + 1;
                return o;
            }
        }
        pos_ = save;
        return o;
    }
    if (c == '(') return readString();
    if (c == '/') return readName();
    if (c == '<' && !(pos_ + 1 < size_ && data_[pos_ + 1] == '<')) return readHexString();
    if (c == '[') {
        ++pos_;
        o.type = Type::kArray;
        while (!atEnd() && data_[pos_] != ']') {
            std::size_t before = pos_;
            PdfObject item = next(allowRefs, depth + 1);
            if (pos_ == before) ++pos_;
            if (item.isKeyword("endobj") || item.isKeyword("stream")) return o;
            o.items.push_back(std::move(item));
        }
        if (pos_ < size_) ++pos_;
        return o;
    }
    if (c == '<') {
        pos_ += 2;
        o.type = Type::kDict;
        while (!atEnd()) {
            if (data_[pos_] == '>') {
                pos_ += pos_ + 1 < size_ && data_[pos_ + 1] == '>' ? 2 : 1;
                break;
            }
            std::size_t before = pos_;
            PdfObject key = next(false, depth + 1);
            if (pos_ == before) ++pos_;
            if (key.isKeyword("endobj") || key.isKeyword("stream")) return o;
            if (!key.isName()) continue;
            if (atEnd() || data_[pos_] == '>') continue;
            o.dict[key.text] = next(allowRefs, depth + 1);
        }
        return o;
    }
    if (c == ')' || c == '>' || c == ']' || c == '{' || c == '}') {  // 짝이 없는 구분자
        ++pos_;
        o.type = Type::kKeyword;
        o.text = std::string(1, static_cast<char>(c));
        return o;
    }
    o.type = Type::kKeyword;
    while (pos_ < size_ && !isSpace(data_[pos_]) && !isDelimiter(data_[pos_])) o.text += static_cast<char>(data_[pos_++]);
    if (o.text == "true" || o.text == "false") {
        o.type = Type::kBool;
        o.number = o.text == "true" ? 1 : 0;
    } else if (o.text == "null") {
        o.type = Type::kNull;
    }
    return o;
}

std::size_t PdfLexer::streamStart() {
    if (pos_ < size_ && data_[pos_] == '\r') ++pos_;
    if (pos_ < size_ && data_[pos_] == '\n') ++pos_;
    return pos_;
}

void PdfLexer::skipInlineImage() {
    for (; pos_ + 2 < size_; ++pos_) {
        if (data_[pos_] != 'E' || data_[pos_ + 1] != 'I' || pos_ == 0 || !isSpace(data_[pos_ - 1])) continue;
        if (!isSpace(data_[pos_ + 2])) continue;
        // 그림 자료 안의 우연한 EI 배제: 뒤 몇 글자가 일반 문자인지 확인
        bool plain = true;
        for (std::size_t i = pos_ + 3; i < std::min(size_, pos_ + 13); ++i) {
            if (data_[i] > 126 || (data_[i] < 32 && !isSpace(data_[i]))) plain = false;
        }
        if (plain) {
            pos_ += 2;
            return;
        }
    }
    pos_ = size_;
}

// ---------------- PdfFile ----------------

PdfFile::~PdfFile() = default;

PdfFile::PdfFile(std::vector<unsigned char> bytes) : bytes_(std::move(bytes)) {
    const std::string head(bytes_.begin(), bytes_.begin() + static_cast<std::ptrdiff_t>(std::min<std::size_t>(1024, bytes_.size())));
    if (head.find("%PDF-") == std::string::npos) throw ReadError("PDF 문서가 아닙니다");
    std::size_t tailFrom = bytes_.size() > 2048 ? bytes_.size() - 2048 : 0;
    const std::string tail(bytes_.begin() + static_cast<std::ptrdiff_t>(tailFrom), bytes_.end());
    std::size_t sx = tail.rfind("startxref");
    try {
        if (sx != std::string::npos) {
            PdfLexer lex(bytes_.data(), bytes_.size(), tailFrom + sx + 9);
            readXrefChain(static_cast<std::size_t>(std::max(0L, lex.next(false).integer())));
        }
    } catch (const ReadError&) {
        trailer_ = PdfObject();
    }
    setupCrypt();  // 객체 스트림도 암호화되므로 구조 확인보다 먼저
    bool usable = false;
    try {
        usable = get(trailer_, "Root").isDict() && get(get(trailer_, "Root"), "Pages").isDict();
    } catch (const ReadError&) {
    }
    if (!usable) rebuildXref();
}

void PdfFile::setupCrypt() {
    if (crypt_) return;
    const PdfObject enc = get(trailer_, "Encrypt");
    if (!enc.isDict()) return;
    const PdfObject filter = get(enc, "Filter");
    if (filter.text != "Standard") throw ReadError("PDF: 지원하지 않는 암호화 방식입니다");
    PdfCrypt::Params p;
    p.v = static_cast<int>(get(enc, "V").integer());
    p.r = static_cast<int>(get(enc, "R").integer());
    if (get(enc, "Length").isNumber()) p.keyBits = static_cast<int>(get(enc, "Length").integer());
    const PdfObject perms = get(enc, "P");
    p.permissions = static_cast<long>(static_cast<std::int32_t>(static_cast<std::int64_t>(perms.number)));
    if (get(enc, "EncryptMetadata").type == Type::kBool) p.encryptMetadata = get(enc, "EncryptMetadata").number != 0;
    if (p.v >= 4) {
        const PdfObject cf = get(enc, "CF");
        const PdfObject name = get(enc, "StmF");
        const PdfObject filterDict = get(cf, name.text);
        p.method = name.text.empty() || name.text == "Identity" ? "None" : get(filterDict, "CFM").text;
    }
    p.o = get(enc, "O").text;
    p.u = get(enc, "U").text;
    p.ue = get(enc, "UE").text;
    const PdfObject id = get(trailer_, "ID");
    if (id.isArray() && !id.items.empty()) p.id = resolve(id.items[0]).text;
    cache_.clear();  // 복호화 전 객체 폐기
    objectStreams_.clear();
    objectStreamNumbers_.clear();
    crypt_ = std::make_unique<PdfCrypt>(p);
}

void PdfFile::readXrefChain(std::size_t pos) {
    std::vector<std::size_t> todo = {pos}, seen;
    while (!todo.empty()) {
        pos = todo.front();
        todo.erase(todo.begin());
        if (pos >= bytes_.size() || std::find(seen.begin(), seen.end(), pos) != seen.end()) continue;
        seen.push_back(pos);
        if (seen.size() > 10000) break;
        PdfLexer lex(bytes_.data(), bytes_.size(), pos);
        PdfObject trailer;
        PdfObject first = lex.next(false);
        bool ok = first.isKeyword("xref") ? readXrefTable(lex, trailer) : readXrefStream(pos, trailer);
        if (!ok) throw ReadError("PDF: 상호 참조 표가 깨졌습니다");
        if (trailer_.isNull()) trailer_ = trailer;
        if (trailer.get("XRefStm").isNumber()) todo.push_back(static_cast<std::size_t>(std::max(0L, trailer.get("XRefStm").integer())));
        if (trailer.get("Prev").isNumber()) todo.push_back(static_cast<std::size_t>(std::max(0L, trailer.get("Prev").integer())));
    }
}

bool PdfFile::readXrefTable(PdfLexer& lex, PdfObject& trailer) {
    for (;;) {
        if (lex.atEnd()) return false;
        PdfObject a = lex.next(false);
        if (a.isKeyword("trailer")) break;
        PdfObject b = lex.next(false);
        if (!a.isNumber() || !b.isNumber()) return false;
        long start = a.integer(), count = b.integer();
        if (start < 0 || count < 0 || start + count > kMaxObject) return false;
        for (long i = 0; i < count; ++i) {
            if (lex.atEnd()) return false;
            PdfObject off = lex.next(false), gen = lex.next(false), kind = lex.next(false);
            if (!off.isNumber() || !gen.isNumber()) return false;
            if (!kind.isKeyword("n") || off.number <= 0) continue;
            Entry e;
            e.kind = 1;
            e.offset = static_cast<std::size_t>(off.number);
            xref_.emplace(static_cast<int>(start + i), e);  // 최신 표가 먼저이므로 덮어쓰지 않음
        }
    }
    trailer = lex.next(true);
    return trailer.isDict();
}

bool PdfFile::readXrefStream(std::size_t pos, PdfObject& trailer) {
    PdfObject s = parseIndirect(pos, -1);
    if (!s.isStream || s.get("Type").text != "XRef") return false;
    Bytes data = streamData(s);
    const PdfObject& w = s.get("W");
    if (!w.isArray() || w.items.size() < 3) return false;
    long width[3];
    for (std::size_t i = 0; i < 3; ++i) {
        width[i] = w.items[i].integer();
        if (width[i] < 0 || width[i] > 8) return false;
    }
    std::size_t row = static_cast<std::size_t>(width[0] + width[1] + width[2]);
    if (row == 0) return false;
    std::vector<PdfObject> ranges = s.get("Index").items;
    if (ranges.size() < 2) {
        PdfObject zero;
        zero.type = Type::kNumber;
        ranges = {zero, s.get("Size")};
    }
    std::size_t p = 0;
    for (std::size_t r = 0; r + 1 < ranges.size(); r += 2) {
        long start = ranges[r].integer(), count = ranges[r + 1].integer();
        if (start < 0 || count < 0) return false;
        for (long i = 0; i < count && p + row <= data.size() && start + i < kMaxObject; ++i, p += row) {
            std::uint64_t f[3] = {1, 0, 0};  // 종류 필드 생략 시 1
            std::size_t q = p;
            for (int k = 0; k < 3; ++k) {
                if (width[k] > 0) f[k] = 0;
                for (long j = 0; j < width[k]; ++j) f[k] = (f[k] << 8) | data[q++];
            }
            if (f[0] != 1 && f[0] != 2) continue;
            Entry e;
            e.kind = static_cast<int>(f[0]);
            e.offset = static_cast<std::size_t>(f[1]);
            e.index = static_cast<int>(f[2] & 0x7FFFFFFF);
            xref_.emplace(static_cast<int>(start + i), e);
        }
    }
    trailer = s;
    return true;
}

void PdfFile::rebuildXref() {
    xref_.clear();
    cache_.clear();
    trailer_ = PdfObject();
    std::vector<std::size_t> xrefStreams;
    const unsigned char* d = bytes_.data();
    const std::size_t n = bytes_.size();
    for (std::size_t i = 0; i + 3 < n; ++i) {
        if (d[i] == 'o' && d[i + 1] == 'b' && d[i + 2] == 'j' && i > 3 && d[i - 1] != 'd') {  // endobj 제외
            std::size_t p = i;
            while (p > 0 && isSpace(d[p - 1])) --p;
            std::size_t genEnd = p;
            while (p > 0 && isDigit(d[p - 1])) --p;
            if (p == genEnd) continue;
            std::size_t gap = p;
            while (p > 0 && isSpace(d[p - 1])) --p;
            if (p == gap) continue;
            std::size_t numEnd = p;
            while (p > 0 && isDigit(d[p - 1]) && numEnd - p < 9) --p;
            if (p == numEnd) continue;
            int number = std::atoi(std::string(d + p, d + numEnd).c_str());
            if (number <= 0 || number > kMaxObject) continue;
            Entry e;
            e.kind = 1;
            e.offset = p;
            xref_[number] = e;  // 뒤에 나온 것이 최신
        } else if (d[i] == 't' && n - i > 7 && std::memcmp(d + i, "trailer", 7) == 0) {
            try {
                PdfLexer lex(d, n, i + 7);
                PdfObject t = lex.next(true);
                if (t.isDict() && !t.get("Root").isNull()) trailer_ = t;
            } catch (const ReadError&) {
            }
        }
    }
    // 객체 스트림 안의 객체 등록, trailer가 없으면 Catalog 탐색
    std::vector<std::pair<int, Entry>> direct(xref_.begin(), xref_.end());
    std::sort(direct.begin(), direct.end(), [](const auto& a, const auto& b) { return a.second.offset < b.second.offset; });
    setupCrypt();
    for (const auto& kv : direct) {
        PdfObject o;
        try {
            o = parseIndirect(kv.second.offset, kv.first);
        } catch (const ReadError&) {
            continue;
        }
        const std::string type = o.get("Type").text;
        if (type == "XRef" && trailer_.isNull() && !o.get("Root").isNull()) trailer_ = o;
        if (type == "Catalog" && trailer_.isNull()) {
            trailer_.type = Type::kDict;
            PdfObject ref;
            ref.type = Type::kRef;
            ref.number = kv.first;
            trailer_.dict["Root"] = ref;
        }
        if (type == "ObjStm" && o.isStream) {
            Bytes data = streamData(o);
            PdfLexer lex(data.data(), data.size());
            long count = std::min(o.get("N").integer(), 100000L);
            for (long i = 0; i < count && !lex.atEnd(); ++i) {
                PdfObject num = lex.next(false);
                lex.next(false);
                if (!num.isNumber() || num.number <= 0 || num.number > kMaxObject) break;
                Entry e;
                e.kind = 2;
                e.offset = static_cast<std::size_t>(kv.first);
                e.index = static_cast<int>(i);
                xref_.emplace(static_cast<int>(num.number), e);
            }
        }
    }
    if (trailer_.isNull()) {  // 객체 스트림 안의 Catalog
        std::vector<int> numbers;
        for (const auto& kv : xref_) numbers.push_back(kv.first);
        for (int num : numbers) {
            PdfObject ref;
            ref.type = Type::kRef;
            ref.number = num;
            if (resolve(ref).get("Type").text != "Catalog") continue;
            trailer_.type = Type::kDict;
            trailer_.dict["Root"] = ref;
            break;
        }
    }
    if (trailer_.isNull()) throw ReadError("PDF: 문서 구조를 찾지 못했습니다");
}

PdfObject PdfFile::parseIndirect(std::size_t pos, int expected) {
    PdfLexer lex(bytes_.data(), bytes_.size(), pos);
    PdfObject num = lex.next(false), gen = lex.next(false), kw = lex.next(false);
    if (!num.isNumber() || !gen.isNumber() || !kw.isKeyword("obj")) throw ReadError("PDF: 객체를 찾지 못했습니다");
    if (expected >= 0 && num.integer() != expected) throw ReadError("PDF: 객체 번호가 맞지 않습니다");
    PdfObject o = lex.next(true);
    o.owner = static_cast<int>(num.integer());
    o.ownerGen = static_cast<int>(gen.integer());
    if (o.isDict()) {
        PdfObject after = lex.next(false);
        if (after.isKeyword("stream")) {
            o.isStream = true;
            o.streamPos = lex.streamStart();
        }
    }
    return o;
}

void PdfFile::decryptStrings(PdfObject& o, int number, int generation) {
    if (o.isString()) {
        Bytes b = crypt_->decrypt(Bytes(o.text.begin(), o.text.end()), number, generation);
        o.text.assign(b.begin(), b.end());
    }
    for (PdfObject& i : o.items) decryptStrings(i, number, generation);
    for (auto& kv : o.dict) decryptStrings(kv.second, number, generation);
}

PdfObject PdfFile::loadObject(int number) {
    auto it = xref_.find(number);
    if (it == xref_.end()) return PdfObject();
    Entry e = it->second;
    if (e.kind == 1) {
        PdfObject o = parseIndirect(e.offset, number);
        if (crypt_) decryptStrings(o, o.owner, o.ownerGen);
        return o;
    }
    int container = static_cast<int>(e.offset);
    if (objectStreams_.find(container) == objectStreams_.end()) {
        auto parent = xref_.find(container);
        if (parent == xref_.end() || parent->second.kind != 1) return PdfObject();
        PdfObject s = parseIndirect(parent->second.offset, container);
        std::vector<PdfObject> objects;
        std::vector<int> numbers;
        Bytes data = streamData(s);
        long first = s.get("First").integer(), count = std::min(resolve(s.get("N")).integer(), 100000L);
        PdfLexer lex(data.data(), data.size());
        std::vector<std::size_t> offsets;
        for (long i = 0; i < count && !lex.atEnd(); ++i) {
            PdfObject num = lex.next(false), off = lex.next(false);
            numbers.push_back(static_cast<int>(num.integer()));
            offsets.push_back(static_cast<std::size_t>(std::max(0L, first + off.integer())));
        }
        for (std::size_t off : offsets) {
            lex.seek(off);
            objects.push_back(lex.next(true));
        }
        objectStreams_[container] = std::move(objects);
        objectStreamNumbers_[container] = std::move(numbers);
    }
    const std::vector<PdfObject>& objects = objectStreams_[container];
    const std::vector<int>& numbers = objectStreamNumbers_[container];
    std::size_t index = static_cast<std::size_t>(e.index);
    if (index >= numbers.size() || numbers[index] != number) {  // 순번이 틀린 파일: 번호로 탐색
        index = static_cast<std::size_t>(std::find(numbers.begin(), numbers.end(), number) - numbers.begin());
    }
    return index < objects.size() ? objects[index] : PdfObject();
}

const PdfObject& PdfFile::resolve(const PdfObject& o) {
    const PdfObject* cur = &o;
    for (int hop = 0; cur->isRef(); ++hop) {
        int number = static_cast<int>(cur->integer());
        auto it = cache_.find(number);
        if (it == cache_.end()) {
            if (hop > 32 || std::find(loading_.begin(), loading_.end(), number) != loading_.end()) return kNullObject;
            loading_.push_back(number);
            PdfObject loaded;
            try {
                loaded = loadObject(number);
            } catch (const ReadError&) {  // 깨진 객체는 null로 취급
            }
            loading_.pop_back();
            it = cache_.emplace(number, std::move(loaded)).first;
        }
        if (hop > 32) return kNullObject;
        cur = &it->second;
    }
    return *cur;
}

const PdfObject& PdfFile::get(const PdfObject& dict, const std::string& key) { return resolve(dict.get(key)); }

std::vector<unsigned char> PdfFile::streamData(const PdfObject& stream) {
    if (!stream.isStream || stream.streamPos > bytes_.size()) return Bytes();
    const unsigned char* base = bytes_.data() + stream.streamPos;
    std::size_t available = bytes_.size() - stream.streamPos;
    const PdfObject lengthObject = get(stream, "Length");
    std::size_t length = lengthObject.isNumber() && lengthObject.number >= 0 ? static_cast<std::size_t>(lengthObject.number) : SIZE_MAX;
    bool valid = false;
    if (length <= available) {  // Length 뒤에 endstream이 있는지 확인
        PdfLexer lex(bytes_.data(), bytes_.size(), stream.streamPos + length);
        valid = lex.next(false).isKeyword("endstream");
    }
    if (!valid) {
        static const char kEnd[] = "endstream";
        const unsigned char* found = std::search(base, base + available, kEnd, kEnd + 9);
        length = static_cast<std::size_t>(found - base);
    }
    Bytes data(base, base + length);
    if (crypt_ && stream.owner > 0 && stream.get("Type").text != "XRef") {
        data = crypt_->decrypt(data, stream.owner, stream.ownerGen);
    }

    std::vector<PdfObject> filters, parms;
    const PdfObject f = get(stream, "Filter");
    const PdfObject dp = get(stream, "DecodeParms");
    if (f.isName()) filters.push_back(f);
    if (f.isArray()) filters = f.items;
    if (dp.isDict()) parms.push_back(dp);
    if (dp.isArray()) parms = dp.items;
    for (std::size_t i = 0; i < filters.size(); ++i) {
        const std::string name = resolve(filters[i]).text;
        const PdfObject parm = i < parms.size() ? resolve(parms[i]) : PdfObject();
        auto number = [&](const char* key, long fallback) {
            const PdfObject& v = get(parm, key);
            return v.isNumber() ? v.integer() : fallback;
        };
        if (name == "FlateDecode" || name == "Fl" || name == "LZWDecode" || name == "LZW") {
            data = name[0] == 'F' ? inflateZlib(data) : decodeLzw(data, number("EarlyChange", 1) != 0);
            data = undoPredictor(data, static_cast<int>(number("Predictor", 1)), number("Colors", 1),
                                 number("BitsPerComponent", 8), number("Columns", 1));
        } else if (name == "ASCIIHexDecode" || name == "AHx") {
            data = decodeAsciiHex(data);
        } else if (name == "ASCII85Decode" || name == "A85") {
            data = decodeAscii85(data);
        } else if (name != "Crypt") {
            return Bytes();  // 그림 전용 필터
        }
    }
    return data;
}

void PdfFile::walkPages(const PdfObject& node, PdfObject resources, std::vector<PdfObject>& out, std::vector<int>& path) {
    if (out.size() > 100000 || path.size() > static_cast<std::size_t>(kMaxDepth)) return;
    const PdfObject own = get(node, "Resources");
    if (own.isDict()) resources = own;
    const PdfObject kids = get(node, "Kids");
    if (!node.isDict()) return;
    if (!kids.isArray()) {
        PdfObject page = node;
        page.dict["Resources"] = resources;
        out.push_back(std::move(page));
        return;
    }
    for (const PdfObject& kid : kids.items) {
        int number = kid.isRef() ? static_cast<int>(kid.integer()) : -1;
        if (number >= 0 && std::find(path.begin(), path.end(), number) != path.end()) continue;  // 순환
        path.push_back(number);
        const PdfObject child = resolve(kid);
        if (child.isDict()) walkPages(child, resources, out, path);
        path.pop_back();
    }
}

std::vector<PdfObject> PdfFile::pages() {
    std::vector<PdfObject> out;
    std::vector<int> path;
    walkPages(get(get(trailer_, "Root"), "Pages"), PdfObject(), out, path);
    return out;
}

}  // namespace hanseek
