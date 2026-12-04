#include "MappedFile.h"

#include <utility>

#include "Document.h"
#include "Utf.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace hanseek {

#ifdef _WIN32

MappedFile::MappedFile(const std::filesystem::path& file) {
    HANDLE f = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) throw ReadError("파일을 열 수 없습니다: " + pathToUtf8(file));
    LARGE_INTEGER size;
    if (!GetFileSizeEx(f, &size) || size.QuadPart == 0) {
        CloseHandle(f);
        throw ReadError("빈 파일입니다: " + pathToUtf8(file));
    }
    HANDLE m = CreateFileMappingW(f, nullptr, PAGE_READONLY, 0, 0, nullptr);
    void* p = m == nullptr ? nullptr : MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0);
    if (p == nullptr) {
        if (m != nullptr) CloseHandle(m);
        CloseHandle(f);
        throw ReadError("메모리 맵에 실패했습니다: " + pathToUtf8(file));
    }
    file_ = f;
    mapping_ = m;
    data_ = static_cast<const unsigned char*>(p);
    size_ = static_cast<std::size_t>(size.QuadPart);
}

void MappedFile::close() {
    if (data_ != nullptr) UnmapViewOfFile(data_);
    if (mapping_ != nullptr) CloseHandle(mapping_);
    if (file_ != nullptr) CloseHandle(file_);
    data_ = nullptr;
    mapping_ = nullptr;
    file_ = nullptr;
    size_ = 0;
}

#else

MappedFile::MappedFile(const std::filesystem::path& file) {
    int fd = ::open(file.c_str(), O_RDONLY);
    if (fd < 0) throw ReadError("파일을 열 수 없습니다: " + pathToUtf8(file));
    struct stat st;
    if (::fstat(fd, &st) != 0 || st.st_size == 0) {
        ::close(fd);
        throw ReadError("빈 파일입니다: " + pathToUtf8(file));
    }
    void* p = ::mmap(nullptr, static_cast<std::size_t>(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);  // 매핑 후 불필요
    if (p == MAP_FAILED) throw ReadError("메모리 맵에 실패했습니다: " + pathToUtf8(file));
    data_ = static_cast<const unsigned char*>(p);
    size_ = static_cast<std::size_t>(st.st_size);
}

void MappedFile::close() {
    if (data_ != nullptr) ::munmap(const_cast<unsigned char*>(data_), size_);
    data_ = nullptr;
    size_ = 0;
}

#endif

MappedFile::~MappedFile() { close(); }

MappedFile::MappedFile(MappedFile&& other) noexcept { *this = std::move(other); }

MappedFile& MappedFile::operator=(MappedFile&& other) noexcept {
    if (this == &other) return *this;
    close();
    std::swap(data_, other.data_);
    std::swap(size_, other.size_);
#ifdef _WIN32
    std::swap(file_, other.file_);
    std::swap(mapping_, other.mapping_);
#endif
    return *this;
}

}  // namespace hanseek
