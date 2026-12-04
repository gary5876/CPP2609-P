// HanSeek CLI
//   hanseek index [폴더...] [--full] [--threads N] [--db 파일]
//   hanseek search <검색어> [--type 형식] [--folder 폴더] [--after 날짜] [--before 날짜] [--limit N] [--db 파일]
//   hanseek extract <파일>
//   hanseek stats [--db 파일]
//   hanseek mcp [--db 파일]
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "Document.h"
#include "Index.h"
#include "Indexer.h"
#include "McpServer.h"
#include "Searcher.h"
#include "Utf.h"

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

using namespace hanseek;

// 기본 색인 파일: HANSEEK_DB 환경 변수, 없으면 홈 폴더의 .hanseek/hanseek.idx
std::string defaultDb() {
#ifdef _WIN32
    auto env = [](const wchar_t* name) {
        const wchar_t* v = _wgetenv(name);  // 한글 사용자 이름 대응
        return v == nullptr ? std::string() : pathToUtf8(std::filesystem::path(v));
    };
    std::string custom = env(L"HANSEEK_DB"), home = env(L"USERPROFILE");
#else
    const char* c = std::getenv("HANSEEK_DB");
    const char* h = std::getenv("HOME");
    std::string custom = c == nullptr ? "" : c, home = h == nullptr ? "" : h;
#endif
    if (!custom.empty()) return custom;
    if (home.empty()) return "hanseek.idx";
    return pathToUtf8(utf8ToPath(home) / ".hanseek" / "hanseek.idx");
}

struct Options {
    std::string command;
    std::vector<std::string> args;
    std::string db = defaultDb();
    std::size_t limit = 10;
    unsigned threads = 0;  // 0이면 CPU 코어 수
    bool full = false;     // 기존 색인을 버리고 새로 색인
    Filter filter;
};

void printUsage() {
    std::cout << "HanSeek: 한컴오피스 없이 HWP, HWPX, PDF 본문을 찾는 로컬 검색 엔진\n\n"
              << "사용법:\n"
              << "  hanseek index [폴더...] [--full] [--threads N] [--db 파일]\n"
              << "                                         폴더 안의 HWP, HWPX, PDF, TXT 문서를 색인\n"
              << "                                         다시 실행하면 바뀐 파일만 갱신 (폴더 생략 가능)\n"
              << "  hanseek search <검색어> [필터] [--limit N] [--db 파일]\n"
              << "                                         색인에서 검색 (기본 10개)\n"
              << "  hanseek extract <파일>                 문서 한 개의 본문을 출력\n"
              << "  hanseek stats [--db 파일]              색인 정보 출력\n"
              << "  hanseek mcp [--db 파일]                AI 에이전트용 MCP 서버 실행\n\n"
              << "필터:\n"
              << "  --type hwp,pdf        파일 형식\n"
              << "  --folder <폴더>       이 폴더 안의 문서만\n"
              << "  --after 2026-11-01    이날부터 수정된 문서만\n"
              << "  --before 2026-11-30   이날까지 수정된 문서만\n\n"
              << "검색어 예:\n"
              << "  hanseek search 예산 집행               두 단어가 모두 들어 있는 문서\n"
              << "  hanseek search \"\\\"예산 집행\\\"\"           구문 그대로 들어 있는 문서\n"
              << "  hanseek search 예산 -추경              \"추경\"이 들어 있는 문서는 제외\n\n"
              << "색인 파일 기본값: " << defaultDb() << " (환경 변수 HANSEEK_DB로 변경)\n";
}

// 숫자만으로 된 문자열 해석
template <typename T>
bool parseNumber(const std::string& s, T& out) {
    if (s.empty() || s.size() > 9 || s.find_first_not_of("0123456789") != std::string::npos) return false;
    out = static_cast<T>(std::stoul(s));
    return true;
}

// 현재 폴더 안의 파일은 상대 경로로 표시
std::string displayPath(const std::string& path) {
    static const std::string cwd = canonicalUtf8(std::filesystem::current_path());
    if (!isInside(path, cwd) || path.size() <= cwd.size() + 1) return path;
    return path.substr(cwd.back() == '/' || cwd.back() == '\\' ? cwd.size() : cwd.size() + 1);
}

bool badDate() {
    std::cerr << "날짜는 2026-11-01 형식으로 적으세요\n";
    return false;
}

bool parseOptions(const std::vector<std::string>& argv, Options& opt) {
    if (argv.empty()) return false;
    opt.command = argv[0];
    for (std::size_t i = 1; i < argv.size(); ++i) {
        if (argv[i] == "--db" && i + 1 < argv.size()) {
            opt.db = argv[++i];
        } else if (argv[i] == "--limit" && i + 1 < argv.size()) {
            if (!parseNumber(argv[++i], opt.limit)) {
                std::cerr << "--limit 뒤에는 숫자를 적으세요\n";
                return false;
            }
        } else if (argv[i] == "--threads" && i + 1 < argv.size()) {
            if (!parseNumber(argv[++i], opt.threads) || opt.threads > 256) {
                std::cerr << "--threads 뒤에는 0부터 256 사이 숫자를 적으세요\n";
                return false;
            }
        } else if (argv[i] == "--type" && i + 1 < argv.size()) {
            std::string list = toLowerAscii(argv[++i]) + ",";  // 쉼표로 여러 개
            for (std::size_t from = 0, to; (to = list.find(',', from)) != std::string::npos; from = to + 1) {
                if (to > from) opt.filter.formats.push_back(list.substr(from, to - from));
            }
        } else if (argv[i] == "--folder" && i + 1 < argv.size()) {
            opt.filter.folder = canonicalUtf8(utf8ToPath(argv[++i]));
        } else if (argv[i] == "--after" && i + 1 < argv.size()) {
            if (!parseDate(argv[++i], opt.filter.after)) return badDate();
        } else if (argv[i] == "--before" && i + 1 < argv.size()) {
            if (!parseDate(argv[++i], opt.filter.before, 1)) return badDate();  // 그날까지 포함
        } else if (argv[i] == "--full") {
            opt.full = true;
        } else {
            opt.args.push_back(argv[i]);
        }
    }
    return true;
}

bool isTerminal(FILE* stream) {
#ifdef _WIN32
    return _isatty(_fileno(stream)) != 0;
#else
    return isatty(fileno(stream)) != 0;
#endif
}

// 터미널이면 색으로 강조하고, 파일로 보낼 때는 [ ]로 강조한다.
// 환경 변수 HANSEEK_COLOR=always면 파이프로 보낼 때도 색을 쓴다.
bool useColor() {
    const char* env = std::getenv("HANSEEK_COLOR");
    bool forced = env != nullptr && std::string(env) == "always";
#ifdef _WIN32
    if (!forced && !isTerminal(stdout)) return false;
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (!GetConsoleMode(h, &mode)) return false;
    return SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0 || forced;
#else
    return forced || isTerminal(stdout);
#endif
}

int cmdIndex(const Options& opt) {
    std::filesystem::path db = utf8ToPath(opt.db);
    std::error_code ec;
    std::unique_ptr<MappedIndex> previous;
    if (!opt.full && std::filesystem::exists(db, ec)) {
        try {
            previous = std::make_unique<MappedIndex>(db);
        } catch (const ReadError& e) {
            if (opt.args.empty()) throw;
            std::cout << e.what() << ". 새로 색인합니다\n";
        }
    }
    std::vector<std::filesystem::path> roots;
    for (const std::string& a : opt.args) {
        if (!std::filesystem::is_directory(utf8ToPath(a), ec)) throw ReadError("폴더가 아닙니다: " + a);
        roots.push_back(utf8ToPath(a));
    }
    if (roots.empty() && previous) {  // 폴더 생략: 기존 폴더 전체 갱신
        for (const std::string& r : previous->roots()) roots.push_back(utf8ToPath(r));
    }
    if (roots.empty()) {
        std::cerr << "색인할 폴더를 적으세요. 예: hanseek index ~/Documents\n";
        return 2;
    }

    auto start = std::chrono::steady_clock::now();
    IndexOptions options;
    options.threads = opt.threads;
    IndexReport report;
    UpdatePlan plan = previous ? planUpdate(previous->documents(), previous->failed(), previous->roots(), roots, report)
                               : planUpdate({}, {}, {}, roots, report);
    std::size_t paragraphs = previous ? previous->paragraphCount() : 0;
    std::size_t tokens = previous ? previous->tokenCount() : 0;
    if (plan.changed) {  // 바뀐 것이 있을 때만 기존 색인 전체를 읽음
        Index index;
        if (previous) index = Index::load(db);
        previous.reset();  // Windows에서 파일 교체가 가능하도록 매핑 해제
        bool tty = isTerminal(stderr);
        index = applyUpdate(std::move(index), std::move(plan), report, options,
                            [&](std::size_t done, std::size_t total) {
                                if (tty) std::cerr << "\r읽은 문서: " << done << " / " << total << std::flush;
                            });
        if (tty) std::cerr << "\r                                        \r";
        if (db.has_parent_path()) std::filesystem::create_directories(db.parent_path(), ec);
        index.save(db);
        paragraphs = index.paragraphCount();
        tokens = index.tokenCount();
    }
    report.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::cout << "색인 완료: 문서 " << report.indexed << "개 (신규 " << report.added << ", 변경 " << report.updated
              << ", 재사용 " << report.unchanged << ", 삭제 " << report.removed << "), 문단 " << paragraphs
              << "개, 토큰 " << tokens << "종류\n"
              << "걸린 시간: " << std::fixed << std::setprecision(1) << report.seconds * 1000 << " ms";
    if (report.changed) std::cout << " (저장 포함, 스레드 " << report.threads << "개)";
    std::cout << "\n"
              << "색인 파일: " << opt.db << (report.changed ? "" : " (바뀐 파일 없음)") << "\n";
    for (const std::string& r : report.missingRoots) std::cout << "폴더를 열 수 없어 기존 색인 유지: " << r << "\n";
    if (!report.failures.empty()) {
        std::cout << "읽지 못한 문서 " << report.failures.size() << "개:\n";
        for (const auto& f : report.failures) std::cout << "  " << displayPath(f.first) << " (" << f.second << ")\n";
    }
    return 0;
}

int cmdSearch(const Options& opt) {
    if (opt.args.empty()) {
        std::cerr << "검색어를 적으세요. 예: hanseek search 예산 집행\n";
        return 2;
    }
    std::string text;
    for (const std::string& a : opt.args) text += (text.empty() ? "" : " ") + a;
    Query query = parseQuery(text);
    MappedIndex index(utf8ToPath(opt.db));
    SearchResult result = search(index, query, opt.limit, opt.filter);

    bool color = useColor();
    std::string open = color ? "\033[1;33m" : "[", close = color ? "\033[0m" : "]";
    std::cout << "검색어: " << text << "\n결과: 문서 " << result.totalDocs << "개 (" << std::fixed
              << std::setprecision(2) << result.milliseconds << " ms)\n";
    int rank = 0;
    for (const SearchHit& hit : result.hits) {
        const DocEntry& d = index.documents()[hit.doc];
        std::cout << "\n" << ++rank << ". " << displayPath(d.path) << "  (일치 문단 " << hit.paragraphs.size() << "개)\n";
        std::size_t shown = 0;
        for (std::uint32_t p : hit.paragraphs) {
            std::cout << "   - ";
            if (index.paragraphPage(p) > 0) std::cout << index.paragraphPage(p) << "쪽: ";
            std::cout << makeSnippet(index.paragraph(p), query.terms, open, close) << "\n";
            if (++shown == 2) break;
        }
    }
    if (result.totalDocs > result.hits.size()) {
        std::cout << "\n... 외 " << result.totalDocs - result.hits.size() << "개 (--limit로 더 보기)\n";
    }
    return 0;
}

int cmdExtract(const Options& opt) {
    if (opt.args.empty()) {
        std::cerr << "본문을 볼 파일을 적으세요\n";
        return 2;
    }
    ReaderRegistry registry;
    Document doc = registry.read(utf8ToPath(opt.args[0]));
    std::cout << "# " << doc.path << " (" << doc.format << ", 문단 " << doc.paragraphs.size() << "개)\n";
    for (const std::string& p : doc.paragraphs) std::cout << p << "\n";
    return 0;
}

int cmdStats(const Options& opt) {
    MappedIndex index(utf8ToPath(opt.db));
    std::map<std::string, std::size_t> formats;
    for (const DocEntry& d : index.documents()) ++formats[d.format];
    std::cout << "색인 파일: " << opt.db << "\n문서: " << index.documents().size() << "개";
    std::string separator = " (";
    for (const auto& kv : formats) {
        std::cout << separator << kv.first << " " << kv.second;
        separator = ", ";
    }
    std::cout << (formats.empty() ? "" : ")") << "\n문단: " << index.paragraphCount()
              << "개\n토큰 종류: " << index.tokenCount() << "개\n색인한 폴더:\n";
    for (const std::string& r : index.roots()) std::cout << "  " << r << "\n";
    return 0;
}

int cmdMcp(const Options& opt) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);  // 줄바꿈 변환 방지
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    std::ios::sync_with_stdio(false);
    McpServer(std::filesystem::absolute(utf8ToPath(opt.db))).run(std::cin, std::cout);
    return 0;
}

int run(const std::vector<std::string>& argv) {
    Options opt;
    if (argv.empty() || opt.command == "help" || argv[0] == "help" || argv[0] == "--help" || argv[0] == "-h") {
        printUsage();
        return argv.empty() ? 2 : 0;
    }
    if (!parseOptions(argv, opt)) return 2;  // 옵션 오류는 parseOptions가 출력
    try {
        if (opt.command == "index") return cmdIndex(opt);
        if (opt.command == "search") return cmdSearch(opt);
        if (opt.command == "extract") return cmdExtract(opt);
        if (opt.command == "stats") return cmdStats(opt);
        if (opt.command == "mcp") return cmdMcp(opt);
    } catch (const std::exception& e) {
        std::cerr << "오류: " << e.what() << "\n";
        return 1;
    }
    std::cerr << "알 수 없는 명령입니다: " << opt.command << "\n\n";
    printUsage();
    return 2;
}

}  // namespace

#ifdef _WIN32
// Windows는 명령줄 인자를 UTF-16으로 받아 UTF-8로 바꾸고, 콘솔 출력도 UTF-8로 맞춘다.
int wmain(int argc, wchar_t** wargv) {
    SetConsoleOutputCP(CP_UTF8);
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        int n = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, nullptr, 0, nullptr, nullptr);
        std::string s(n > 0 ? n - 1 : 0, '\0');
        if (n > 1) WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, &s[0], n, nullptr, nullptr);
        args.push_back(s);
    }
    return run(args);
}
#else
int main(int argc, char** argv) {
    return run(std::vector<std::string>(argv + 1, argv + argc));
}
#endif
