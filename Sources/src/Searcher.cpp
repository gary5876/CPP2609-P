#include "Searcher.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <iterator>
#include <map>
#include <numeric>
#include <unordered_map>
#include <unordered_set>

#include "Indexer.h"
#include "Tokenizer.h"
#include "Utf.h"

namespace hanseek {

namespace {

// 정렬된 두 목록의 교집합
std::vector<std::uint32_t> intersect(const std::vector<std::uint32_t>& a, const std::vector<std::uint32_t>& b) {
    std::vector<std::uint32_t> out;
    std::set_intersection(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(out));
    return out;
}

char lowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

// 소문자로 바꾼 검색어와 본문 비교. 본문 복사 없이 겹치지 않는 출현 횟수 계산
std::uint32_t countMatches(std::string_view text, const std::string& needle, bool hasLetters) {
    std::uint32_t n = 0;
    if (!hasLetters) {
        for (std::size_t pos = text.find(needle); pos != std::string_view::npos;
             pos = text.find(needle, pos + needle.size())) {
            ++n;
        }
        return n;
    }
    for (auto it = text.begin();;) {
        it = std::search(it, text.end(), needle.begin(), needle.end(),
                         [](char a, char b) { return lowerAscii(a) == b; });
        if (it == text.end()) return n;
        ++n;
        it += static_cast<std::ptrdiff_t>(needle.size());
    }
}

struct ParaMatch {
    std::uint32_t para;
    std::uint32_t count;  // 문단 안 출현 횟수
};

// 검색어 하나(단어 또는 구문)가 들어 있는 문단과 출현 횟수 (문단 번호 오름차순)
std::vector<ParaMatch> matchTerm(const IndexView& index, const std::string& term) {
    std::string needle = toLowerAscii(term);

    // 1) 색인으로 후보 문단 축소. 짧은 목록부터 교집합
    std::vector<std::vector<std::uint32_t>> lists;
    for (const std::string& t : uniqueTokens(term)) {
        std::vector<std::uint32_t> list;
        if (!index.postings(t, list)) {
            // 한 글자 한글은 긴 구간 안에서 bigram으로만 색인되므로 목록이 없을 수 있음
            std::u32string u = utf8ToU32(t);
            if (u.size() == 1 && isCjk(u[0])) continue;
            return {};
        }
        // 한 글자 한글의 목록은 한 글자 구간만 담으므로 후보 축소에 사용 불가
        std::u32string u = utf8ToU32(t);
        if (u.size() == 1 && isCjk(u[0])) continue;
        lists.push_back(std::move(list));
    }
    std::sort(lists.begin(), lists.end(), [](const auto& a, const auto& b) { return a.size() < b.size(); });
    std::vector<std::uint32_t> candidates;
    if (lists.empty()) {  // 한 글자 검색: 전체 문단 확인
        candidates.resize(index.paragraphCount());
        std::iota(candidates.begin(), candidates.end(), 0u);
    } else {
        candidates = std::move(lists[0]);
        for (std::size_t i = 1; i < lists.size() && !candidates.empty(); ++i) candidates = intersect(candidates, lists[i]);
    }

    // 2) bigram은 순서를 보장하지 않으므로 실제 문자열 확인
    bool hasLetters = std::any_of(needle.begin(), needle.end(), [](char c) { return c >= 'a' && c <= 'z'; });
    std::vector<ParaMatch> out;
    for (std::uint32_t id : candidates) {
        std::uint32_t n = countMatches(index.paragraph(id), needle, hasLetters);
        if (n > 0) out.push_back({id, n});
    }
    return out;
}

// 문서별 누적 값
struct Accumulator {
    double score = 0;
    std::size_t termsMatched = 0;
};

const double kK1 = 1.2;   // 단어 빈도 포화 정도
const double kB = 0.75;   // 문서 길이 보정 정도

}  // namespace

bool Filter::matches(const DocEntry& doc) const {
    if (!formats.empty() && std::find(formats.begin(), formats.end(), doc.format) == formats.end()) return false;
    if (!folder.empty() && !isInside(doc.path, folder)) return false;
    return doc.modified >= after && doc.modified < before;
}

std::vector<std::string> parseFormats(const std::string& text) {
    std::vector<std::string> formats;
    std::string list = toLowerAscii(text) + ",";
    for (std::size_t from = 0, to; (to = list.find(',', from)) != std::string::npos; from = to + 1) {
        if (to > from) formats.push_back(list.substr(from, to - from));
    }
    return formats;
}

bool parseDate(const std::string& text, std::int64_t& out, int addDays) {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') return false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (i != 4 && i != 7 && (text[i] < '0' || text[i] > '9')) return false;
    }
    std::tm tm = {};
    tm.tm_year = std::stoi(text.substr(0, 4)) - 1900;
    tm.tm_mon = std::stoi(text.substr(5, 2)) - 1;
    tm.tm_mday = std::stoi(text.substr(8, 2));
    tm.tm_isdst = -1;
    std::tm check = tm;
    if (std::mktime(&check) == -1 || check.tm_mon != tm.tm_mon || check.tm_mday != tm.tm_mday) return false;  // 2월 30일 등
    tm.tm_mday += addDays;
    out = static_cast<std::int64_t>(std::mktime(&tm));
    return true;
}

Query parseQuery(const std::string& input) {
    const std::string text = composeHangul(input);
    Query q;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
        if (i >= text.size()) break;
        bool exclude = false;
        if (text[i] == '-' && i + 1 < text.size() && text[i + 1] != ' ') {
            exclude = true;
            ++i;
        }
        std::string term;
        if (text[i] == '"') {
            std::size_t close = text.find('"', i + 1);
            if (close == std::string::npos) close = text.size();
            term = text.substr(i + 1, close - i - 1);
            i = close + 1;
        } else {
            std::size_t j = i;
            while (j < text.size() && text[j] != ' ' && text[j] != '\t') ++j;
            term = text.substr(i, j - i);
            i = j;
        }
        if (term.empty()) continue;
        (exclude ? q.excludes : q.terms).push_back(term);
    }
    return q;
}

SearchResult search(const IndexView& index, const Query& query, std::size_t limit, const Filter& filter) {
    auto start = std::chrono::steady_clock::now();
    SearchResult result;
    if (query.terms.empty()) return result;
    const std::vector<DocEntry>& docs = index.documents();
    const double n = static_cast<double>(docs.size());
    const double average = std::max(1.0, index.averageLength());

    // 검색어마다 문서별 출현 횟수를 세어 BM25 점수 누적
    std::vector<std::vector<ParaMatch>> matches;
    std::unordered_map<std::uint32_t, Accumulator> acc;
    for (std::size_t t = 0; t < query.terms.size(); ++t) {
        matches.push_back(matchTerm(index, query.terms[t]));
        std::vector<std::pair<std::uint32_t, double>> tf;  // (문서, 출현 횟수)
        for (const ParaMatch& m : matches.back()) {
            std::uint32_t doc = !tf.empty() && m.para < docs[tf.back().first].firstPara + docs[tf.back().first].paraCount
                                    ? tf.back().first
                                    : index.paragraphDoc(m.para);
            if (tf.empty() || tf.back().first != doc) tf.emplace_back(doc, 0.0);
            tf.back().second += m.count;
        }
        const double df = static_cast<double>(tf.size());
        const double idf = std::log(1.0 + (n - df + 0.5) / (df + 0.5));
        for (const auto& p : tf) {
            auto it = t == 0 ? acc.emplace(p.first, Accumulator()).first : acc.find(p.first);
            if (it == acc.end() || it->second.termsMatched != t) continue;  // 앞 검색어가 없는 문서
            const double norm = kK1 * (1.0 - kB + kB * docs[p.first].length / average);
            it->second.score += idf * p.second * (kK1 + 1.0) / (p.second + norm);
            it->second.termsMatched = t + 1;
        }
    }

    std::unordered_set<std::uint32_t> excluded;
    for (const std::string& ex : query.excludes) {
        for (const ParaMatch& m : matchTerm(index, ex)) excluded.insert(index.paragraphDoc(m.para));
    }

    for (const auto& kv : acc) {
        if (kv.second.termsMatched != query.terms.size() || excluded.count(kv.first)) continue;
        if (!filter.matches(docs[kv.first])) continue;
        SearchHit hit;
        hit.doc = kv.first;
        hit.score = kv.second.score;
        result.hits.push_back(std::move(hit));
    }
    result.totalDocs = result.hits.size();
    std::size_t shown = std::min(limit, result.hits.size());
    std::partial_sort(result.hits.begin(), result.hits.begin() + static_cast<std::ptrdiff_t>(shown), result.hits.end(),
                      [&](const SearchHit& a, const SearchHit& b) {
                          if (a.score != b.score) return a.score > b.score;
                          return docs[a.doc].path < docs[b.doc].path;
                      });
    result.hits.resize(shown);

    // 보여 줄 문서만 일치 문단 수집. 서로 다른 검색어가 많이 나온 문단부터
    for (SearchHit& hit : result.hits) {
        const DocEntry& d = docs[hit.doc];
        std::map<std::uint32_t, std::size_t> terms;  // 문단 -> 나온 검색어 수
        for (const auto& list : matches) {
            auto it = std::lower_bound(list.begin(), list.end(), d.firstPara,
                                       [](const ParaMatch& m, std::uint32_t v) { return m.para < v; });
            for (; it != list.end() && it->para < d.firstPara + d.paraCount; ++it) ++terms[it->para];
        }
        std::vector<std::pair<std::uint32_t, std::size_t>> order(terms.begin(), terms.end());
        std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        for (const auto& p : order) hit.paragraphs.push_back(p.first);
    }
    result.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return result;
}

std::string makeSnippet(std::string_view paragraph, const std::vector<std::string>& terms,
                        const std::string& markOpen, const std::string& markClose, std::size_t radius) {
    std::u32string text = utf8ToU32(std::string(paragraph));
    std::u32string lowered = text;
    for (char32_t& c : lowered) {
        if (c >= 'A' && c <= 'Z') c = c - 'A' + 'a';
    }
    // 검색어가 나오는 구간 [시작, 끝) 목록 (글자 단위)
    std::vector<std::pair<std::size_t, std::size_t>> spans;
    for (const std::string& term : terms) {
        std::u32string needle = utf8ToU32(toLowerAscii(term));
        if (needle.empty()) continue;
        for (std::size_t pos = lowered.find(needle); pos != std::u32string::npos; pos = lowered.find(needle, pos + 1)) {
            spans.emplace_back(pos, pos + needle.size());
        }
    }
    std::sort(spans.begin(), spans.end());
    std::size_t center = spans.empty() ? 0 : spans.front().first;
    std::size_t from = center > radius ? center - radius : 0;
    std::size_t to = std::min(text.size(), center + radius * 2);

    std::string out = from > 0 ? "..." : "";
    std::size_t i = from;
    for (const auto& s : spans) {
        if (s.first < i || s.first >= to) continue;
        out += u32ToUtf8(text.substr(i, s.first - i));
        std::size_t e = std::min(s.second, to);
        out += markOpen + u32ToUtf8(text.substr(s.first, e - s.first)) + markClose;
        i = e;
    }
    if (i < to) out += u32ToUtf8(text.substr(i, to - i));
    if (to < text.size()) out += "...";
    return out;
}

}  // namespace hanseek
