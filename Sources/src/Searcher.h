// 검색어 해석과 검색
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "Index.h"

namespace hanseek {

// 검색어 문법
//   예산 집행        두 단어가 모두 들어 있는 문서 (AND)
//   "예산 집행"      따옴표 안의 구문이 그대로 들어 있는 문서
//   예산 -추경       "추경"이 들어 있는 문서는 뺀다
struct Query {
    std::vector<std::string> terms;     // 단어와 구문
    std::vector<std::string> excludes;  // 제외어
};

Query parseQuery(const std::string& text);

// 결과를 좁히는 조건. 기본값은 제한 없음
struct Filter {
    std::vector<std::string> formats;  // "hwp", "pdf" 등
    std::string folder;                // 정규화된 절대 경로
    std::int64_t after = INT64_MIN;    // 수정 시각 하한 (Unix 초, 포함)
    std::int64_t before = INT64_MAX;   // 수정 시각 상한 (Unix 초, 미포함)

    bool matches(const DocEntry& doc) const;
};

// "2026-11-01" -> 그날 0시 (현지 시각, Unix 초). 형식이 틀리면 false
bool parseDate(const std::string& text, std::int64_t& out, int addDays = 0);

// "hwp,PDF" -> {"hwp", "pdf"}
std::vector<std::string> parseFormats(const std::string& text);

struct SearchHit {
    std::uint32_t doc = 0;
    double score = 0;                       // BM25 점수
    std::vector<std::uint32_t> paragraphs;  // 일치 문단, 여러 검색어가 함께 나온 문단 우선
};

struct SearchResult {
    std::vector<SearchHit> hits;  // 점수 높은 순
    std::size_t totalDocs = 0;    // 잘리기 전 전체 결과 수
    double milliseconds = 0;
};

SearchResult search(const IndexView& index, const Query& query, std::size_t limit = 20, const Filter& filter = {});

// 문단에서 검색어 주변만 잘라 보여 준다. 검색어 앞뒤에 mark 문자열을 붙인다.
std::string makeSnippet(std::string_view paragraph, const std::vector<std::string>& terms,
                        const std::string& markOpen, const std::string& markClose, std::size_t radius = 30);

}  // namespace hanseek
