#include "HttpServer.h"

#include <chrono>
#include <cstring>
#include <stdexcept>
#include <system_error>
#include <thread>

#include "Utf.h"

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace hanseek {

namespace {

const std::size_t kMaxHead = 16 * 1024;
const std::size_t kMaxBody = 1024 * 1024;
const int kMaxConnections = 64;

#ifdef _WIN32
using Socket = SOCKET;
const Socket kNoSocket = INVALID_SOCKET;
void closeSocket(Socket s) { closesocket(s); }
#else
using Socket = int;
const Socket kNoSocket = -1;
void closeSocket(Socket s) { ::close(s); }
#endif

// Windows 소켓 초기화와 정리
struct SocketLibrary {
#ifdef _WIN32
    SocketLibrary() {
        WSADATA data;
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0) throw std::runtime_error("소켓을 쓸 수 없습니다");
    }
    ~SocketLibrary() { WSACleanup(); }
#endif
};

void setTimeout(Socket s, int seconds) {
#ifdef _WIN32
    DWORD value = static_cast<DWORD>(seconds) * 1000;
#else
    timeval value{};
    value.tv_sec = seconds;
#endif
    const char* p = reinterpret_cast<const char*>(&value);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, p, sizeof(value));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, p, sizeof(value));
}

bool sendAll(Socket s, const std::string& data) {
#ifdef MSG_NOSIGNAL
    const int flags = MSG_NOSIGNAL;  // 상대가 끊어도 SIGPIPE로 종료되지 않음
#else
    const int flags = 0;
#endif
    for (std::size_t sent = 0; sent < data.size();) {
        auto n = ::send(s, data.data() + sent, static_cast<int>(data.size() - sent), flags);
        if (n <= 0) return false;
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

const char* reason(int status) {
    switch (status) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 409: return "Conflict";
        case 413: return "Payload Too Large";
        default: return "Internal Server Error";
    }
}

std::string serialize(const HttpResponse& r) {
    return "HTTP/1.1 " + std::to_string(r.status) + " " + reason(r.status) + "\r\nContent-Type: " + r.type +
           "\r\nContent-Length: " + std::to_string(r.body.size()) +
           "\r\nConnection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff"
           "\r\nX-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\n\r\n" + r.body;
}

std::string trim(const std::string& s) {
    std::size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

// 요청 하나 수신. 성공 200, 실패는 응답할 상태 코드, 0은 응답 없이 종료
int receive(Socket s, HttpRequest& request) {
    std::string data;
    char buffer[8192];
    std::size_t headEnd = std::string::npos;
    while (headEnd == std::string::npos) {
        if (data.size() > kMaxHead) return 413;
        auto n = ::recv(s, buffer, sizeof(buffer), 0);
        if (n <= 0) return 0;
        data.append(buffer, static_cast<std::size_t>(n));
        headEnd = data.find("\r\n\r\n");
    }
    if (!parseHttpHead(data.substr(0, headEnd), request)) return 400;
    std::size_t length = 0;
    auto it = request.headers.find("content-length");
    if (it != request.headers.end()) {
        const std::string& v = it->second;
        if (v.empty() || v.find_first_not_of("0123456789") != std::string::npos) return 400;
        if (v.size() > 9) return 413;
        length = std::stoul(v);
    }
    if (length > kMaxBody) return 413;
    request.body = data.substr(headEnd + 4);
    while (request.body.size() < length) {
        auto n = ::recv(s, buffer, sizeof(buffer), 0);
        if (n <= 0) return 0;
        request.body.append(buffer, static_cast<std::size_t>(n));
    }
    request.body.resize(length);
    return 200;
}

}  // namespace

bool parseHttpHead(const std::string& head, HttpRequest& out) {
    std::size_t end = head.find("\r\n");
    std::string first = head.substr(0, end);
    std::size_t a = first.find(' '), b = first.rfind(' ');
    if (a == std::string::npos || a == 0 || b <= a + 1 || first.compare(b + 1, 7, "HTTP/1.") != 0) return false;
    out.method = first.substr(0, a);
    std::string target = first.substr(a + 1, b - a - 1);
    if (target[0] != '/') return false;
    out.path = target.substr(0, target.find('?'));
    while (end != std::string::npos) {
        std::size_t from = end + 2;
        end = head.find("\r\n", from);
        std::string line = head.substr(from, end == std::string::npos ? end : end - from);
        std::size_t colon = line.find(':');
        if (colon == std::string::npos || colon == 0) return false;
        out.headers[toLowerAscii(line.substr(0, colon))] = trim(line.substr(colon + 1));
    }
    return true;
}

HttpServer::HttpServer(HttpHandler& handler, std::uint16_t port) : handler_(handler) {
    [[maybe_unused]] static SocketLibrary library;
    Socket s = ::socket(AF_INET, SOCK_STREAM, 0);
    if (s == kNoSocket) throw std::runtime_error("소켓을 만들 수 없습니다");
    int on = 1;
#ifdef _WIN32
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&on), sizeof(on));
#else
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
#endif
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // 다른 컴퓨터에서 접속 불가
    address.sin_port = htons(port);
    socklen_t length = sizeof(address);
    if (::bind(s, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || ::listen(s, 16) != 0 ||
        ::getsockname(s, reinterpret_cast<sockaddr*>(&address), &length) != 0) {
        closeSocket(s);
        throw std::runtime_error("포트 " + std::to_string(port) + "번을 열 수 없습니다");
    }
    port_ = ntohs(address.sin_port);
    listener_ = static_cast<std::intptr_t>(s);
}

HttpServer::~HttpServer() { closeSocket(static_cast<Socket>(listener_)); }

void HttpServer::run() {
    Socket listener = static_cast<Socket>(listener_);
    while (running_) {
        fd_set ready;
        FD_ZERO(&ready);
        FD_SET(listener, &ready);
        timeval wait{};
        wait.tv_usec = 200 * 1000;  // 0.2초마다 종료 여부 확인
        if (::select(static_cast<int>(listener) + 1, &ready, nullptr, nullptr, &wait) <= 0) continue;
        Socket client = ::accept(listener, nullptr, nullptr);
        if (client == kNoSocket) continue;
        if (active_ >= kMaxConnections) {
            closeSocket(client);
            continue;
        }
        ++active_;
        // 브라우저가 미리 열어 둔 빈 연결이 다른 요청을 막지 않도록 연결마다 스레드 사용
        try {
            std::thread([this, client] {
                serve(static_cast<std::intptr_t>(client));
                --active_;
            }).detach();
        } catch (const std::system_error&) {
            closeSocket(client);
            --active_;
        }
    }
    while (active_ > 0) std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

void HttpServer::serve(std::intptr_t handle) {
    Socket s = static_cast<Socket>(handle);
    setTimeout(s, 5);
#ifdef SO_NOSIGPIPE
    int on = 1;
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
    try {
        HttpRequest request;
        int status = receive(s, request);
        if (status == 200) {
            sendAll(s, serialize(handler_.handle(request)));
        } else if (status != 0) {
            HttpResponse error;
            error.status = status;
            error.body = "{}";
            sendAll(s, serialize(error));
        }
    } catch (const std::exception&) {
        // 연결 하나의 오류로 서버를 멈추지 않음
    }
    closeSocket(s);
}

}  // namespace hanseek
