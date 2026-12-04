#include "PdfText.h"

#include <algorithm>
#include <cmath>

#include "Document.h"
#include "Utf.h"

namespace hanseek {

namespace {

const int kMaxFormDepth = 12;
const std::size_t kMaxOperators = 20u * 1000 * 1000;

double num(const std::vector<PdfObject>& args, std::size_t i) { return i < args.size() ? args[i].number : 0; }

PdfMatrix matrixFrom(const std::vector<PdfObject>& args) {
    PdfMatrix m;
    if (args.size() < 6) return m;
    std::size_t o = args.size() - 6;
    m.a = args[o].number;
    m.b = args[o + 1].number;
    m.c = args[o + 2].number;
    m.d = args[o + 3].number;
    m.e = args[o + 4].number;
    m.f = args[o + 5].number;
    return m;
}

PdfMatrix translate(double x, double y) {
    PdfMatrix m;
    m.e = x;
    m.f = y;
    return m;
}

bool endsWithSpace(const std::string& s) { return s.empty() || s.back() == ' '; }

}  // namespace

PdfMatrix PdfMatrix::operator*(const PdfMatrix& m) const {
    PdfMatrix r;
    r.a = a * m.a + b * m.c;
    r.b = a * m.b + b * m.d;
    r.c = c * m.a + d * m.c;
    r.d = c * m.b + d * m.d;
    r.e = e * m.a + f * m.c + m.e;
    r.f = e * m.b + f * m.d + m.f;
    return r;
}

void PdfPageText::run(const PdfObject& page) {
    const PdfObject contents = file_.get(page, "Contents");
    std::vector<unsigned char> data;
    if (contents.isStream) data = file_.streamData(contents);
    for (const PdfObject& item : contents.items) {  // 여러 조각이면 이어 붙임
        std::vector<unsigned char> part = file_.streamData(file_.resolve(item));
        data.insert(data.end(), part.begin(), part.end());
        data.push_back('\n');
    }
    interpret(data, file_.get(page, "Resources"), 0);
}

std::shared_ptr<PdfFont> PdfPageText::findFont(const PdfObject& resources, const std::string& name) {
    const PdfObject fonts = file_.get(resources, "Font");
    const PdfObject& entry = fonts.get(name);
    if (entry.isNull()) return nullptr;
    int key = entry.isRef() ? static_cast<int>(entry.integer()) : -1;
    if (key >= 0) {
        auto it = fonts_.find(key);
        if (it != fonts_.end()) return it->second;
    }
    const PdfObject dict = file_.resolve(entry);
    if (!dict.isDict()) return nullptr;
    auto font = std::make_shared<PdfFont>(file_, dict);
    if (key >= 0) fonts_[key] = font;
    return font;
}

void PdfPageText::interpret(const std::vector<unsigned char>& data, const PdfObject& resources, int depth) {
    PdfLexer lex(data.data(), data.size());
    std::vector<PdfObject> args;
    std::vector<State> saved;
    while (!lex.atEnd()) {
        std::size_t before = lex.pos();
        PdfObject o = lex.next(false);
        if (lex.pos() == before) lex.seek(before + 1);
        if (o.type != PdfObject::Type::kKeyword) {
            if (args.size() < 64) args.push_back(std::move(o));
            continue;
        }
        if (++operators_ > kMaxOperators) return;
        const std::string& op = o.text;
        if (op == "q") {
            if (saved.size() < 512) saved.push_back(state_);
        } else if (op == "Q") {
            if (!saved.empty()) {
                state_ = saved.back();
                saved.pop_back();
            }
        } else if (op == "cm") {
            state_.ctm = matrixFrom(args) * state_.ctm;
        } else if (op == "BT") {
            text_ = lineStart_ = PdfMatrix();
        } else if (op == "Tf") {
            if (args.size() >= 2) {
                state_.font = findFont(resources, args[args.size() - 2].text);
                state_.size = args.back().number;
            }
        } else if (op == "Tc") {
            state_.charSpace = num(args, 0);
        } else if (op == "Tw") {
            state_.wordSpace = num(args, 0);
        } else if (op == "Tz") {
            state_.scale = num(args, 0) / 100;
        } else if (op == "TL") {
            state_.leading = num(args, 0);
        } else if (op == "Ts") {
            state_.rise = num(args, 0);
        } else if (op == "Td" || op == "TD") {
            if (op == "TD") state_.leading = -num(args, 1);
            lineStart_ = translate(num(args, 0), num(args, 1)) * lineStart_;
            text_ = lineStart_;
        } else if (op == "Tm") {
            text_ = lineStart_ = matrixFrom(args);
        } else if (op == "T*") {
            lineStart_ = translate(0, -state_.leading) * lineStart_;
            text_ = lineStart_;
        } else if (op == "Tj") {
            if (!args.empty()) showText(args.back().text);
        } else if (op == "'" || op == "\"") {
            if (op == "\"" && args.size() >= 3) {
                state_.wordSpace = num(args, 0);
                state_.charSpace = num(args, 1);
            }
            lineStart_ = translate(0, -state_.leading) * lineStart_;
            text_ = lineStart_;
            if (!args.empty()) showText(args.back().text);
        } else if (op == "TJ") {
            if (!args.empty()) {
                for (const PdfObject& item : args.back().items) {
                    if (item.isString()) showText(item.text);
                    if (item.isNumber()) text_ = translate(-item.number / 1000 * state_.size * state_.scale, 0) * text_;
                }
            }
        } else if (op == "Do") {
            const PdfObject x = args.empty() ? PdfObject() : file_.get(file_.get(resources, "XObject"), args.back().text);
            if (x.isStream && file_.get(x, "Subtype").text == "Form" && depth < kMaxFormDepth) {
                State keep = state_;
                PdfMatrix keepText = text_, keepLine = lineStart_;
                std::vector<PdfObject> matrix;
                for (const PdfObject& item : file_.get(x, "Matrix").items) matrix.push_back(file_.resolve(item));
                state_.ctm = matrixFrom(matrix) * state_.ctm;
                const PdfObject own = file_.get(x, "Resources");
                interpret(file_.streamData(x), own.isDict() ? own : resources, depth + 1);
                state_ = keep;
                text_ = keepText;
                lineStart_ = keepLine;
            }
        } else if (op == "ID") {
            lex.skipInlineImage();
        }
        args.clear();
    }
}

void PdfPageText::showText(const std::string& bytes) {
    if (!state_.font) return;
    for (const PdfGlyph& g : state_.font->decode(bytes)) {
        double advance = (g.width * state_.size + state_.charSpace + (g.space ? state_.wordSpace : 0)) * state_.scale;
        PdfMatrix local;
        local.a = state_.size * state_.scale;
        local.d = state_.size;
        local.f = state_.rise;
        place(g, local * text_ * state_.ctm, g.width);
        text_ = translate(advance, 0) * text_;
    }
}

void PdfPageText::place(const PdfGlyph& g, const PdfMatrix& m, double width) {
    if (g.text.empty()) return;
    double size = std::sqrt(m.c * m.c + m.d * m.d);
    double run = std::sqrt(m.a * m.a + m.b * m.b);
    if (size <= 0 || run <= 0 || !std::isfinite(size) || !std::isfinite(m.e) || !std::isfinite(m.f)) return;
    double ux = m.a / run, uy = m.b / run;
    double along = m.e * ux + m.f * uy;    // 진행 방향 위치
    double across = -m.e * uy + m.f * ux;  // 기준선 위치
    double end = along + width * run;

    // 굵은 글씨 표현: 같은 글자를 살짝 겹쳐 다시 찍은 것 제외
    for (const Placed& p : recent_) {
        if (p.text == g.text && std::fabs(p.x - m.e) < 0.15 * size && std::fabs(p.y - m.f) < 0.15 * size) return;
    }
    if (g.text != " ") {
        recent_.push_back({g.text, m.e, m.f});
        if (recent_.size() > 256) recent_.erase(recent_.begin(), recent_.begin() + 128);
    }

    Line* line = lines_.empty() ? nullptr : &lines_.back();
    bool sameLine = line != nullptr && std::fabs(line->ux - ux) < 0.05 && std::fabs(line->uy - uy) < 0.05 &&
                    std::fabs(line->y - across) < 0.5 * std::max(size, line->size) &&  // 첨자 허용
                    along > line->x1 - size;
    if (sameLine) {
        double gap = along - line->x1;
        double em = std::min(size, line->size);
        if (gap > 0.1 * em && !endsWithSpace(line->text) && g.text != " ") line->text += ' ';
        if (g.text != " " || !endsWithSpace(line->text)) line->text += g.text;
        line->x1 = std::max(line->x1, end);
        line->size = std::max(line->size, size);
        return;
    }
    Line fresh;
    fresh.x0 = along;
    fresh.x1 = end;
    fresh.y = across;
    fresh.size = size;
    fresh.ux = ux;
    fresh.uy = uy;
    if (g.text != " ") fresh.text = g.text;
    lines_.push_back(std::move(fresh));
}

std::vector<std::string> PdfPageText::paragraphs() const {
    double right = 0;  // 쪽에서 가장 오른쪽 끝
    for (const Line& l : lines_) right = std::max(right, l.x1);
    std::vector<std::string> out;
    const Line* prev = nullptr;
    for (const Line& l : lines_) {
        if (l.text.find_first_not_of(' ') == std::string::npos) continue;
        bool joined = false;
        if (prev != nullptr) {
            double drop = prev->y - l.y;
            bool sameSize = std::fabs(prev->size - l.size) < 0.15 * std::max(prev->size, l.size);
            bool full = prev->x1 > right - 4.0 * prev->size;  // 앞줄이 오른쪽 끝까지 참
            joined = sameSize && full && drop > 0 && drop < 2.2 * l.size && l.x0 < prev->x0 + 3.0 * l.size;
        }
        if (joined) {
            if (!endsWithSpace(out.back())) out.back() += ' ';
            out.back() += l.text;
        } else {
            out.push_back(l.text);
        }
        prev = &l;
    }
    return out;
}

}  // namespace hanseek
