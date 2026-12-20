#include "Indexer.h"

#include <sys/stat.h>
#include <sys/types.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

#include "Utf.h"

namespace hanseek {

namespace {

namespace fs = std::filesystem;

const std::size_t kChunk = 16;  // 스레드가 한 번에 가져가는 파일 수

// 파일 하나의 처리 결과
enum class Outcome { kIndexed, kSameContent, kFailed };

std::int64_t unixModified(const fs::path& p) {
#ifdef _WIN32
    struct _stat64 st;
    return _wstat64(p.c_str(), &st) == 0 ? static_cast<std::int64_t>(st.st_mtime) : 0;
#else
    struct stat st;
    return ::stat(p.c_str(), &st) == 0 ? static_cast<std::int64_t>(st.st_mtime) : 0;
#endif
}

void collectFiles(const fs::path& root, const ReaderRegistry& registry, std::vector<FileInfo>& out) {
    std::error_code ec;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
    for (; it != end; it.increment(ec)) {
        if (ec) {
            ec.clear();
            continue;
        }
        const fs::path& p = it->path();
        std::string name = pathToUtf8(p.filename());
        if (!name.empty() && name[0] == '.') {  // 숨김 파일, 폴더 제외
            if (it->is_directory(ec)) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec) || name.rfind("~$", 0) == 0) continue;  // 임시 파일 제외
        if (registry.find(p) == nullptr) continue;
        FileInfo f;
        f.path = pathToUtf8(p);
        f.mtime = static_cast<std::int64_t>(fs::last_write_time(p, ec).time_since_epoch().count());
        f.size = static_cast<std::uint64_t>(fs::file_size(p, ec));
        f.modified = unixModified(p);
        out.push_back(std::move(f));
    }
}

// 파일 묶음을 여러 스레드로 추출, 토큰화. 묶음 순서대로 병합하므로 스레드 수와 무관하게 결과 동일
Index extractAll(const std::vector<FileInfo>& files, std::vector<Outcome>& outcomes, unsigned threads,
                 const ProgressFn& progress) {
    const std::size_t chunks = (files.size() + kChunk - 1) / kChunk;
    std::vector<Index> partial(chunks);
    std::atomic<std::size_t> nextChunk{0};
    std::mutex mutex;  // done, progress, fatal 보호
    std::size_t done = 0;
    std::exception_ptr fatal;

    auto work = [&] {
        ReaderRegistry registry;
        for (;;) {
            std::size_t c = nextChunk.fetch_add(1);
            if (c >= chunks) return;
            std::size_t from = c * kChunk, to = std::min(files.size(), from + kChunk);
            for (std::size_t i = from; i < to; ++i) {
                const FileInfo& f = files[i];
                try {
                    fs::path p = utf8ToPath(f.path);
                    std::vector<unsigned char> bytes = readAllBytes(p);
                    std::uint64_t hash = contentHash(bytes);
                    if (f.oldDoc >= 0 && hash == f.oldHash) {
                        outcomes[i] = Outcome::kSameContent;
                    } else {
                        Document doc = registry.find(p)->parse(p, std::move(bytes));
                        partial[c].addDocument(doc, f.mtime, f.size, hash, f.modified);
                        outcomes[i] = Outcome::kIndexed;
                    }
                } catch (const std::bad_alloc&) {
                    std::lock_guard<std::mutex> lock(mutex);
                    fatal = std::current_exception();
                    nextChunk = chunks;
                    return;
                } catch (const std::exception& e) {
                    partial[c].failed().push_back({f.path, e.what(), f.mtime, f.size});
                    outcomes[i] = Outcome::kFailed;
                }
            }
            std::lock_guard<std::mutex> lock(mutex);
            done += to - from;
            if (progress) progress(done, files.size());
        }
    };

    std::vector<std::thread> pool;
    for (unsigned t = 1; t < threads; ++t) pool.emplace_back(work);
    work();  // 호출 스레드도 참여
    for (std::thread& t : pool) t.join();
    if (fatal) std::rethrow_exception(fatal);

    return Index::merge(partial, threads);
}

}  // namespace

bool updateIndexFile(const std::filesystem::path& db, std::vector<std::filesystem::path> roots, bool full,
                     IndexReport& report, const IndexOptions& options, const ProgressFn& progress) {
    auto start = std::chrono::steady_clock::now();
    std::error_code ec;
    std::unique_ptr<MappedIndex> previous;
    if (!full && std::filesystem::exists(db, ec)) {
        try {
            previous = std::make_unique<MappedIndex>(db);
        } catch (const ReadError& e) {
            if (roots.empty()) throw;
            report.rebuildReason = e.what();
        }
    }
    for (const auto& r : roots) {
        if (!std::filesystem::is_directory(r, ec)) throw ReadError("폴더가 아닙니다: " + pathToUtf8(r));
    }
    if (roots.empty() && previous) {  // 폴더 생략: 기존 폴더 전체 갱신
        for (const std::string& r : previous->roots()) roots.push_back(utf8ToPath(r));
    }
    if (roots.empty()) return false;

    UpdatePlan plan = previous ? planUpdate(previous->documents(), previous->failed(), previous->roots(), roots, report)
                               : planUpdate({}, {}, {}, roots, report);
    report.paragraphs = previous ? previous->paragraphCount() : 0;
    report.tokens = previous ? previous->tokenCount() : 0;
    if (plan.changed) {  // 바뀐 것이 있을 때만 기존 색인 전체를 읽음
        Index index;
        if (previous) index = Index::load(db);
        previous.reset();  // Windows에서 파일 교체가 가능하도록 매핑 해제
        index = applyUpdate(std::move(index), std::move(plan), report, options, progress);
        if (db.has_parent_path()) std::filesystem::create_directories(db.parent_path(), ec);
        std::unique_lock<std::mutex> lock;
        if (options.fileLock != nullptr) lock = std::unique_lock<std::mutex>(*options.fileLock);
        index.save(db);
        report.paragraphs = index.paragraphCount();
        report.tokens = index.tokenCount();
    }
    report.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    return true;
}

std::uint64_t contentHash(const std::vector<unsigned char>& bytes) {
    std::uint64_t h = 14695981039346656037ull;
    for (unsigned char b : bytes) {
        h ^= b;
        h *= 1099511628211ull;
    }
    return h;
}

std::string canonicalUtf8(const fs::path& p) {
    std::error_code ec;
    fs::path c = fs::weakly_canonical(p, ec);
    if (ec) c = fs::absolute(p).lexically_normal();
    std::string s = pathToUtf8(c);
    while (s.size() > 1 && (s.back() == '/' || s.back() == '\\') && pathToUtf8(c.root_path()) != s) s.pop_back();
    return s;
}

bool isInside(const std::string& path, const std::string& folder) {
    if (folder.empty() || path.compare(0, folder.size(), folder) != 0) return false;
    if (path.size() == folder.size()) return true;
    auto isSeparator = [](char c) { return c == '/' || c == '\\'; };
    return isSeparator(folder.back()) || isSeparator(path[folder.size()]);
}

UpdatePlan planUpdate(const std::vector<DocEntry>& docs, const std::vector<FailedFile>& oldFailures,
                      const std::vector<std::string>& knownRoots, const std::vector<fs::path>& roots,
                      IndexReport& report) {
    UpdatePlan plan;
    ReaderRegistry registry;
    std::vector<std::string> walked;  // 실제 탐색한 폴더
    std::vector<FileInfo> files;
    plan.roots = knownRoots;
    for (const fs::path& r : roots) {
        std::string root = canonicalUtf8(r);
        std::error_code ec;
        if (!fs::is_directory(utf8ToPath(root), ec)) {
            report.missingRoots.push_back(root);
            continue;
        }
        walked.push_back(root);
        collectFiles(utf8ToPath(root), registry, files);
        if (std::find(plan.roots.begin(), plan.roots.end(), root) == plan.roots.end()) {
            plan.roots.push_back(root);
            plan.changed = true;
        }
    }
    std::sort(files.begin(), files.end(), [](const FileInfo& a, const FileInfo& b) { return a.path < b.path; });
    files.erase(std::unique(files.begin(), files.end(),
                            [](const FileInfo& a, const FileInfo& b) { return a.path == b.path; }),
                files.end());  // 겹치는 폴더의 중복 제거
    report.scanned = files.size();

    auto inWalked = [&](const std::string& path) {
        return std::any_of(walked.begin(), walked.end(), [&](const std::string& r) { return isInside(path, r); });
    };
    std::unordered_map<std::string, std::uint32_t> oldDocs;
    std::size_t outside = 0;  // 이번에 탐색하지 않은 폴더의 문서 수
    plan.keep.assign(docs.size(), false);
    for (std::uint32_t i = 0; i < docs.size(); ++i) {
        oldDocs[docs[i].path] = i;
        plan.keep[i] = !inWalked(docs[i].path);
        outside += plan.keep[i] ? 1 : 0;
    }
    std::unordered_map<std::string, const FailedFile*> oldFailed;
    for (const FailedFile& f : oldFailures) {
        if (inWalked(f.path)) oldFailed[f.path] = &f;
        else plan.failed.push_back(f);
    }

    std::size_t seenOld = 0;
    for (FileInfo& f : files) {
        auto doc = oldDocs.find(f.path);
        if (doc != oldDocs.end()) {
            const DocEntry& d = docs[doc->second];
            ++seenOld;
            if (d.mtime == f.mtime && d.size == f.size) {
                plan.keep[doc->second] = true;
                ++report.unchanged;
                continue;
            }
            f.oldDoc = static_cast<long>(doc->second);
            f.oldHash = d.hash;
        }
        auto bad = oldFailed.find(f.path);
        if (bad != oldFailed.end() && bad->second->mtime == f.mtime && bad->second->size == f.size) {
            plan.failed.push_back(*bad->second);
            continue;
        }
        plan.todo.push_back(std::move(f));
    }
    report.removed = docs.size() - outside - seenOld;
    if (!plan.todo.empty() || report.removed > 0 || plan.failed.size() != oldFailures.size()) plan.changed = true;
    report.changed = plan.changed;
    report.indexed = docs.size();
    for (const FailedFile& f : plan.failed) report.failures.emplace_back(f.path, f.reason);
    return plan;
}

Index applyUpdate(Index index, UpdatePlan plan, IndexReport& report, const IndexOptions& options,
                  const ProgressFn& progress) {
    const std::vector<FileInfo>& todo = plan.todo;
    unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    std::size_t limit = std::max<std::size_t>(1, (todo.size() + kChunk - 1) / kChunk);
    report.threads = static_cast<unsigned>(std::min<std::size_t>(options.threads ? options.threads : hw, limit));
    std::vector<Outcome> outcomes(todo.size(), Outcome::kFailed);
    Index fresh = extractAll(todo, outcomes, report.threads, progress);

    for (std::size_t i = 0; i < todo.size(); ++i) {
        const FileInfo& f = todo[i];
        if (outcomes[i] == Outcome::kSameContent) {  // 시각만 변경
            plan.keep[static_cast<std::size_t>(f.oldDoc)] = true;
            index.updateTimes(static_cast<std::uint32_t>(f.oldDoc), f.mtime, f.modified);
            ++report.unchanged;
        } else if (outcomes[i] == Outcome::kIndexed) {
            ++(f.oldDoc >= 0 ? report.updated : report.added);
        }
    }
    std::vector<FailedFile>& failed = plan.failed;
    failed.insert(failed.end(), fresh.failed().begin(), fresh.failed().end());
    fresh.failed().clear();
    if (std::find(plan.keep.begin(), plan.keep.end(), false) != plan.keep.end()) index.retain(plan.keep);
    index.append(std::move(fresh));
    std::sort(failed.begin(), failed.end(), [](const FailedFile& a, const FailedFile& b) { return a.path < b.path; });
    report.failures.clear();
    for (const FailedFile& f : failed) report.failures.emplace_back(f.path, f.reason);
    report.indexed = index.documents().size();
    index.failed() = std::move(failed);
    index.roots() = std::move(plan.roots);
    return index;
}

Index updateIndex(Index index, const std::vector<fs::path>& roots, IndexReport& report, const IndexOptions& options,
                  const ProgressFn& progress) {
    auto start = std::chrono::steady_clock::now();
    UpdatePlan plan = planUpdate(index.documents(), index.failed(), index.roots(), roots, report);
    if (plan.changed) index = applyUpdate(std::move(index), std::move(plan), report, options, progress);
    report.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    return index;
}

Index buildIndex(const fs::path& root, IndexReport& report, const IndexOptions& options, const ProgressFn& progress) {
    std::error_code ec;
    if (!fs::is_directory(root, ec)) throw ReadError("폴더가 아닙니다: " + pathToUtf8(root));
    return updateIndex(Index(), {root}, report, options, progress);
}

}  // namespace hanseek
