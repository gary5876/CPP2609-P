// 폴더 탐색과 색인 생성
#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "Index.h"

namespace hanseek {

struct IndexReport {
    std::size_t scanned = 0;   // 지원 형식 파일 수
    std::size_t indexed = 0;   // 색인 성공
    std::vector<std::pair<std::string, std::string>> failures;  // (경로, 이유)
    double seconds = 0;
};

using ProgressFn = std::function<void(std::size_t done, const std::string& path)>;

Index buildIndex(const std::filesystem::path& root, IndexReport& report, const ProgressFn& progress = nullptr);

}  // namespace hanseek
