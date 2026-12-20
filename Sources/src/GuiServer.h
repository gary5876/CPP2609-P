// 브라우저 화면(GUI)의 요청 처리: 검색, 본문 보기, 파일 열기, 폴더 색인
#pragma once

#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "HttpServer.h"
#include "Json.h"

namespace hanseek {

class GuiServer : public HttpHandler {
public:
    // 파일 열기 함수. reveal이 참이면 파일 위치 표시
    using OpenFn = std::function<bool(const std::string& path, bool reveal)>;

    GuiServer(std::filesystem::path db, std::string token, OpenFn open);
    ~GuiServer() override;

    HttpResponse handle(const HttpRequest& request) override;
    void onQuit(std::function<void()> quit) { quit_ = std::move(quit); }
    void waitForIndexing();

    static std::string newToken();  // 실행할 때마다 바뀌는 접속 열쇠

private:
    // 색인 작업 상태
    struct Job {
        bool running = false;
        std::size_t done = 0, total = 0;
        std::string message;  // 마지막 작업의 결과나 오류
        bool failed = false;
        std::vector<std::pair<std::string, std::string>> failures;
    };

    Json status();
    Json search(const Json& args);
    Json text(const Json& args);
    Json open(const Json& args);
    Json folders(const Json& args) const;
    Json startIndex(const Json& args);
    void runIndex(const std::vector<std::filesystem::path>& roots);

    std::filesystem::path db_;
    std::string token_;
    OpenFn open_;
    std::function<void()> quit_;
    std::mutex fileLock_;  // 색인 파일 조회와 교체
    std::mutex jobLock_;   // job_, worker_
    Job job_;
    std::thread worker_;
};

}  // namespace hanseek
