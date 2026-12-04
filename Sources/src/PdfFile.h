// PDF 파일 구조: 객체, 상호 참조 표, 스트림 해제
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace hanseek {

class PdfCrypt;

struct PdfObject {
    enum class Type { kNull, kBool, kNumber, kString, kName, kArray, kDict, kRef, kKeyword };

    Type type = Type::kNull;
    double number = 0;   // 숫자, 참/거짓, 참조 객체 번호
    int generation = 0;  // 참조 세대 번호
    std::string text;    // 문자열, 이름, 연산자
    std::vector<PdfObject> items;
    std::map<std::string, PdfObject> dict;
    bool isStream = false;
    std::size_t streamPos = 0;     // 스트림 시작 위치 (파일 기준)
    int owner = 0, ownerGen = 0;   // 복호화용 객체 번호

    bool isNull() const { return type == Type::kNull; }
    bool isNumber() const { return type == Type::kNumber; }
    bool isString() const { return type == Type::kString; }
    bool isName() const { return type == Type::kName; }
    bool isArray() const { return type == Type::kArray; }
    bool isDict() const { return type == Type::kDict; }
    bool isRef() const { return type == Type::kRef; }
    bool isKeyword(const char* k) const { return type == Type::kKeyword && text == k; }
    long integer() const { return number > 2e9 ? 2000000000L : number < -2e9 ? -2000000000L : static_cast<long>(number); }
    const PdfObject& get(const std::string& key) const;  // 없으면 null 객체
};

// PDF 문법 해석기. 파일 본문과 콘텐츠 스트림에 공용
class PdfLexer {
public:
    PdfLexer(const unsigned char* data, std::size_t size, std::size_t pos = 0) : data_(data), size_(size), pos_(pos) {}

    bool atEnd();  // 공백, 주석을 건너뛴 뒤 끝인지
    std::size_t pos() const { return pos_; }
    void seek(std::size_t pos) { pos_ = pos < size_ ? pos : size_; }
    PdfObject next(bool allowRefs, int depth = 0);
    std::size_t streamStart();  // stream 키워드 뒤 줄바꿈 건너뛰기
    void skipInlineImage();     // ID 뒤부터 EI까지

private:
    void skipSpace();
    PdfObject readNumber();
    PdfObject readString();
    PdfObject readHexString();
    PdfObject readName();

    const unsigned char* data_;
    std::size_t size_;
    std::size_t pos_;
};

class PdfFile {
public:
    explicit PdfFile(std::vector<unsigned char> bytes);
    ~PdfFile();

    const PdfObject& resolve(const PdfObject& o);                     // 참조 따라가기
    const PdfObject& get(const PdfObject& dict, const std::string& key);  // 값을 꺼내 참조까지 해석
    std::vector<unsigned char> streamData(const PdfObject& stream);   // 필터를 푼 내용
    std::vector<PdfObject> pages();                                   // 쪽 목록 (Resources 상속 반영)

private:
    struct Entry {
        int kind = 0;  // 1: 파일 위치, 2: 객체 스트림 안
        std::size_t offset = 0;
        int index = 0;
    };

    void readXrefChain(std::size_t pos);
    bool readXrefTable(PdfLexer& lex, PdfObject& trailer);
    bool readXrefStream(std::size_t pos, PdfObject& trailer);
    void setupCrypt();
    void rebuildXref();  // 손상 파일: "N G obj"를 찾아 표 복원
    PdfObject parseIndirect(std::size_t pos, int expected);
    PdfObject loadObject(int number);
    void decryptStrings(PdfObject& o, int number, int generation);
    void walkPages(const PdfObject& node, PdfObject resources, std::vector<PdfObject>& out, std::vector<int>& path);

    std::vector<unsigned char> bytes_;
    std::unordered_map<int, Entry> xref_;
    std::unordered_map<int, PdfObject> cache_;
    std::unordered_map<int, std::vector<PdfObject>> objectStreams_;
    std::unordered_map<int, std::vector<int>> objectStreamNumbers_;
    std::vector<int> loading_;  // 순환 참조 방지
    PdfObject trailer_;
    std::unique_ptr<PdfCrypt> crypt_;
};

}  // namespace hanseek
