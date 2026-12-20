// 폴더 탐색, 멀티스레드 색인, 증분 색인
#pragma once

#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "Index.h"

namespace hanseek {

struct IndexOptions {
    unsigned threads = 0;           // 0이면 CPU 코어 수
    std::mutex* fileLock = nullptr;  // 색인 파일 교체 중 잠금 (GUI에서 검색과 동시 실행)
};

struct IndexReport {
    std::size_t scanned = 0;    // 지원 형식 파일 수
    std::size_t indexed = 0;    // 색인에 들어 있는 문서 수
    std::size_t added = 0;      // 신규
    std::size_t updated = 0;    // 내용 변경
    std::size_t unchanged = 0;  // 재사용
    std::size_t removed = 0;    // 삭제된 파일
    bool changed = false;       // 저장 필요 여부
    unsigned threads = 1;
    std::vector<std::pair<std::string, std::string>> failures;  // (경로, 이유)
    std::vector<std::string> missingRoots;                      // 열 수 없는 폴더, 기존 색인 유지
    double seconds = 0;
    std::size_t paragraphs = 0;  // 전체 문단 수
    std::size_t tokens = 0;      // 토큰 종류 수
    std::string rebuildReason;   // 기존 색인을 버린 이유, 없으면 빈 문자열
};

// 색인 대상 파일
struct FileInfo {
    std::string path;
    std::int64_t mtime = 0;
    std::int64_t modified = 0;
    std::uint64_t size = 0;
    std::uint64_t oldHash = 0;  // 이전 색인의 해시
    long oldDoc = -1;           // 이전 색인의 문서 번호, 신규면 -1
};

// 갱신 계획
struct UpdatePlan {
    std::vector<std::string> roots;
    std::vector<FileInfo> todo;      // 읽을 파일
    std::vector<bool> keep;          // 문서별 유지 여부
    std::vector<FailedFile> failed;  // 재시도하지 않는 실패 파일
    bool changed = false;
};

// 작업 스레드가 호출, 동시 호출 없음
using ProgressFn = std::function<void(std::size_t done, std::size_t total)>;

// 폴더 하나를 새로 색인
Index buildIndex(const std::filesystem::path& root, IndexReport& report, const IndexOptions& options = {},
                 const ProgressFn& progress = nullptr);

// 증분 색인 1단계: 파일 목록과 기존 색인 비교. 수정 시각과 크기가 같으면 재사용
UpdatePlan planUpdate(const std::vector<DocEntry>& docs, const std::vector<FailedFile>& failed,
                      const std::vector<std::string>& knownRoots, const std::vector<std::filesystem::path>& roots,
                      IndexReport& report);

// 증분 색인 2단계: 바뀐 파일만 추출해 결합. 내용 해시가 같으면 재사용
Index applyUpdate(Index previous, UpdatePlan plan, IndexReport& report, const IndexOptions& options = {},
                  const ProgressFn& progress = nullptr);

// 1단계와 2단계를 이어서 실행
Index updateIndex(Index previous, const std::vector<std::filesystem::path>& roots, IndexReport& report,
                  const IndexOptions& options = {}, const ProgressFn& progress = nullptr);

// 색인 파일 갱신: 열기, 비교, 추출, 저장. roots가 비면 기존 폴더 전체
// 색인할 폴더가 하나도 없으면 false
bool updateIndexFile(const std::filesystem::path& db, std::vector<std::filesystem::path> roots, bool full,
                     IndexReport& report, const IndexOptions& options = {}, const ProgressFn& progress = nullptr);

// 내용 해시 (FNV-1a 64비트)
std::uint64_t contentHash(const std::vector<unsigned char>& bytes);

// path가 folder 안에 있는지 판정 (정규화된 UTF-8 경로)
bool isInside(const std::string& path, const std::string& folder);

// 절대 경로로 정규화한 UTF-8 문자열
std::string canonicalUtf8(const std::filesystem::path& p);

}  // namespace hanseek
