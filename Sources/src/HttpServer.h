// 내 컴퓨터(127.0.0.1)에서만 접속되는 작은 HTTP 서버
#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <string>

namespace hanseek {

struct HttpRequest {
    std::string method;
    std::string path;                            // 물음표 앞까지
    std::map<std::string, std::string> headers;  // 이름은 소문자
    std::string body;
};

struct HttpResponse {
    int status = 200;
    std::string type = "application/json; charset=utf-8";
    std::string body;
};

// 요청 처리 공통 인터페이스. 여러 스레드가 동시에 호출
class HttpHandler {
public:
    virtual ~HttpHandler() = default;
    virtual HttpResponse handle(const HttpRequest& request) = 0;
};

// 요청 첫 줄과 헤더 해석. 형식이 틀리면 false
bool parseHttpHead(const std::string& head, HttpRequest& out);

class HttpServer {
public:
    explicit HttpServer(HttpHandler& handler, std::uint16_t port = 0);  // 0이면 빈 포트 자동 선택
    ~HttpServer();
    HttpServer(const HttpServer&) = delete;
    HttpServer& operator=(const HttpServer&) = delete;

    std::uint16_t port() const { return port_; }
    void run();  // stop을 부를 때까지 처리
    void stop() { running_ = false; }

private:
    void serve(std::intptr_t client);

    HttpHandler& handler_;
    std::intptr_t listener_ = -1;
    std::uint16_t port_ = 0;
    std::atomic<bool> running_{true};
    std::atomic<int> active_{0};  // 처리 중인 연결 수
};

}  // namespace hanseek
