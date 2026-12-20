// HanSeek CLI
//   hanseek index [폴더...] [--full] [--threads N] [--db 파일]
//   hanseek search <검색어> [--type 형식] [--folder 폴더] [--after 날짜] [--before 날짜] [--limit N] [--open N] [--db 파일]
//   hanseek extract <파일>
//   hanseek stats [--db 파일]
//   hanseek mcp [--db 파일]
//   hanseek gui [--port N] [--no-browser] [--db 파일]
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "Document.h"
#include "GuiServer.h"
#include "Index.h"
#include "Indexer.h"
#include "Launcher.h"
#include "McpServer.h"
#include "Searcher.h"
#include "Utf.h"
#include "Version.h"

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
    std::size_t open = 0;  // 기본 프로그램으로 열 결과 번호, 0이면 열지 않음
    unsigned port = 0;     // GUI 포트, 0이면 빈 포트
    bool browser = true;   // GUI를 켤 때 브라우저도 열기
    Filter filter;
};

void printUsage() {
    std::cout << "HanSeek: 한컴오피스 없이 HWP, HWPX, PDF 본문을 찾는 로컬 검색 엔진\n\n"
              << "사용법:\n"
              << "  hanseek index [폴더...] [--full] [--threads N] [--db 파일]\n"
              << "                                         폴더 안의 HWP, HWPX, PDF, TXT 문서를 색인\n"
              << "                                         다시 실행하면 바뀐 파일만 갱신 (폴더 생략 가능)\n"
              << "  hanseek search <검색어> [필터] [--limit N] [--open N] [--db 파일]\n"
              << "                                         색인에서 검색 (기본 10개)\n"
              << "                                         --open 1은 첫 번째 결과를 기본 프로그램으로 열기\n"
              << "  hanseek extract <파일>                 문서 한 개의 본문을 출력\n"
              << "  hanseek stats [--db 파일]              색인 정보 출력\n"
              << "  hanseek mcp [--db 파일]                AI 에이전트용 MCP 서버 실행\n"
              << "  hanseek gui [--port N] [--no-browser] [--db 파일]\n"
              << "                                         브라우저 화면으로 검색\n"
              << "  hanseek version                        버전 출력\n\n"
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
        } else if (argv[i] == "--open" && i + 1 < argv.size()) {
            if (!parseNumber(argv[++i], opt.open) || opt.open == 0) {
                std::cerr << "--open 뒤에는 열 결과의 번호를 적으세요\n";
                return false;
            }
        } else if (argv[i] == "--threads" && i + 1 < argv.size()) {
            if (!parseNumber(argv[++i], opt.threads) || opt.threads > 256) {
                std::cerr << "--threads 뒤에는 0부터 256 사이 숫자를 적으세요\n";
                return false;
            }
        } else if (argv[i] == "--type" && i + 1 < argv.size()) {
            opt.filter.formats = parseFormats(argv[++i]);  // 쉼표로 여러 개
        } else if (argv[i] == "--folder" && i + 1 < argv.size()) {
            opt.filter.folder = canonicalUtf8(utf8ToPath(argv[++i]));
        } else if (argv[i] == "--after" && i + 1 < argv.size()) {
            if (!parseDate(argv[++i], opt.filter.after)) return badDate();
        } else if (argv[i] == "--before" && i + 1 < argv.size()) {
            if (!parseDate(argv[++i], opt.filter.before, 1)) return badDate();  // 그날까지 포함
        } else if (argv[i] == "--port" && i + 1 < argv.size()) {
            if (!parseNumber(argv[++i], opt.port) || opt.port > 65535) {
                std::cerr << "--port 뒤에는 0부터 65535 사이 숫자를 적으세요\n";
                return false;
            }
        } else if (argv[i] == "--no-browser") {
            opt.browser = false;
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
    std::vector<std::filesystem::path> roots;
    for (const std::string& a : opt.args) roots.push_back(utf8ToPath(a));
    IndexOptions options;
    options.threads = opt.threads;
    IndexReport report;
    bool tty = isTerminal(stderr);
    bool indexed = updateIndexFile(utf8ToPath(opt.db), roots, opt.full, report, options,
                                   [&](std::size_t done, std::size_t total) {
                                       if (tty) std::cerr << "\r읽은 문서: " << done << " / " << total << std::flush;
                                   });
    if (!indexed) {
        std::cerr << "색인할 폴더를 적으세요. 예: hanseek index ~/Documents\n";
        return 2;
    }
    if (tty) std::cerr << "\r                                        \r";
    if (!report.rebuildReason.empty()) std::cout << report.rebuildReason << ". 새로 색인합니다\n";
    std::cout << "색인 완료: 문서 " << report.indexed << "개 (신규 " << report.added << ", 변경 " << report.updated
              << ", 재사용 " << report.unchanged << ", 삭제 " << report.removed << "), 문단 " << report.paragraphs
              << "개, 토큰 " << report.tokens << "종류\n"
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
    SearchResult result = search(index, query, std::max(opt.limit, opt.open), opt.filter);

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
    if (opt.open > 0) {
        if (opt.open > result.hits.size()) throw ReadError(std::to_string(opt.open) + "번 결과가 없습니다");
        const std::string& path = index.documents()[result.hits[opt.open - 1].doc].path;
        if (!openFile(path)) throw ReadError("파일을 열지 못했습니다: " + path);
        std::cout << "\n" << opt.open << "번 결과를 열었습니다: " << displayPath(path) << "\n";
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

int cmdGui(const Options& opt) {
    std::string token = GuiServer::newToken();
    GuiServer gui(std::filesystem::absolute(utf8ToPath(opt.db)), token,
                  [](const std::string& path, bool reveal) { return reveal ? revealFile(path) : openFile(path); });
    HttpServer server(gui, static_cast<std::uint16_t>(opt.port));
    gui.onQuit([&server] { server.stop(); });
    std::string url = "http://127.0.0.1:" + std::to_string(server.port()) + "/#" + token;
    std::cout << "HanSeek 화면: " << url << "\n끄려면 화면의 \"끄기\"를 누르거나 이 창을 닫으세요\n" << std::flush;
    if (opt.browser && !openUrl(url)) std::cout << "브라우저를 열지 못했습니다. 위 주소를 브라우저에 붙여 넣으세요\n" << std::flush;
    server.run();
    gui.waitForIndexing();  // 색인 중에 끄면 저장까지 마치고 종료
    return 0;
}

// 탐색기에서 두 번 눌러 실행했는지 판정. 이때는 콘솔에 이 프로그램만 있음
bool startedByDoubleClick() {
#ifdef _WIN32
    DWORD processes[2];
    return GetConsoleProcessList(processes, 2) == 1;
#else
    return false;
#endif
}

int run(std::vector<std::string> argv) {
    Options opt;
    if (argv.empty() && startedByDoubleClick()) argv.push_back("gui");
    if (argv.empty() || argv[0] == "help" || argv[0] == "--help" || argv[0] == "-h") {
        printUsage();
        return argv.empty() ? 2 : 0;
    }
    if (argv[0] == "version" || argv[0] == "--version") {
        std::cout << "HanSeek " << kVersion << "\n";
        return 0;
    }
    if (!parseOptions(argv, opt)) return 2;  // 옵션 오류는 parseOptions가 출력
    try {
        if (opt.command == "index") return cmdIndex(opt);
        if (opt.command == "search") return cmdSearch(opt);
        if (opt.command == "extract") return cmdExtract(opt);
        if (opt.command == "stats") return cmdStats(opt);
        if (opt.command == "mcp") return cmdMcp(opt);
        if (opt.command == "gui") return cmdGui(opt);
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
