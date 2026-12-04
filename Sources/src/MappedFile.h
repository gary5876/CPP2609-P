// 읽기 전용 메모리 맵 파일 (RAII, 이동 전용)
#pragma once

#include <cstddef>
#include <filesystem>

namespace hanseek {

class MappedFile {
public:
    MappedFile() = default;
    explicit MappedFile(const std::filesystem::path& file);  // 실패 시 ReadError
    ~MappedFile();
    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;
    MappedFile(MappedFile&& other) noexcept;
    MappedFile& operator=(MappedFile&& other) noexcept;

    const unsigned char* data() const { return data_; }
    std::size_t size() const { return size_; }

private:
    void close();

    const unsigned char* data_ = nullptr;
    std::size_t size_ = 0;
#ifdef _WIN32
    void* file_ = nullptr;
    void* mapping_ = nullptr;
#endif
};

}  // namespace hanseek
