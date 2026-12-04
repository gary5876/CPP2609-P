#include "Indexer.h"

#include <chrono>

#include "Utf.h"

namespace hanseek {

Index buildIndex(const std::filesystem::path& root, IndexReport& report, const ProgressFn& progress) {
    namespace fs = std::filesystem;
    auto start = std::chrono::steady_clock::now();
    ReaderRegistry registry;
    Index index;
    std::error_code ec;
    if (!fs::is_directory(root, ec)) throw ReadError("폴더가 아닙니다: " + pathToUtf8(root));

    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
    for (; it != end; it.increment(ec)) {
        if (ec) {
            ec.clear();
            continue;
        }
        const fs::path& p = it->path();
        std::string name = pathToUtf8(p.filename());
        if (!name.empty() && name[0] == '.') {  // 숨김 파일과 폴더는 건너뛴다
            if (it->is_directory(ec)) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec) || name.rfind("~$", 0) == 0) continue;  // 임시 파일 제외
        if (registry.find(p) == nullptr) continue;
        ++report.scanned;
        if (progress) progress(report.scanned, pathToUtf8(p));
        try {
            Document doc = registry.read(p);
            auto mtime = fs::last_write_time(p, ec).time_since_epoch().count();
            auto size = fs::file_size(p, ec);
            index.addDocument(doc, static_cast<std::int64_t>(mtime), static_cast<std::uint64_t>(size));
            ++report.indexed;
        } catch (const std::exception& e) {
            report.failures.emplace_back(pathToUtf8(p), e.what());
        }
    }
    report.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    return index;
}

}  // namespace hanseek
