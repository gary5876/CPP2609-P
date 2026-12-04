// 역색인: 토큰 -> 문단 번호 목록
// Index는 메모리 색인(생성, 갱신용), MappedIndex는 색인 파일 조회용
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Document.h"
#include "MappedFile.h"

namespace hanseek {

struct DocEntry {
    std::string path;
    std::string format;
    std::int64_t mtime = 0;       // 변경 판정용 수정 시각 (OS 고유 단위)
    std::uint64_t size = 0;
    std::uint32_t firstPara = 0;  // 첫 문단 번호
    std::uint32_t paraCount = 0;
    std::uint64_t hash = 0;       // 내용 해시 (FNV-1a 64)
    std::int64_t modified = 0;    // 날짜 필터용 수정 시각 (Unix 초)
    std::uint32_t length = 0;     // 토큰 수 (BM25 문서 길이)
};

// 추출 실패 파일. 미변경 시 재시도 생략용
struct FailedFile {
    std::string path;
    std::string reason;
    std::int64_t mtime = 0;
    std::uint64_t size = 0;
};

// 검색이 사용하는 색인 공통 인터페이스
class IndexView {
public:
    virtual ~IndexView() = default;

    virtual const std::vector<DocEntry>& documents() const = 0;
    virtual std::size_t paragraphCount() const = 0;
    virtual std::size_t tokenCount() const = 0;
    virtual std::string_view paragraph(std::uint32_t id) const = 0;
    virtual std::uint32_t paragraphPage(std::uint32_t id) const = 0;  // PDF 쪽 번호, 없으면 0
    // 토큰의 문단 번호 목록(오름차순). 토큰 없으면 false
    virtual bool postings(const std::string& token, std::vector<std::uint32_t>& out) const = 0;

    std::uint32_t paragraphDoc(std::uint32_t id) const;  // 문단 번호 -> 문서 번호
    double averageLength() const;                        // 평균 문서 길이

protected:
    IndexView() = default;
    IndexView(const IndexView&) = default;
    IndexView& operator=(const IndexView&) = default;
    IndexView(IndexView&&) = default;
    IndexView& operator=(IndexView&&) = default;
};

class Index : public IndexView {
public:
    const std::vector<DocEntry>& documents() const override { return docs_; }
    std::size_t paragraphCount() const override { return paras_.size(); }
    std::size_t tokenCount() const override;
    std::string_view paragraph(std::uint32_t id) const override { return paras_[id]; }
    std::uint32_t paragraphPage(std::uint32_t id) const override { return pages_[id]; }
    bool postings(const std::string& token, std::vector<std::uint32_t>& out) const override;

    void addDocument(const Document& doc, std::int64_t mtime, std::uint64_t size, std::uint64_t hash = 0,
                     std::int64_t modified = 0);
    // 다른 색인을 뒤에 결합
    void append(Index&& other);
    // 부분 색인들을 순서대로 결합. 토큰 구획별로 병렬 처리
    static Index merge(std::vector<Index>& parts, unsigned threads);
    // keep[i]가 참인 문서만 남김 (증분 색인)
    void retain(const std::vector<bool>& keep);
    void updateTimes(std::uint32_t doc, std::int64_t mtime, std::int64_t modified);

    std::vector<std::string>& roots() { return roots_; }
    const std::vector<std::string>& roots() const { return roots_; }
    std::vector<FailedFile>& failed() { return failed_; }
    const std::vector<FailedFile>& failed() const { return failed_; }

    void save(const std::filesystem::path& file) const;  // 임시 파일에 쓴 뒤 교체
    static Index load(const std::filesystem::path& file);

private:
    std::vector<std::string> roots_;  // 색인 대상 폴더
    std::vector<DocEntry> docs_;
    std::vector<FailedFile> failed_;
    std::vector<std::string> paras_;
    std::vector<std::uint32_t> pages_;
    using Postings = std::unordered_map<std::string, std::vector<std::uint32_t>>;
    static const std::size_t kShards = 64;  // 토큰 해시 기준 구획 (병렬 병합 단위)
    static std::size_t shardOf(const std::string& token);
    std::vector<Postings> shards_ = std::vector<Postings>(kShards);
};

// 색인 파일 메모리 맵 조회. 필요한 토큰과 문단만 읽음
class MappedIndex : public IndexView {
public:
    explicit MappedIndex(const std::filesystem::path& file);

    const std::vector<DocEntry>& documents() const override { return docs_; }
    std::size_t paragraphCount() const override { return paraCount_; }
    std::size_t tokenCount() const override { return tokenCount_; }
    std::string_view paragraph(std::uint32_t id) const override;
    std::uint32_t paragraphPage(std::uint32_t id) const override;
    bool postings(const std::string& token, std::vector<std::uint32_t>& out) const override;

    // 토큰 표의 i번째 토큰과 문단 목록 (전체 불러오기용)
    std::string tokenAt(std::size_t i, std::vector<std::uint32_t>& out) const;

    const std::vector<std::string>& roots() const { return roots_; }
    const std::vector<FailedFile>& failed() const { return failed_; }

private:
    const unsigned char* at(std::uint64_t offset, std::uint64_t length) const;  // 범위 검사
    std::string_view tokenName(std::size_t i) const;
    void decodePostings(std::size_t i, std::vector<std::uint32_t>& out) const;

    MappedFile file_;
    std::vector<std::string> roots_;
    std::vector<DocEntry> docs_;
    std::vector<FailedFile> failed_;
    std::size_t paraCount_ = 0;
    std::size_t tokenCount_ = 0;
    std::uint64_t pagesOff_ = 0, paraOff_ = 0, textOff_ = 0, tokenOff_ = 0, nameOff_ = 0, postOff_ = 0, endOff_ = 0;
};

}  // namespace hanseek
