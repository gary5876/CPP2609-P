#include "Launcher.h"

#include <vector>

#include "Utf.h"

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#else
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif

namespace hanseek {

namespace {

#ifdef _WIN32
bool shellOpen(const std::wstring& target, const wchar_t* parameters = nullptr) {
    HINSTANCE r = ShellExecuteW(nullptr, L"open", target.c_str(), parameters, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(r) > 32;  // 32 이하는 오류 코드
}
#else
// 셸을 거치지 않고 실행. 파일 이름의 특수 문자가 명령으로 해석되지 않음
bool runProgram(std::vector<std::string> args) {
    std::vector<char*> argv;
    for (std::string& a : args) argv.push_back(&a[0]);
    argv.push_back(nullptr);
    pid_t pid = 0;
    if (posix_spawnp(&pid, argv[0], nullptr, nullptr, argv.data(), environ) != 0) return false;
    int status = 0;
    return waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

#ifdef __APPLE__
const char* const kOpener = "/usr/bin/open";
#else
const char* const kOpener = "xdg-open";
#endif
#endif

}  // namespace

bool openFile(const std::string& path) {
#ifdef _WIN32
    return shellOpen(utf8ToPath(path).wstring());
#else
    return runProgram({kOpener, path});
#endif
}

bool revealFile(const std::string& path) {
#ifdef _WIN32
    std::wstring parameters = L"/select,\"" + utf8ToPath(path).wstring() + L"\"";
    return shellOpen(L"explorer.exe", parameters.c_str());
#elif defined(__APPLE__)
    return runProgram({kOpener, "-R", path});
#else
    return runProgram({kOpener, pathToUtf8(utf8ToPath(path).parent_path())});
#endif
}

bool openUrl(const std::string& url) {
#ifdef _WIN32
    return shellOpen(std::wstring(url.begin(), url.end()));  // ASCII 주소만 사용
#else
    return runProgram({kOpener, url});
#endif
}

}  // namespace hanseek
