// MCP 서버: 표준 입출력으로 JSON-RPC 2.0 메시지를 주고받음 (한 줄에 하나)
#pragma once

#include <filesystem>
#include <iosfwd>
#include <string>

#include "Json.h"

namespace hanseek {

class McpServer {
public:
    explicit McpServer(std::filesystem::path db) : db_(std::move(db)) {}

    void run(std::istream& in, std::ostream& out);    // 입력이 끝날 때까지 처리
    std::string handleLine(const std::string& line);  // 응답 한 줄, 알림이면 빈 문자열

private:
    Json dispatch(const std::string& method, const Json& params);
    Json initialize(const Json& params) const;
    Json listTools() const;
    Json callTool(const Json& params);
    std::string search(const Json& args);
    std::string getText(const Json& args);

    std::filesystem::path db_;  // 호출할 때마다 다시 열어 최신 색인 사용
};

}  // namespace hanseek
