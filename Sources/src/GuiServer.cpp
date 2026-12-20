#include "GuiServer.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <random>

#include "Document.h"
#include "Index.h"
#include "Indexer.h"
#include "Searcher.h"
#include "Utf.h"
#include "Version.h"

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace hanseek {

namespace {

#include "GuiPage.inc"

const std::size_t kMaxResults = 200;
const std::size_t kMaxParagraphs = 400;  // 본문 보기 한 번의 문단 수

// 화면에 그대로 보여 줄 요청 오류
struct GuiError {
    int status;
    std::string message;
};

Json number(std::size_t v) { return Json(static_cast<double>(v)); }

std::string stringOf(const Json& args, const std::string& key) {
    if (args[key].isNull()) return "";
    if (!args[key].isString()) throw GuiError{400, key + " 값은 문자열이어야 합니다"};
    return args[key].asString();
}

std::size_t countOf(const Json& args, const std::string& key, std::size_t fallback, std::size_t limit) {
    if (args[key].isNull()) return fallback;
    double v = args[key].asNumber();
    if (!args[key].isNumber() || v < 0 || v != std::floor(v)) throw GuiError{400, key + " 값은 0 이상의 정수여야 합니다"};
    return static_cast<std::size_t>(std::min(v, static_cast<double>(limit)));
}

std::string headerOf(const HttpRequest& r, const std::string& name) {
    auto it = r.headers.find(name);
    return it == r.headers.end() ? "" : it->second;
}

// 다른 웹 사이트가 도메인 이름을 바꿔 접근하는 것을 차단
bool isLocalHost(const std::string& host) {
    std::string name = host.substr(0, host.rfind(':'));
    return name == "127.0.0.1" || name == "localhost";
}

// 길이가 같으면 끝까지 비교해 걸린 시간으로 열쇠를 추측할 수 없게 함
bool sameToken(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    return diff == 0;
}

std::filesystem::path homeFolder() {
#ifdef _WIN32
    const wchar_t* home = _wgetenv(L"USERPROFILE");
    return home == nullptr ? std::filesystem::path(L"C:\\") : std::filesystem::path(home);
#else
    const char* home = std::getenv("HOME");
    return home == nullptr ? "/" : home;
#endif
}

const DocEntry& findDocument(const MappedIndex& index, const std::string& path) {
    for (const DocEntry& d : index.documents()) {
        if (d.path == path) return d;
    }
    throw GuiError{404, "색인에 없는 문서입니다"};
}

}  // namespace

GuiServer::GuiServer(std::filesystem::path db, std::string token, OpenFn open)
    : db_(std::move(db)), token_(std::move(token)), open_(std::move(open)) {}

GuiServer::~GuiServer() { waitForIndexing(); }

void GuiServer::waitForIndexing() {
    std::thread worker;
    {
        std::lock_guard<std::mutex> lock(jobLock_);
        worker.swap(worker_);
    }
    if (worker.joinable()) worker.join();
}

std::string GuiServer::newToken() {
    std::random_device random;
    std::string token;
    for (int i = 0; i < 8; ++i) {
        std::uint32_t v = random();
        for (int k = 0; k < 4; ++k, v >>= 4) token += "0123456789abcdef"[v & 15];
    }
    return token;
}

HttpResponse GuiServer::handle(const HttpRequest& request) {
    HttpResponse response;
    auto fail = [&](int status, const std::string& message) {
        response.status = status;
        response.body = Json::object({{"error", message}}).dump();
        return response;
    };
    if (!isLocalHost(headerOf(request, "host"))) return fail(403, "허용하지 않는 주소입니다");
    if (request.path == "/") {
        if (request.method != "GET") return fail(405, "GET만 받습니다");
        response.type = "text/html; charset=utf-8";
        for (const char* part : kGuiPage) response.body += part;
        return response;
    }
    if (request.path.compare(0, 5, "/api/") != 0) return fail(404, "없는 주소입니다");
    if (!sameToken(headerOf(request, "x-hanseek-token"), token_)) return fail(403, "프로그램이 연 화면에서만 쓸 수 있습니다");
    if (request.method != "POST") return fail(405, "POST만 받습니다");
    try {
        Json args = request.body.empty() ? Json::object() : Json::parse(request.body);
        if (!args.isObject()) throw GuiError{400, "요청은 JSON 객체여야 합니다"};
        const std::string name = request.path.substr(5);
        Json result;
        if (name == "status") result = status();
        else if (name == "search") result = search(args);
        else if (name == "text") result = text(args);
        else if (name == "open") result = open(args);
        else if (name == "folders") result = folders(args);
        else if (name == "index") result = startIndex(args);
        else if (name == "quit") {
            if (quit_) quit_();
            result = Json::object({{"ok", true}});
        } else throw GuiError{404, "없는 기능입니다"};
        response.body = result.dump();
        return response;
    } catch (const GuiError& e) {
        return fail(e.status, e.message);
    } catch (const JsonError& e) {
        return fail(400, e.what());
    } catch (const std::exception& e) {
        return fail(500, e.what());
    }
}

Json GuiServer::status() {
    Json result = Json::object({{"version", kVersion}, {"db", pathToUtf8(db_)}});
    {
        std::lock_guard<std::mutex> lock(jobLock_);
        std::vector<Json> failures;
        for (const auto& f : job_.failures) failures.push_back(Json::object({{"path", f.first}, {"reason", f.second}}));
        result.set("job", Json::object({{"running", job_.running},
                                        {"done", number(job_.done)},
                                        {"total", number(job_.total)},
                                        {"message", job_.message},
                                        {"failed", job_.failed},
                                        {"failures", Json::array(std::move(failures))}}));
    }
    std::lock_guard<std::mutex> lock(fileLock_);
    std::error_code ec;
    bool ready = std::filesystem::exists(db_, ec);
    result.set("ready", ready);
    if (!ready) return result;
    MappedIndex index(db_);
    std::map<std::string, std::size_t> counts;
    for (const DocEntry& d : index.documents()) ++counts[d.format];
    std::vector<Json> formats, roots;
    for (const auto& kv : counts) formats.push_back(Json::object({{"name", kv.first}, {"count", number(kv.second)}}));
    for (const std::string& r : index.roots()) roots.push_back(r);
    result.set("documents", number(index.documents().size()));
    result.set("paragraphs", number(index.paragraphCount()));
    result.set("formats", Json::array(std::move(formats)));
    result.set("roots", Json::array(std::move(roots)));
    return result;
}

Json GuiServer::search(const Json& args) {
    Query query = parseQuery(stringOf(args, "query"));
    if (query.terms.empty()) throw GuiError{400, "찾을 낱말을 적으세요. 제외어만으로는 검색할 수 없습니다"};
    Filter filter;
    filter.formats = parseFormats(stringOf(args, "type"));
    filter.folder = stringOf(args, "folder");
    std::string after = stringOf(args, "after"), before = stringOf(args, "before");
    if (!after.empty() && !parseDate(after, filter.after)) throw GuiError{400, "시작 날짜가 올바르지 않습니다"};
    if (!before.empty() && !parseDate(before, filter.before, 1)) throw GuiError{400, "끝 날짜가 올바르지 않습니다"};

    std::lock_guard<std::mutex> lock(fileLock_);
    MappedIndex index(db_);
    SearchResult found = hanseek::search(index, query, countOf(args, "limit", 50, kMaxResults), filter);
    std::vector<Json> hits;
    for (const SearchHit& hit : found.hits) {
        const DocEntry& d = index.documents()[hit.doc];
        std::vector<Json> snippets;
        for (std::size_t i = 0; i < hit.paragraphs.size() && i < 2; ++i) {
            std::uint32_t p = hit.paragraphs[i];
            // 강조 위치는 제어 문자 1, 2로 표시. 화면에서 글자로만 넣어 HTML로 해석되지 않음
            snippets.push_back(Json::object({{"text", makeSnippet(index.paragraph(p), query.terms, "\x01", "\x02", 45)},
                                             {"page", number(index.paragraphPage(p))},
                                             {"paragraph", number(p - d.firstPara)}}));
        }
        hits.push_back(Json::object({{"path", d.path},
                                     {"format", d.format},
                                     {"modified", static_cast<double>(d.modified)},
                                     {"matches", number(hit.paragraphs.size())},
                                     {"snippets", Json::array(std::move(snippets))}}));
    }
    std::vector<Json> terms;
    for (const std::string& t : query.terms) terms.push_back(t);
    return Json::object({{"total", number(found.totalDocs)},
                         {"milliseconds", found.milliseconds},
                         {"terms", Json::array(std::move(terms))},
                         {"hits", Json::array(std::move(hits))}});
}

Json GuiServer::text(const Json& args) {
    std::lock_guard<std::mutex> lock(fileLock_);
    MappedIndex index(db_);
    const DocEntry& d = findDocument(index, stringOf(args, "path"));
    std::size_t from = countOf(args, "from", 0, d.paraCount);
    std::vector<Json> paragraphs;
    for (std::size_t i = from; i < d.paraCount && i < from + kMaxParagraphs; ++i) {
        std::uint32_t id = d.firstPara + static_cast<std::uint32_t>(i);
        paragraphs.push_back(Json::object({{"text", std::string(index.paragraph(id))}, {"page", number(index.paragraphPage(id))}}));
    }
    return Json::object({{"from", number(from)}, {"total", number(d.paraCount)}, {"paragraphs", Json::array(std::move(paragraphs))}});
}

Json GuiServer::open(const Json& args) {
    std::string path = stringOf(args, "path");
    {
        std::lock_guard<std::mutex> lock(fileLock_);
        findDocument(MappedIndex(db_), path);  // 색인한 문서만 허용
    }
    std::error_code ec;
    if (!std::filesystem::exists(utf8ToPath(path), ec)) throw GuiError{404, "파일이 없습니다. 옮겼거나 지운 파일이면 색인을 새로 고치세요"};
    if (!open_(path, args["reveal"].asBool())) throw GuiError{500, "파일을 열지 못했습니다"};
    return Json::object({{"ok", true}});
}

Json GuiServer::folders(const Json& args) const {
    std::string wanted = stringOf(args, "path");
    std::vector<Json> items;
    auto add = [&](const std::string& name, const std::string& path) {
        items.push_back(Json::object({{"name", name}, {"path", path}}));
    };
#ifdef _WIN32
    if (wanted == "/") {  // 드라이브 목록
        DWORD drives = GetLogicalDrives();
        for (char c = 'A'; c <= 'Z'; ++c, drives >>= 1) {
            if (drives & 1) add(std::string(1, c) + ":", std::string(1, c) + ":\\");
        }
        return Json::object({{"path", ""}, {"parent", ""}, {"folders", Json::array(std::move(items))}});
    }
#endif
    std::filesystem::path folder = wanted.empty() ? homeFolder() : utf8ToPath(wanted);
    std::error_code ec;
    if (!folder.is_absolute() || !std::filesystem::is_directory(folder, ec)) throw GuiError{404, "폴더를 찾을 수 없습니다"};
    folder = utf8ToPath(canonicalUtf8(folder));
    std::filesystem::directory_iterator it(folder, std::filesystem::directory_options::skip_permission_denied, ec), end;
    if (ec) throw GuiError{403, "폴더를 열 권한이 없습니다"};
    std::vector<std::string> names;
    for (; it != end; it.increment(ec)) {
        std::error_code ignored;
        std::string name = pathToUtf8(it->path().filename());
        if (name[0] != '.' && name[0] != '$' && it->is_directory(ignored)) names.push_back(name);
    }
    std::sort(names.begin(), names.end());
    for (const std::string& n : names) add(composeHangul(n), pathToUtf8(folder / utf8ToPath(n)));
    std::string parent = pathToUtf8(folder.parent_path());
#ifdef _WIN32
    if (folder == folder.root_path()) parent = "/";
#else
    if (folder == folder.root_path()) parent = "";
#endif
    return Json::object({{"path", pathToUtf8(folder)}, {"parent", parent}, {"folders", Json::array(std::move(items))}});
}

Json GuiServer::startIndex(const Json& args) {
    std::vector<std::filesystem::path> roots;
    for (const Json& f : args["folders"].items()) {
        std::error_code ec;
        std::filesystem::path p = utf8ToPath(f.asString());
        if (!p.is_absolute() || !std::filesystem::is_directory(p, ec)) throw GuiError{400, "폴더를 찾을 수 없습니다: " + f.asString()};
        roots.push_back(p);
    }
    std::lock_guard<std::mutex> lock(jobLock_);
    if (job_.running) throw GuiError{409, "이미 색인하고 있습니다"};
    if (worker_.joinable()) worker_.join();  // 끝난 작업 정리
    job_ = Job();
    job_.running = true;
    worker_ = std::thread([this, roots] { runIndex(roots); });
    return Json::object({{"ok", true}});
}

void GuiServer::runIndex(const std::vector<std::filesystem::path>& roots) {
    Job finished;
    try {
        IndexOptions options;
        options.fileLock = &fileLock_;
        IndexReport report;
        bool indexed = updateIndexFile(db_, roots, false, report, options, [this](std::size_t done, std::size_t total) {
            std::lock_guard<std::mutex> lock(jobLock_);
            job_.done = done;
            job_.total = total;
        });
        if (!indexed) throw ReadError("색인할 폴더를 먼저 고르세요");
        finished.message = "신규 " + std::to_string(report.added) + ", 변경 " + std::to_string(report.updated) +
                           ", 삭제 " + std::to_string(report.removed) + " (" +
                           std::to_string(static_cast<long>(std::lround(report.seconds * 1000))) + " ms)";
        finished.failures = report.failures;
    } catch (const std::exception& e) {
        finished.message = e.what();
        finished.failed = true;
    }
    std::lock_guard<std::mutex> lock(jobLock_);
    job_ = std::move(finished);
}

}  // namespace hanseek
