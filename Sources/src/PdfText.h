// PDF 콘텐츠 스트림 해석: 글자 배치 -> 줄 -> 문단
#pragma once

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "PdfFile.h"
#include "PdfFont.h"

namespace hanseek {

// 2차원 변환 행렬 [a b c d e f]
struct PdfMatrix {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
    PdfMatrix operator*(const PdfMatrix& m) const;  // 이 변환을 먼저 적용
};

class PdfPageText {
public:
    using FontCache = std::map<int, std::shared_ptr<PdfFont>>;

    PdfPageText(PdfFile& file, FontCache& fonts) : file_(file), fonts_(fonts) {}
    void run(const PdfObject& page);
    std::vector<std::string> paragraphs() const;

private:
    struct State {
        PdfMatrix ctm;
        std::shared_ptr<PdfFont> font;
        double size = 0, charSpace = 0, wordSpace = 0, scale = 1, leading = 0, rise = 0;
    };
    struct Line {
        std::string text;
        double x0 = 0, x1 = 0, y = 0, size = 0;
        double ux = 1, uy = 0;  // 글 진행 방향
    };
    struct Placed {  // 방금 출력한 글자 (굵게 겹쳐 쓰기 판정용)
        std::string text;
        double x, y;
    };

    void interpret(const std::vector<unsigned char>& data, const PdfObject& resources, int depth);
    void showText(const std::string& bytes);
    void place(const PdfGlyph& g, const PdfMatrix& m, double advance);
    std::shared_ptr<PdfFont> findFont(const PdfObject& resources, const std::string& name);

    PdfFile& file_;
    FontCache& fonts_;
    State state_;
    PdfMatrix text_, lineStart_;
    std::vector<Line> lines_;
    std::vector<Placed> recent_;
    std::size_t operators_ = 0;
};

}  // namespace hanseek
