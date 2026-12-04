#include "Json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "Utf.h"

namespace hanseek {

namespace {

const int kMaxDepth = 100;

class Parser {
public:
    explicit Parser(const std::string& text) : s_(text) {}

    Json document() {
        Json v = value(0);
        space();
        if (pos_ != s_.size()) fail("끝에 남은 글자");
        return v;
    }

private:
    [[noreturn]] void fail(const std::string& why) const {
        throw JsonError("JSON " + std::to_string(pos_) + "번째 바이트: " + why);
    }
    void space() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r')) ++pos_;
    }
    char peek() const { return pos_ < s_.size() ? s_[pos_] : '\0'; }
    void expect(char c) {
        space();
        if (peek() != c) fail(std::string("'") + c + "' 필요");
        ++pos_;
    }
    void literal(const char* word) {
        for (const char* p = word; *p; ++p) {
            if (peek() != *p) fail("알 수 없는 낱말");
            ++pos_;
        }
    }

    Json value(int depth) {
        if (depth > kMaxDepth) fail("중첩이 너무 깊음");
        space();
        switch (peek()) {
            case '{': return object(depth);
            case '[': return array(depth);
            case '"': return Json(string());
            case 't': literal("true"); return Json(true);
            case 'f': literal("false"); return Json(false);
            case 'n': literal("null"); return Json();
            default: return number();
        }
    }

    Json object(int depth) {
        Json out = Json::object();
        expect('{');
        space();
        if (peek() == '}') {
            ++pos_;
            return out;
        }
        for (;;) {
            space();
            if (peek() != '"') fail("키 필요");
            std::string key = string();
            expect(':');
            out.set(key, value(depth + 1));
            space();
            if (peek() == ',') {
                ++pos_;
                continue;
            }
            expect('}');
            return out;
        }
    }

    Json array(int depth) {
        std::vector<Json> items;
        expect('[');
        space();
        if (peek() == ']') {
            ++pos_;
            return Json::array();
        }
        for (;;) {
            items.push_back(value(depth + 1));
            space();
            if (peek() == ',') {
                ++pos_;
                continue;
            }
            expect(']');
            return Json::array(std::move(items));
        }
    }

    Json number() {
        std::size_t start = pos_;
        if (peek() == '-') ++pos_;
        if (peek() == '0') ++pos_;
        else if (peek() >= '1' && peek() <= '9') digits();
        else fail("값 필요");
        if (peek() == '.') {
            ++pos_;
            digits();
        }
        if (peek() == 'e' || peek() == 'E') {
            ++pos_;
            if (peek() == '+' || peek() == '-') ++pos_;
            digits();
        }
        return Json(std::strtod(s_.substr(start, pos_ - start).c_str(), nullptr));
    }
    void digits() {
        if (peek() < '0' || peek() > '9') fail("숫자 필요");
        while (peek() >= '0' && peek() <= '9') ++pos_;
    }

    unsigned hex4() {
        if (pos_ + 4 > s_.size()) fail("\\u 뒤가 잘림");
        unsigned v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s_[pos_++];
            v *= 16;
            if (c >= '0' && c <= '9') v += static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') v += static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v += static_cast<unsigned>(c - 'A' + 10);
            else fail("16진수 필요");
        }
        return v;
    }

    std::string string() {
        std::string out;
        ++pos_;
        for (;;) {
            if (pos_ >= s_.size()) fail("문자열이 끝나지 않음");
            char c = s_[pos_++];
            if (c == '"') return out;
            if (static_cast<unsigned char>(c) < 0x20) fail("문자열 안의 제어 문자");
            if (c != '\\') {
                out += c;
                continue;
            }
            char e = peek();
            ++pos_;
            switch (e) {
                case '"': case '\\': case '/': out += e; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    char32_t cp = hex4();
                    if (cp >= 0xD800 && cp <= 0xDBFF && s_.compare(pos_, 2, "\\u") == 0) {  // 서로게이트 쌍
                        std::size_t save = pos_;
                        pos_ += 2;
                        char32_t low = hex4();
                        if (low >= 0xDC00 && low <= 0xDFFF) cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                        else pos_ = save;
                    }
                    if (cp >= 0xD800 && cp <= 0xDFFF) cp = 0xFFFD;
                    appendUtf8(out, cp);
                    break;
                }
                default: fail("알 수 없는 이스케이프");
            }
        }
    }

    const std::string& s_;
    std::size_t pos_ = 0;
};

void dumpString(const std::string& raw, std::string& out) {
    const std::string s = isValidUtf8(raw) ? raw : [&] {  // 깨진 바이트는 U+FFFD
        std::u32string u = utf8ToU32(raw);
        for (char32_t& c : u) {
            if (c >= 0xD800 && c <= 0xDFFF) c = 0xFFFD;
        }
        return u32ToUtf8(u);
    }();
    out += '"';
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out += c;
                }
        }
    }
    out += '"';
}

}  // namespace

Json Json::array(std::vector<Json> items) {
    Json j;
    j.type_ = Type::kArray;
    j.items_ = std::move(items);
    return j;
}

Json Json::object(std::vector<std::pair<std::string, Json>> members) {
    Json j;
    j.type_ = Type::kObject;
    j.members_ = std::move(members);
    return j;
}

Json Json::parse(const std::string& text) { return Parser(text).document(); }

bool Json::has(const std::string& key) const {
    for (const auto& m : members_) {
        if (m.first == key) return true;
    }
    return false;
}

const Json& Json::operator[](const std::string& key) const {
    static const Json null;
    for (const auto& m : members_) {
        if (m.first == key) return m.second;
    }
    return null;
}

Json& Json::set(const std::string& key, Json value) {
    type_ = Type::kObject;
    for (auto& m : members_) {
        if (m.first == key) {
            m.second = std::move(value);
            return *this;
        }
    }
    members_.emplace_back(key, std::move(value));
    return *this;
}

std::string Json::dump() const {
    std::string out;
    switch (type_) {
        case Type::kNull: return "null";
        case Type::kBool: return bool_ ? "true" : "false";
        case Type::kNumber: {
            if (!std::isfinite(number_)) return "null";
            char buf[32];
            if (number_ == std::floor(number_) && std::fabs(number_) < 1e15) {
                std::snprintf(buf, sizeof(buf), "%.0f", number_);
            } else {
                std::snprintf(buf, sizeof(buf), "%.17g", number_);
            }
            return buf;
        }
        case Type::kString: dumpString(string_, out); return out;
        case Type::kArray:
            out = "[";
            for (std::size_t i = 0; i < items_.size(); ++i) out += (i ? "," : "") + items_[i].dump();
            return out + "]";
        case Type::kObject:
            out = "{";
            for (std::size_t i = 0; i < members_.size(); ++i) {
                if (i) out += ",";
                dumpString(members_[i].first, out);
                out += ":" + members_[i].second.dump();
            }
            return out + "}";
    }
    return out;
}

}  // namespace hanseek
