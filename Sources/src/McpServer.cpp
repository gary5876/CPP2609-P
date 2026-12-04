#include "McpServer.h"

#include <algorithm>
#include <cmath>
#include <istream>
#include <ostream>

#include "Document.h"
#include "Index.h"
#include "Indexer.h"
#include "Searcher.h"
#include "Utf.h"

namespace hanseek {

namespace {

const char* const kVersions[] = {"2025-06-18", "2025-03-26", "2024-11-05"};  // 지원 규격, 최신순
const std::size_t kMaxResults = 50;
const std::size_t kMaxBytes = 60000;  // get_text 한 번의 응답 크기

// JSON-RPC 오류
struct RpcError {
    int code;
    std::string message;
};

// 도구 인자 오류. 도구 결과의 isError로 전달
struct ToolError {
    std::string message;
};

Json errorResponse(const Json& id, int code, const std::string& message) {
    return Json::object({{"jsonrpc", "2.0"}, {"id", id}, {"error", Json::object({{"code", code}, {"message", message}})}});
}

std::string requireString(const Json& args, const std::string& key) {
    if (!args[key].isString() || args[key].asString().empty()) throw ToolError{key + " 값이 필요합니다 (문자열)"};
    return args[key].asString();
}

std::string optionalString(const Json& args, const std::string& key) {
    if (args[key].isNull()) return "";
    if (!args[key].isString()) throw ToolError{key + " 값은 문자열이어야 합니다"};
    return args[key].asString();
}

std::size_t optionalCount(const Json& args, const std::string& key, std::size_t fallback, std::size_t limit) {
    if (args[key].isNull()) return fallback;
    double v = args[key].asNumber();
    if (!args[key].isNumber() || v < 1 || v != std::floor(v)) throw ToolError{key + " 값은 1 이상의 정수여야 합니다"};
    return static_cast<std::size_t>(std::min(v, static_cast<double>(limit)));
}

Json property(const char* type, const char* description) {
    return Json::object({{"type", type}, {"description", description}});
}

}  // namespace

void McpServer::run(std::istream& in, std::ostream& out) {
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find_first_not_of(" \t") == std::string::npos) continue;
        std::string response = handleLine(line);
        if (!response.empty()) out << response << "\n" << std::flush;
    }
}

std::string McpServer::handleLine(const std::string& line) {
    Json id;
    try {
        Json message = Json::parse(line);
        if (!message.isObject()) return errorResponse(id, -32600, "요청은 JSON 객체여야 합니다").dump();
        id = message["id"];
        if (!message["method"].isString()) {
            if (message.has("result") || message.has("error")) return "";  // 응답 메시지 무시
            return errorResponse(id, -32600, "method가 없습니다").dump();
        }
        if (!message.has("id")) return "";  // 알림은 응답 없음
        Json result = dispatch(message["method"].asString(), message["params"]);
        return Json::object({{"jsonrpc", "2.0"}, {"id", id}, {"result", result}}).dump();
    } catch (const JsonError& e) {
        return errorResponse(Json(), -32700, e.what()).dump();
    } catch (const RpcError& e) {
        return errorResponse(id, e.code, e.message).dump();
    } catch (const std::exception& e) {
        return errorResponse(id, -32603, e.what()).dump();
    }
}

Json McpServer::dispatch(const std::string& method, const Json& params) {
    if (method == "initialize") return initialize(params);
    if (method == "ping") return Json::object();
    if (method == "tools/list") return listTools();
    if (method == "tools/call") return callTool(params);
    throw RpcError{-32601, "지원하지 않는 method: " + method};
}

Json McpServer::initialize(const Json& params) const {
    std::string version = kVersions[0];
    for (const char* v : kVersions) {
        if (params["protocolVersion"].asString() == v) version = v;
    }
    return Json::object(
        {{"protocolVersion", version},
         {"capabilities", Json::object({{"tools", Json::object()}})},
         {"serverInfo", Json::object({{"name", "hanseek"}, {"version", "0.2.0"}})},
         {"instructions",
          "사용자 컴퓨터의 HWP, HWPX, PDF, 텍스트 문서를 본문으로 검색한다. "
          "먼저 search로 문서를 찾고, 내용이 더 필요하면 get_text로 그 문서의 본문을 읽는다."}});
}

Json McpServer::listTools() const {
    Json searchSchema = Json::object(
        {{"type", "object"},
         {"properties",
          Json::object({{"query", property("string",
                                           "검색어. 띄어 쓴 낱말은 모두 들어 있는 문서만 찾는다. 큰따옴표로 묶으면 구문, "
                                           "앞에 -를 붙이면 제외어")},
                        {"limit", property("integer", "결과 문서 수 (기본 10, 최대 50)")},
                        {"type", property("string", "파일 형식. 쉼표로 여러 개: hwp,hwpx,pdf,txt")},
                        {"folder", property("string", "이 폴더 안의 문서만 (절대 경로)")},
                        {"after", property("string", "이날부터 수정된 문서만 (2026-11-01)")},
                        {"before", property("string", "이날까지 수정된 문서만 (2026-11-30)")}})},
         {"required", Json::array({"query"})}});
    Json textSchema = Json::object(
        {{"type", "object"},
         {"properties", Json::object({{"path", property("string", "search 결과에 나온 문서 경로")},
                                      {"from", property("integer", "시작 문단 번호 (기본 1)")},
                                      {"count", property("integer", "문단 수 (기본 200, 최대 1000)")}})},
         {"required", Json::array({"path"})}});
    Json readOnly = Json::object({{"readOnlyHint", true}});
    return Json::object(
        {{"tools", Json::array({Json::object({{"name", "search"},
                                              {"description", "색인한 문서를 본문으로 검색해 관련도 순으로 경로와 앞뒤 문맥을 돌려준다"},
                                              {"inputSchema", searchSchema},
                                              {"annotations", readOnly}}),
                                Json::object({{"name", "get_text"},
                                              {"description", "색인한 문서 한 개의 본문을 문단 번호와 함께 돌려준다"},
                                              {"inputSchema", textSchema},
                                              {"annotations", readOnly}})})}});
}

Json McpServer::callTool(const Json& params) {
    const std::string name = params["name"].asString();
    const Json& args = params["arguments"];
    if (!args.isNull() && !args.isObject()) throw RpcError{-32602, "arguments는 객체여야 합니다"};
    std::string text;
    bool failed = false;
    try {
        if (name == "search") text = search(args);
        else if (name == "get_text") text = getText(args);
        else throw RpcError{-32602, "없는 도구: " + name};
    } catch (const ToolError& e) {
        text = e.message;
        failed = true;
    } catch (const ReadError& e) {  // 색인 파일 없음 등
        text = e.what();
        failed = true;
    }
    return Json::object({{"content", Json::array({Json::object({{"type", "text"}, {"text", text}})})}, {"isError", failed}});
}

std::string McpServer::search(const Json& args) {
    Query query = parseQuery(requireString(args, "query"));
    if (query.terms.empty()) throw ToolError{"제외어만으로는 검색할 수 없습니다"};
    Filter filter;
    std::string types = toLowerAscii(optionalString(args, "type")) + ",";
    for (std::size_t from = 0, to; (to = types.find(',', from)) != std::string::npos; from = to + 1) {
        if (to > from) filter.formats.push_back(types.substr(from, to - from));
    }
    std::string folder = optionalString(args, "folder");
    if (!folder.empty()) filter.folder = canonicalUtf8(utf8ToPath(folder));
    std::string after = optionalString(args, "after"), before = optionalString(args, "before");
    if (!after.empty() && !parseDate(after, filter.after)) throw ToolError{"after는 2026-11-01 형식이어야 합니다"};
    if (!before.empty() && !parseDate(before, filter.before, 1)) throw ToolError{"before는 2026-11-30 형식이어야 합니다"};
    std::size_t limit = optionalCount(args, "limit", 10, kMaxResults);

    MappedIndex index(db_);
    SearchResult result = hanseek::search(index, query, limit, filter);
    std::string out = "문서 " + std::to_string(result.totalDocs) + "개 중 " + std::to_string(result.hits.size()) + "개\n";
    int rank = 0;
    for (const SearchHit& hit : result.hits) {
        const DocEntry& d = index.documents()[hit.doc];
        out += "\n" + std::to_string(++rank) + ". " + d.path + " (일치 문단 " + std::to_string(hit.paragraphs.size()) + "개)\n";
        for (std::size_t i = 0; i < hit.paragraphs.size() && i < 3; ++i) {
            std::uint32_t p = hit.paragraphs[i];
            out += "  [문단 " + std::to_string(p - d.firstPara + 1);
            if (index.paragraphPage(p) > 0) out += ", " + std::to_string(index.paragraphPage(p)) + "쪽";
            out += "] " + makeSnippet(index.paragraph(p), query.terms, "", "", 60) + "\n";
        }
    }
    return out;
}

std::string McpServer::getText(const Json& args) {
    // 색인한 문서만 허용. 임의 파일 읽기 불가
    std::string path = requireString(args, "path");
    std::size_t from = optionalCount(args, "from", 1, UINT32_MAX);
    std::size_t count = optionalCount(args, "count", 200, 1000);
    MappedIndex index(db_);
    const std::vector<DocEntry>& docs = index.documents();
    auto it = std::find_if(docs.begin(), docs.end(), [&](const DocEntry& d) { return d.path == path; });
    if (it == docs.end()) throw ToolError{"색인에 없는 문서입니다: " + path};
    if (from > std::max<std::uint32_t>(1, it->paraCount)) {
        throw ToolError{"이 문서의 문단은 " + std::to_string(it->paraCount) + "개입니다"};
    }

    std::string body;
    std::uint32_t page = 0;
    std::size_t i = from - 1;
    for (; i < it->paraCount && i < from - 1 + count; ++i) {
        std::uint32_t id = it->firstPara + static_cast<std::uint32_t>(i);
        std::string text(index.paragraph(id));
        if (body.size() + text.size() > kMaxBytes && i > from - 1) break;
        if (index.paragraphPage(id) != page) {
            page = index.paragraphPage(id);
            body += "--- " + std::to_string(page) + "쪽 ---\n";
        }
        body += std::to_string(i + 1) + ": " + text + "\n";
    }
    std::string head = path + " (" + it->format + ", 문단 " + std::to_string(it->paraCount) + "개)\n";
    if (i < it->paraCount) body += "... 이어서 읽으려면 from을 " + std::to_string(i + 1) + "로 지정\n";
    return head + body;
}

}  // namespace hanseek
