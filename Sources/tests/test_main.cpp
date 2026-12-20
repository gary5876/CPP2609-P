// HanSeek 단위 테스트
// 사용법: hanseek_tests <fixtures 폴더>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include "Document.h"
#include "GuiServer.h"
#include "HttpServer.h"
#include "Index.h"
#include "Indexer.h"
#include "Json.h"
#include "McpServer.h"
#include "PdfCrypt.h"
#include "PdfFont.h"
#include "Readers.h"
#include "Searcher.h"
#include "Tokenizer.h"
#include "Utf.h"

using namespace hanseek;

namespace {

int g_failed = 0;
int g_checks = 0;
std::string g_fixtures = "tests/fixtures";

#define CHECK(cond)                                                                   \
    do {                                                                              \
        ++g_checks;                                                                   \
        if (!(cond)) {                                                                \
            ++g_failed;                                                               \
            std::cout << "    실패: " << #cond << " (" << __FILE__ << ":" << __LINE__ << ")\n"; \
        }                                                                             \
    } while (0)

bool contains(const std::vector<std::string>& v, const std::string& s) {
    for (const auto& x : v) {
        if (x == s) return true;
    }
    return false;
}

bool anyParagraphHas(const Document& d, const std::string& s) {
    for (const auto& p : d.paragraphs) {
        if (p.find(s) != std::string::npos) return true;
    }
    return false;
}

std::filesystem::path fixture(const std::string& name) {
    return utf8ToPath(g_fixtures) / utf8ToPath(name);
}

// ---------------- 인코딩 ----------------
Bytes bytesOf(const std::string& s) { return Bytes(s.begin(), s.end()); }

std::string hex(const Bytes& b) {
    std::string out;
    for (unsigned char c : b) {
        out += "0123456789abcdef"[c >> 4];
        out += "0123456789abcdef"[c & 15];
    }
    return out;
}


void testUtf() {
    // "가A" = UTF-16LE 00 AC 41 00
    const unsigned char u16[] = {0x00, 0xAC, 0x41, 0x00};
    CHECK(utf16leToUtf8(u16, 4) == "가A");
    // 서로게이트 쌍: U+1F600
    const unsigned char emoji[] = {0x3D, 0xD8, 0x00, 0xDE};
    CHECK(utf16leToUtf8(emoji, 4) == "\xF0\x9F\x98\x80");
    CHECK(u32ToUtf8(utf8ToU32("한글 HWP")) == "한글 HWP");
    CHECK(utf8ToU32("한글").size() == 2);
    CHECK(toLowerAscii("HWP 한글") == "hwp 한글");
}

void testKoreanEncodings() {
    CHECK(isValidUtf8("한글 abc") && isValidUtf8("") && isValidUtf8("a"));
    CHECK(!isValidUtf8("\xC7\xD1") && !isValidUtf8("\xED\x95") && !isValidUtf8("\xC0\x80"));
    CHECK(cp949ToUtf8("\xC7\xD1\xB1\xDB HWP") == "한글 HWP");
    CHECK(cp949ToUtf8("\x8C\x63") == "똠");  // CP949 확장 글자
    CHECK(cp949ToUtf8("\xC7") == "\xEF\xBF\xBD");
    CHECK(composeHangul("\xE1\x84\x92\xE1\x85\xA1\xE1\x86\xAB\xE1\x84\x80\xE1\x85\xB3\xE1\x86\xAF") == "한글");
    CHECK(composeHangul("그대로 abc") == "그대로 abc");
    CHECK(parseQuery("\xE1\x84\x80\xE1\x85\xA1").terms[0] == "가");
    // 텍스트 파일 인코딩 판별
    Document cp = TextReader().parse("a.txt", {0xC7, 0xD1, 0xB1, 0xDB});
    CHECK(cp.paragraphs.size() == 1 && cp.paragraphs[0] == "한글");
    Document u16 = TextReader().parse("a.txt", {0xFF, 0xFE, 0x00, 0xAC, 0x41, 0x00});
    CHECK(u16.paragraphs.size() == 1 && u16.paragraphs[0] == "가A");
}

// ---------------- 토큰화 ----------------
void testTokenizer() {
    std::vector<std::string> t = tokenize("예산을 집행");
    CHECK(contains(t, "예산"));
    CHECK(contains(t, "산을"));
    CHECK(contains(t, "집행"));
    CHECK(t.size() == 3);
    CHECK(tokenize("법").size() == 1);  // 한 글자 구간은 그대로
    std::vector<std::string> e = tokenize("HWP 5.0 Document");
    CHECK(contains(e, "hwp"));
    CHECK(contains(e, "5"));
    CHECK(contains(e, "document"));
    CHECK(uniqueTokens("예산 예산 예산").size() == 1);
    CHECK(tokenize("  ,.!  ").empty());
}

// ---------------- HWP 레코드 해석 ----------------
void testParaText() {
    // "가" + 탭(8글자 묶음 제어 문자) + "나" + 문단 끝(13)
    std::vector<unsigned char> b = {0x00, 0xAC};
    b.push_back(9);
    b.push_back(0);
    for (int i = 0; i < 7; ++i) {  // 제어 문자 뒤 7글자(14바이트)는 건너뛰어야 한다
        b.push_back(0x41);
        b.push_back(0);
    }
    b.push_back(0x98);
    b.push_back(0xB0);
    b.push_back(13);
    b.push_back(0);
    CHECK(HwpReader::decodeParaText(b.data(), b.size()) == "가 나");

    // 레코드 묶음: PARA_TEXT(67) 레코드 하나
    std::vector<unsigned char> rec;
    std::uint32_t header = 67 | (0u << 10) | (4u << 20);  // 크기 4바이트
    for (int i = 0; i < 4; ++i) rec.push_back(static_cast<unsigned char>(header >> (8 * i)));
    rec.insert(rec.end(), {0x00, 0xAC, 0x41, 0x00});
    Document d;
    HwpReader::parseSection(rec, d);
    CHECK(d.paragraphs.size() == 1);
    CHECK(!d.paragraphs.empty() && d.paragraphs[0] == "가A");
}

// ---------------- HWPX XML 해석 ----------------
void testHwpxXml() {
    std::string xml =
        "<hs:sec xmlns:hp='x'><hp:p><hp:run><hp:t>첫 문단 &amp; 기호</hp:t></hp:run></hp:p>"
        "<hp:p><hp:run><hp:t>둘째<hp:tab/>문단</hp:t></hp:run></hp:p>"
        "<hp:p><hp:run><hp:t/></hp:run></hp:p></hs:sec>";
    Document d;
    HwpxReader::parseSectionXml(xml, d);
    CHECK(d.paragraphs.size() == 2);  // 빈 문단은 빠진다
    CHECK(d.paragraphs.size() == 2 && d.paragraphs[0] == "첫 문단 & 기호");
    CHECK(d.paragraphs.size() == 2 && d.paragraphs[1] == "둘째 문단");
    CHECK(decodeXmlEntities("&lt;&#44032;&#xAC01;&gt;") == "<가각>");
}

// ---------------- 실제 파일 읽기 ----------------
void testHwpFile() {
    ReaderRegistry reg;
    Document d = reg.read(fixture("form.hwp"));
    CHECK(d.format == "hwp");
    CHECK(d.paragraphs.size() == 37);
    CHECK(!d.paragraphs.empty() && d.paragraphs[0] == "교과구분 정정 신청서");
    CHECK(anyParagraphHas(d, "2. 교과구분 변경 신청 내역"));
    CHECK(anyParagraphHas(d, "교과목코드"));  // 표 안의 글자
}

// 배포용 문서 (본문이 AES-128로 암호화된 ViewText 섹션)
void testDistributionHwp() {
    Document d = ReaderRegistry().read(fixture("distribution.hwp"));
    CHECK(d.paragraphs.size() == 52);
    CHECK(!d.paragraphs.empty() && d.paragraphs[0] == "강남세움복지관 공고 제 2024-08호");
    CHECK(anyParagraphHas(d, "시설관리원 용역업체 선정 입찰공고"));
    CHECK(hex(aesEcbDecrypt(Bytes(16, 0), Bytes(16, 0))) == "140f0f1011b5223d79587717ffd9ec3a");
}

// 머리부가 깨진 HWP: 비정상 종료 없이 예외
void testBrokenHwp() {
    std::vector<unsigned char> good = readAllBytes(fixture("form.hwp"));
    for (std::size_t at : {std::size_t(0x1E), std::size_t(0x20), std::size_t(0x21)}) {
        std::vector<unsigned char> bad = good;
        bad[at] = 192;
        bool threw = false;
        try {
            HwpReader().parse("bad.hwp", bad);
        } catch (const ReadError&) {
            threw = true;
        }
        CHECK(threw);
    }
    for (std::size_t n = 0; n < good.size(); n += 509) {  // 잘린 파일
        try {
            HwpReader().parse("cut.hwp", std::vector<unsigned char>(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(n)));
        } catch (const ReadError&) {
        }
    }
}

void testHwpxFile() {
    ReaderRegistry reg;
    Document d = reg.read(fixture("form.hwpx"));
    CHECK(d.format == "hwpx");
    CHECK(!d.paragraphs.empty() && d.paragraphs[0] == "교과구분 정정 신청서");
    CHECK(anyParagraphHas(d, "교과목코드"));
    // 같은 문서를 HWP와 HWPX로 읽은 결과가 같아야 한다.
    Document h = reg.read(fixture("form.hwp"));
    CHECK(d.paragraphs == h.paragraphs);
}

void testUnsupported() {
    ReaderRegistry reg;
    CHECK(reg.find(utf8ToPath("a.docx")) == nullptr);
    CHECK(reg.find(utf8ToPath("A.HWP")) != nullptr);  // 대문자 확장자
    bool threw = false;
    try {
        reg.read(fixture("sample.txt").replace_extension(".hwp"));  // 없는 파일
    } catch (const ReadError&) {
        threw = true;
    }
    CHECK(threw);
    threw = false;
    try {
        HwpReader().read(fixture("sample.txt"));  // HWP가 아닌 파일
    } catch (const ReadError&) {
        threw = true;
    }
    CHECK(threw);
}

// ---------------- PDF ----------------
// 본문 연산자를 담은 최소 PDF 생성. 상호 참조 표는 일부러 틀린 위치
std::string miniPdf(const std::string& content) {
    return "%PDF-1.4\n1 0 obj <</Type/Catalog/Pages 2 0 R>> endobj\n"
           "2 0 obj <</Type/Pages/Kids[3 0 R]/Count 1/Resources<</Font<</F1 5 0 R>>>>>> endobj\n"
           "3 0 obj <</Type/Page/Parent 2 0 R/Contents 4 0 R>> endobj\n"
           "4 0 obj <</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream endobj\n"
           "5 0 obj <</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding>> endobj\n"
           "trailer <</Root 1 0 R>>\nstartxref\n99999\n%%EOF";
}

std::vector<std::string> pdfParagraphs(const std::string& pdf) {
    return PdfReader().parse("a.pdf", bytesOf(pdf)).paragraphs;
}

void testPdfFile() {
    ReaderRegistry reg;
    Document d = reg.read(fixture("pdf/notice.pdf"));
    CHECK(d.format == "pdf" && d.paragraphs.size() == 4 && d.pages.size() == 4);
    CHECK(!d.paragraphs.empty() && d.paragraphs[0] == "동아리 예산 집행 안내");
    CHECK(anyParagraphHas(d, "7일 안에 제출해야 하며"));  // 줄이 바뀌는 자리
    CHECK(d.pages.size() == 4 && d.pages[0] == 1 && d.pages[3] == 2);
    for (const char* name : {"objstm", "rc4_40", "rc4_128", "aes128", "aes256r5", "aes256"}) {
        CHECK(reg.read(fixture(std::string("pdf/notice_") + name + ".pdf")).paragraphs == d.paragraphs);
    }
    std::string reason;
    try {
        reg.read(fixture("pdf/notice_locked.pdf"));
    } catch (const ReadError& e) {
        reason = e.what();
    }
    CHECK(reason == "암호가 걸린 문서입니다");
}

void testPdfContent() {
    // 이스케이프, 8진수, 자간 배열, 줄 이동
    std::vector<std::string> p = pdfParagraphs(miniPdf(
        "BT /F1 12 Tf 72 700 Td (Hello \\(HWP\\)) Tj 0 -30 Td [(Wo) -20 (rld) -600 (Ne\\170t)] TJ ET"));
    CHECK(p.size() == 2 && p[0] == "Hello (HWP)" && p[1] == "World Next");
    // 겹쳐 찍어 굵게 만든 글자는 한 번만
    p = pdfParagraphs(miniPdf("BT /F1 12 Tf 72 700 Td (Bold) Tj ET BT /F1 12 Tf 72.3 700 Td (Bold) Tj ET"));
    CHECK(p.size() == 1 && p[0] == "Bold");
    // 글꼴의 Differences, WinAnsi 문자
    p = pdfParagraphs(miniPdf("BT /F1 12 Tf 72 700 Td (AB) Tj ET").replace(
        miniPdf("BT /F1 12 Tf 72 700 Td (AB) Tj ET").find("/Encoding/WinAnsiEncoding"), 25,
        "/Encoding<</Differences[65/uniAC00/eacute]>>"));
    CHECK(p.size() == 1 && p[0] == "가é");
    p = pdfParagraphs(miniPdf("BT /F1 12 Tf 72 700 Td (A\\200) Tj ET"));
    CHECK(p.size() == 1 && p[0] == "A€");
    // 그림 자료를 본문으로 읽지 않음
    p = pdfParagraphs(miniPdf("BI /W 2 /H 2 ID (junk) Tj EI BT /F1 12 Tf 72 700 Td (After) Tj ET"));
    CHECK(p.size() == 1 && p[0] == "After");
    // 깨진 입력
    for (const std::string& bad : {std::string("%PDF-1.4"), std::string("not a pdf"), std::string("%PDF-1.4\n1 0 obj <<"),
                                   std::string("%PDF-1.4 trailer<</Root 1 0 R>> 1 0 obj 1 0 R endobj")}) {
        bool threw = false;
        try {
            pdfParagraphs(bad);
        } catch (const ReadError&) {
            threw = true;
        }
        CHECK(threw);
    }
    CHECK(glyphNameToUtf8("eacute") == "é" && glyphNameToUtf8("uniAC00") == "가" && glyphNameToUtf8("g123").empty());
    // 순환하는 쪽 목록
    CHECK(pdfParagraphs(miniPdf("BT ET").replace(miniPdf("BT ET").find("[3 0 R]"), 7, "[2 0 R 3 0 R]")).empty());
}

void testPdfCMap() {
    PdfCMap m;
    m.parse(bytesOf("1 begincodespacerange <0000> <FFFF> endcodespacerange "
                    "1 beginbfchar <0003> <AC00> endbfchar "
                    "2 beginbfrange <0010> <0012> <AC01> <0020> <0021> [<D55C> <AE00>] endbfrange"));
    std::string s;
    CHECK(m.lookup(3, s) && s == "가");
    CHECK(m.lookup(0x12, s) && s == "갃");
    CHECK(m.lookup(0x21, s) && s == "글");
    CHECK(!m.lookup(0x99, s));
    CHECK(m.codeLength(std::string("\0\3", 2), 0) == 2);
}

// 공개 시험 벡터 (RFC 1321, RFC 6229, FIPS 180-4, FIPS 197)
void testPdfCrypt() {
    CHECK(hex(md5({})) == "d41d8cd98f00b204e9800998ecf8427e");
    CHECK(hex(md5(bytesOf("abc"))) == "900150983cd24fb0d6963f7d28e17f72");
    CHECK(hex(sha2(bytesOf("abc"), 256)) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(hex(sha2(bytesOf("abc"), 384)).substr(0, 32) == "cb00753f45a35e8bb5a03d699ac65007");
    CHECK(hex(sha2(bytesOf("abc"), 512)).substr(0, 32) == "ddaf35a193617abacc417349ae204131");
    CHECK(hex(rc4(bytesOf("Key"), bytesOf("Plaintext"))) == "bbf316e8d940af0ad3");
    Bytes key, plain;
    for (int i = 0; i < 16; ++i) {
        key.push_back(static_cast<unsigned char>(i));
        plain.push_back(static_cast<unsigned char>(i * 17));
    }
    Bytes cipher = aesCbcEncrypt(key, Bytes(16, 0), plain);
    CHECK(hex(cipher) == "69c4e0d86a7b0430d8cdb78070b4c55a");
    CHECK(aesCbcDecrypt(key, Bytes(16, 0), cipher) == plain);
}

// ---------------- 색인과 검색 ----------------
Index makeIndex() {
    Index idx;
    Document a{"a.hwp", "hwp", {"2026년 예산을 집행한 결과", "회의록 작성"}, {}};
    Document b{"b.hwp", "hwp", {"예산 계획", "추경 예산 편성"}, {}};
    Document c{"c.hwpx", "hwpx", {"집행 내역", "HWP Viewer 설치"}, {}};
    idx.addDocument(a, 1, 10);
    idx.addDocument(b, 2, 20);
    idx.addDocument(c, 3, 30);
    return idx;
}

std::vector<std::string> paths(const IndexView& idx, const SearchResult& r) {
    std::vector<std::string> out;
    for (const auto& h : r.hits) out.push_back(idx.documents()[h.doc].path);
    return out;
}

void testSearch() {
    Index idx = makeIndex();
    // 조사가 붙은 "예산을"도 "예산"으로 찾는다.
    std::vector<std::string> r = paths(idx, search(idx, parseQuery("예산")));
    CHECK(r.size() == 2 && contains(r, "a.hwp") && contains(r, "b.hwp"));
    // AND: 두 단어가 모두 들어 있는 문서만
    r = paths(idx, search(idx, parseQuery("예산 집행")));
    CHECK(r.size() == 1 && r[0] == "a.hwp");
    // 제외어
    r = paths(idx, search(idx, parseQuery("예산 -추경")));
    CHECK(r.size() == 1 && r[0] == "a.hwp");
    // 구문: "예산 계획"은 b에만 있다
    r = paths(idx, search(idx, parseQuery("\"예산 계획\"")));
    CHECK(r.size() == 1 && r[0] == "b.hwp");
    // 영문은 대소문자를 가리지 않는다.
    r = paths(idx, search(idx, parseQuery("viewer")));
    CHECK(r.size() == 1 && r[0] == "c.hwpx");
    // bigram 순서가 달라도 실제 문자열이 없으면 결과에서 뺀다: "산예"
    CHECK(search(idx, parseQuery("산예")).hits.empty());
    // 한 글자 검색
    CHECK(search(idx, parseQuery("록")).hits.size() == 1);
    // 없는 단어
    CHECK(search(idx, parseQuery("없는단어")).hits.empty());
    // limit
    SearchResult lim = search(idx, parseQuery("예산"), 1);
    CHECK(lim.hits.size() == 1 && lim.totalDocs == 2);
}

void testQueryParse() {
    Query q = parseQuery("예산  \"집행 결과\" -추경 HWP");
    CHECK(q.terms.size() == 3);
    CHECK(q.terms.size() == 3 && q.terms[1] == "집행 결과");
    CHECK(q.excludes.size() == 1 && q.excludes[0] == "추경");
    CHECK(parseQuery("   ").terms.empty());
}

void testSnippet() {
    std::string s = makeSnippet("2026년 예산을 집행한 결과", {"예산"}, "[", "]");
    CHECK(s == "2026년 [예산]을 집행한 결과");
    std::string longText(200, 'x');
    std::string s2 = makeSnippet(longText + "예산" + longText, {"예산"}, "[", "]", 5);
    CHECK(s2 == "...xxxxx[예산]xxxxxxxx...");
}

void testSaveLoad() {
    Index idx = makeIndex();
    std::filesystem::path tmp = std::filesystem::temp_directory_path() / "hanseek_test.idx";
    idx.save(tmp);
    Index loaded = Index::load(tmp);
    MappedIndex mapped(tmp);
    CHECK(loaded.documents().size() == 3);
    CHECK(loaded.paragraphCount() == idx.paragraphCount());
    CHECK(loaded.tokenCount() == idx.tokenCount());
    CHECK(loaded.documents()[2].path == "c.hwpx" && loaded.documents()[2].mtime == 3);
    std::vector<std::string> r = paths(loaded, search(loaded, parseQuery("예산 집행")));
    CHECK(r.size() == 1 && r[0] == "a.hwp");
    // 메모리 맵 조회 결과가 메모리 색인과 동일
    CHECK(mapped.tokenCount() == idx.tokenCount() && mapped.paragraphCount() == idx.paragraphCount());
    for (std::uint32_t i = 0; i < idx.paragraphCount(); ++i) {
        CHECK(mapped.paragraph(i) == idx.paragraph(i) && mapped.paragraphDoc(i) == idx.paragraphDoc(i));
    }
    for (const char* q : {"예산", "집행", "viewer", "록", "없는단어", "예산 -추경"}) {
        CHECK(paths(mapped, search(mapped, parseQuery(q))) == paths(idx, search(idx, parseQuery(q))));
    }
    mapped = MappedIndex(tmp);  // 이동 대입 후에도 유효
    CHECK(mapped.paragraph(0) == idx.paragraph(0));
}

// 잘리거나 깨진 색인 파일은 예외 처리
void testBrokenIndexFile() {
    std::filesystem::path tmp = std::filesystem::temp_directory_path() / "hanseek_broken.idx";
    makeIndex().save(tmp);
    std::vector<unsigned char> good = readAllBytes(tmp);
    auto opens = [&](const std::vector<unsigned char>& bytes) {
        std::ofstream(tmp, std::ios::binary | std::ios::trunc)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        try {
            Index::load(tmp);
            return true;
        } catch (const ReadError&) {
            return false;
        }
    };
    CHECK(opens(good));
    bool anyOpened = false;
    for (std::size_t n = 0; n < good.size(); ++n) {  // 모든 길이로 자르기
        anyOpened = anyOpened || opens(std::vector<unsigned char>(good.begin(), good.begin() + static_cast<long>(n)));
    }
    CHECK(!anyOpened);
    std::vector<unsigned char> other = good;
    other[0] = 'X';
    CHECK(!opens(other));  // 다른 파일
    other = good;
    other[4] = 1;
    CHECK(!opens(other));  // 이전 버전
    for (std::size_t i = 0; i < good.size(); ++i) {  // 한 바이트씩 훼손, 비정상 종료 없음
        other = good;
        other[i] ^= 0xFF;
        opens(other);
    }
    std::filesystem::remove(tmp);
}

void testBuildIndex() {
    IndexReport report;
    Index idx = buildIndex(utf8ToPath(g_fixtures), report);
    CHECK(report.scanned == 13);  // HWP 2개, HWPX, TXT, MD, PDF 8개
    CHECK(report.indexed == 12);
    CHECK(report.failures.size() == 1);  // 열기 암호가 있는 PDF
    CHECK(search(idx, parseQuery("교과목코드")).totalDocs == 2);
    CHECK(search(idx, parseQuery("HanSeek")).totalDocs == 8);  // sample.txt, PDF 7개
}

// 임시 폴더: 생성자에서 만들고 소멸자에서 삭제
class TempDir {
public:
    explicit TempDir(const std::string& name) : path_(std::filesystem::temp_directory_path() / utf8ToPath(name)) {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    const std::filesystem::path& path() const { return path_; }
    std::filesystem::path write(const std::string& name, const std::string& text) const {
        std::filesystem::path p = path_ / utf8ToPath(name);
        std::filesystem::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary | std::ios::trunc) << text;
        return p;
    }

private:
    std::filesystem::path path_;
};

std::string fileBytes(const std::filesystem::path& p) {
    std::vector<unsigned char> b = readAllBytes(p);
    return std::string(b.begin(), b.end());
}

// 스레드 수와 무관하게 색인 파일이 바이트까지 동일
void testThreads() {
    TempDir dir("hanseek_test_threads");
    for (int i = 0; i < 200; ++i) {
        dir.write("문서" + std::to_string(i) + ".txt", "공통 본문 " + std::to_string(i) + "\n예산 집행 내역\n");
    }
    std::string first;
    for (unsigned threads : {1u, 2u, 4u, 8u}) {
        IndexOptions options;
        options.threads = threads;
        IndexReport report;
        Index idx = buildIndex(dir.path(), report, options);
        CHECK(report.indexed == 200 && report.threads == threads);
        std::filesystem::path out = std::filesystem::temp_directory_path() / "hanseek_threads.idx";
        idx.save(out);
        std::string bytes = fileBytes(out);
        if (first.empty()) first = bytes;
        CHECK(bytes == first);
        std::filesystem::remove(out);
    }
}

void testIncremental() {
    TempDir dir("hanseek_test_incremental");
    dir.write("가.txt", "예산 계획");
    std::filesystem::path b = dir.write("나.txt", "회의록");
    std::filesystem::path c = dir.write("하위/다.txt", "장학금");
    dir.write("깨짐.hwp", "HWP 아님");
    IndexReport r1;
    Index idx = updateIndex(Index(), {dir.path()}, r1);
    CHECK(r1.added == 3 && r1.changed && r1.failures.size() == 1);

    // 변경 없음: 실패 파일도 재시도 안 함
    IndexReport r2;
    idx = updateIndex(std::move(idx), {dir.path()}, r2);
    CHECK(!r2.changed && r2.unchanged == 3 && r2.failures.size() == 1);

    // 수정 시각만 변경: 해시가 같으므로 재사용
    std::filesystem::last_write_time(b, std::filesystem::last_write_time(b) + std::chrono::hours(1));
    IndexReport r3;
    idx = updateIndex(std::move(idx), {dir.path()}, r3);
    CHECK(r3.changed && r3.unchanged == 3 && r3.updated == 0);
    IndexReport r3b;
    idx = updateIndex(std::move(idx), {dir.path()}, r3b);
    CHECK(!r3b.changed);

    // 변경, 삭제, 신규
    dir.write("나.txt", "감사 보고서 전문");
    std::filesystem::remove(c);
    dir.write("라.txt", "신규 예산");
    IndexReport r4;
    idx = updateIndex(std::move(idx), {dir.path()}, r4);
    CHECK(r4.added == 1 && r4.updated == 1 && r4.removed == 1 && r4.unchanged == 1 && r4.indexed == 3);
    CHECK(search(idx, parseQuery("회의록")).hits.empty());
    CHECK(search(idx, parseQuery("장학금")).hits.empty());
    CHECK(search(idx, parseQuery("감사")).hits.size() == 1);
    CHECK(search(idx, parseQuery("예산")).hits.size() == 2);

    // 갱신한 색인과 새로 만든 색인의 검색 결과 동일
    IndexReport r5;
    Index clean = buildIndex(dir.path(), r5);
    CHECK(clean.tokenCount() == idx.tokenCount() && clean.paragraphCount() == idx.paragraphCount());
    for (const char* q : {"예산", "감사", "보고서", "신규"}) {
        CHECK(paths(clean, search(clean, parseQuery(q))) == paths(idx, search(idx, parseQuery(q))));
    }

    // 다른 폴더 추가 시 기존 폴더 유지, 사라진 폴더는 색인 유지
    TempDir other("hanseek_test_incremental2");
    other.write("마.txt", "예산 외부");
    IndexReport r6;
    idx = updateIndex(std::move(idx), {other.path()}, r6);
    CHECK(r6.added == 1 && r6.removed == 0 && idx.roots().size() == 2);
    CHECK(search(idx, parseQuery("예산")).hits.size() == 3);
    std::filesystem::remove_all(other.path());
    IndexReport r7;
    idx = updateIndex(std::move(idx), {dir.path(), other.path()}, r7);
    CHECK(r7.missingRoots.size() == 1 && r7.removed == 0);
    CHECK(search(idx, parseQuery("외부")).hits.size() == 1);
}

void testBm25() {
    // 손으로 계산한 값과 비교: N=3, df=2, 문서 길이 4, 2, 6
    Index idx;
    idx.addDocument({"a.txt", "txt", {"예산 집행 결과 보고"}, {}}, 0, 0);
    idx.addDocument({"b.txt", "txt", {"예산 예산"}, {}}, 0, 0);
    idx.addDocument({"c.txt", "txt", {"회의 일정 장소 안내 참석 명단"}, {}}, 0, 0);
    CHECK(idx.documents()[0].length == 4 && idx.documents()[1].length == 2 && idx.documents()[2].length == 6);
    SearchResult r = search(idx, parseQuery("예산"));
    double idf = std::log(1.0 + (3 - 2 + 0.5) / (2 + 0.5));
    double a = idf * 1 * 2.2 / (1 + 1.2 * (0.25 + 0.75 * 4 / 4.0));
    double b = idf * 2 * 2.2 / (2 + 1.2 * (0.25 + 0.75 * 2 / 4.0));
    CHECK(r.hits.size() == 2 && r.hits[0].doc == 1);  // 짧고 많이 나온 문서 우선
    CHECK(r.hits.size() == 2 && std::abs(r.hits[0].score - b) < 1e-9 && std::abs(r.hits[1].score - a) < 1e-9);

    // 긴 문서에 한 번 나온 것보다 짧은 문서에 한 번 나온 것이 앞
    Index idx2;
    Document longDoc{"긴.txt", "txt", {"예산"}, {}};
    for (int i = 0; i < 100; ++i) longDoc.paragraphs.push_back("다른 내용 " + std::to_string(i));
    idx2.addDocument(longDoc, 0, 0);
    idx2.addDocument({"짧은.txt", "txt", {"예산 안내"}, {}}, 0, 0);
    CHECK(paths(idx2, search(idx2, parseQuery("예산"))).front() == "짧은.txt");

    // 두 검색어가 함께 나온 문단이 미리보기 맨 앞
    Index idx3;
    idx3.addDocument({"d.txt", "txt", {"예산 편성", "집행 일정", "예산 집행 결과"}, {}}, 0, 0);
    SearchResult r3 = search(idx3, parseQuery("예산 집행"));
    CHECK(r3.hits.size() == 1 && r3.hits[0].paragraphs.size() == 3 && r3.hits[0].paragraphs[0] == 2);

    // "한 글자" 구간이 따로 있어도 긴 낱말 안의 글자까지 검색
    Index idx4;
    idx4.addDocument({"e.txt", "txt", {"법 개정"}, {}}, 0, 0);
    idx4.addDocument({"f.txt", "txt", {"민법 총칙"}, {}}, 0, 0);
    CHECK(search(idx4, parseQuery("법")).totalDocs == 2);
}

void testFilter() {
    Index idx;
    std::int64_t nov1 = 0, nov10 = 0;
    CHECK(parseDate("2026-11-01", nov1) && parseDate("2026-11-10", nov10));
    idx.addDocument({"/문서/a.hwp", "hwp", {"예산"}, {}}, 0, 0, 0, nov1);
    idx.addDocument({"/문서/b.pdf", "pdf", {"예산"}, {}}, 0, 0, 0, nov10 + 3600);
    idx.addDocument({"/문서2/c.hwp", "hwp", {"예산"}, {}}, 0, 0, 0, nov10);
    auto count = [&](const Filter& f) { return search(idx, parseQuery("예산"), 20, f).totalDocs; };
    Filter f;
    CHECK(count(f) == 3);
    CHECK(parseFormats("hwp,,PDF") == (std::vector<std::string>{"hwp", "pdf"}) && parseFormats("").empty());
    f.formats = {"hwp"};
    CHECK(count(f) == 2);
    f.formats = {"hwp", "pdf"};
    CHECK(count(f) == 3);
    f = Filter();
    f.folder = "/문서";
    CHECK(count(f) == 2);  // "/문서2"는 제외
    f = Filter();
    f.after = nov10;
    CHECK(count(f) == 2);
    f = Filter();
    CHECK(parseDate("2026-11-09", f.before, 1) && count(f) == 1);
    CHECK(parseDate("2026-11-10", f.before, 1) && count(f) == 3);  // 그날 오후 문서 포함
    std::int64_t dummy = 0;
    CHECK(!parseDate("2026-02-30", dummy) && !parseDate("2026/11/01", dummy) && !parseDate("내일", dummy));
    CHECK(parseDate("2028-02-29", dummy));
}

void testJson() {
    Json j = Json::parse(" {\"a\": [1, -2.5e1, true, null], \"한글\": \"줄\\n\\uAC00\\uD83D\\uDE00\"} ");
    CHECK(j["a"].items().size() == 4 && j["a"].items()[1].asNumber() == -25);
    CHECK(j["한글"].asString() == "줄\n가\xF0\x9F\x98\x80");
    CHECK(j["없음"].isNull() && !j.has("없음"));
    CHECK(Json::parse(j.dump()).dump() == j.dump());
    CHECK(Json("\x01\"\\").dump() == "\"\\u0001\\\"\\\\\"");
    CHECK(isValidUtf8(Json("\xFF깨짐").dump()));
    CHECK(Json(3).dump() == "3" && Json(0.5).dump() == "0.5");
    for (const char* bad : {"", "{", "[1,]", "{\"a\"}", "01", "tru", "\"\\x\"", "1 2", "{\"a\":1,}", "\"\n\"", "nan"}) {
        bool threw = false;
        try {
            Json::parse(bad);
        } catch (const JsonError&) {
            threw = true;
        }
        CHECK(threw);
    }
    bool deep = false;
    try {
        Json::parse(std::string(100000, '['));
    } catch (const JsonError&) {
        deep = true;
    }
    CHECK(deep);
}

void testMcp() {
    TempDir dir("hanseek_test_mcp");
    std::filesystem::path a = dir.write("docs/예산.txt", "2026년 예산을 집행한 결과\n둘째 문단\n");
    dir.write("docs/회의.txt", "회의록");
    dir.write("secret.txt", "색인 밖 문서");
    IndexReport report;
    std::filesystem::path db = dir.path() / "t.idx";
    buildIndex(dir.path() / "docs", report).save(db);
    McpServer server(db);
    auto call = [&](const std::string& line) { return Json::parse(server.handleLine(line)); };
    auto tool = [&](const std::string& name, Json args) {
        Json req = Json::object({{"jsonrpc", "2.0"}, {"id", 7}, {"method", "tools/call"},
                                 {"params", Json::object({{"name", name}, {"arguments", args}})}});
        return call(req.dump())["result"];
    };
    auto text = [](const Json& r) { return r["content"].items().at(0)["text"].asString(); };

    Json init = call(R"({"jsonrpc":"2.0","id":"x","method":"initialize","params":{"protocolVersion":"2025-03-26"}})");
    CHECK(init["id"].asString() == "x" && init["result"]["protocolVersion"].asString() == "2025-03-26");
    CHECK(init["result"]["serverInfo"]["name"].asString() == "hanseek");
    init = call(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"1999-01-01"}})");
    CHECK(init["result"]["protocolVersion"].asString() == "2025-06-18");
    CHECK(server.handleLine(R"({"jsonrpc":"2.0","method":"notifications/initialized"})").empty());
    CHECK(call(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})")["result"]["tools"].items().size() == 2);

    Json r = tool("search", Json::object({{"query", "예산 집행"}}));
    CHECK(!r["isError"].asBool() && text(r).find("예산.txt") != std::string::npos);
    CHECK(text(r).find("[문단 1]") != std::string::npos);
    r = tool("search", Json::object({{"query", "예산"}, {"type", "pdf"}}));
    CHECK(text(r).find("문서 0개") == 0);
    r = tool("get_text", Json::object({{"path", canonicalUtf8(a)}, {"from", 2}}));
    CHECK(!r["isError"].asBool() && text(r).find("2: 둘째 문단") != std::string::npos);
    CHECK(text(r).find("1: 2026") == std::string::npos);

    // 오류 처리
    CHECK(tool("get_text", Json::object({{"path", canonicalUtf8(dir.path() / "secret.txt")}}))["isError"].asBool());
    CHECK(tool("search", Json::object())["isError"].asBool());
    CHECK(tool("search", Json::object({{"query", "예산"}, {"limit", 0}}))["isError"].asBool());
    CHECK(tool("search", Json::object({{"query", "예산"}, {"after", "어제"}}))["isError"].asBool());
    CHECK(call("{깨진 JSON")["error"]["code"].asNumber() == -32700);
    CHECK(call("[]")["error"]["code"].asNumber() == -32600);
    CHECK(call(R"({"jsonrpc":"2.0","id":3,"method":"없음"})")["error"]["code"].asNumber() == -32601);
    CHECK(call(R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"x"}})")["error"]["code"].asNumber() == -32602);

    // 색인이 바뀌면 다음 호출에 반영, 표준 입출력 처리
    dir.write("docs/신규.txt", "추가된 예산 문서");
    IndexReport report2;
    updateIndex(Index::load(db), {dir.path() / "docs"}, report2).save(db);
    CHECK(text(tool("search", Json::object({{"query", "예산"}}))).find("문서 2개") == 0);
    std::istringstream in("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}\r\n\n{\"jsonrpc\":\"2.0\",\"method\":\"x\"}\n");
    std::ostringstream out;
    server.run(in, out);
    CHECK(out.str() == "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}\n");
    McpServer missing(dir.path() / "none.idx");
    CHECK(Json::parse(missing.handleLine(
              R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"search","arguments":{"query":"a"}}})"))
              ["result"]["isError"].asBool());
}

void testIndexFile() {
    TempDir dir("hanseek_test_file");
    dir.write("docs/a.txt", "예산 집행");
    std::filesystem::path docs = dir.path() / "docs", db = dir.path() / "new" / "t.idx";
    IndexReport r;
    CHECK(!updateIndexFile(db, {}, false, r));  // 색인한 폴더 없음
    std::mutex lock;
    IndexOptions options;
    options.fileLock = &lock;
    CHECK(updateIndexFile(db, {docs}, false, r, options));  // 색인 파일 폴더도 생성
    CHECK(r.added == 1 && r.changed && r.paragraphs == 1 && std::filesystem::exists(db));
    CHECK(lock.try_lock());  // 저장 뒤 잠금 해제
    lock.unlock();

    dir.write("docs/b.txt", "회의록");
    IndexReport r2;
    CHECK(updateIndexFile(db, {}, false, r2) && r2.added == 1 && r2.unchanged == 1);  // 폴더 생략
    IndexReport r3;
    CHECK(updateIndexFile(db, {}, false, r3) && !r3.changed && r3.paragraphs == 2);
    bool threw = false;
    try {
        updateIndexFile(db, {dir.path() / "none"}, false, r3);
    } catch (const ReadError&) {
        threw = true;
    }
    CHECK(threw);

    dir.write("new/t.idx", "깨진 색인");
    IndexReport r4;
    CHECK(updateIndexFile(db, {docs}, false, r4) && !r4.rebuildReason.empty() && r4.added == 2);
}

void testHttp() {
    HttpRequest r;
    CHECK(parseHttpHead("POST /api/search?x=1 HTTP/1.1\r\nHost: 127.0.0.1:80\r\nContent-Length:  12 ", r));
    CHECK(r.method == "POST" && r.path == "/api/search");
    CHECK(r.headers["host"] == "127.0.0.1:80" && r.headers["content-length"] == "12");
    for (const char* bad : {"", "GET", "GET / ", "GET /", " / HTTP/1.1", "GET x HTTP/1.1", "GET / FTP/1.1",
                            "GET / HTTP/1.1\r\nno colon", "GET / HTTP/1.1\r\n: x"}) {
        HttpRequest out;
        CHECK(!parseHttpHead(bad, out));
    }
}

void testGui() {
    TempDir dir("hanseek_test_gui");
    std::filesystem::path a = dir.write("docs/예산.txt", "2026년 예산을 집행한 결과\n둘째 문단\n");
    dir.write("docs/하위/회의.txt", "예산 회의록");
    std::filesystem::path secret = dir.write("secret.txt", "색인 밖 문서");
    std::vector<std::pair<std::string, bool>> opened;
    GuiServer gui(dir.path() / "t.idx", "key", [&](const std::string& path, bool reveal) {
        opened.emplace_back(path, reveal);
        return true;
    });
    int status = 0;
    auto request = [&](const std::string& path, const std::string& body, const std::string& token = "key",
                       const std::string& host = "127.0.0.1:5000", const std::string& method = "POST") {
        HttpRequest r;
        r.method = method;
        r.path = path;
        r.headers = {{"host", host}, {"x-hanseek-token", token}};
        r.body = body;
        HttpResponse response = gui.handle(r);
        status = response.status;
        return response.body;
    };
    auto api = [&](const std::string& name, Json args) { return Json::parse(request("/api/" + name, args.dump())); };

    // 접근 제한
    CHECK(request("/", "", "", "127.0.0.1:5000", "GET").find("<!doctype html>") == 0 && status == 200);
    request("/", "", "", "evil.example:5000", "GET");
    CHECK(status == 403);
    request("/api/status", "{}", "wrong");
    CHECK(status == 403);
    request("/api/status", "{}", "key", "127.0.0.1:5000", "GET");
    CHECK(status == 405);
    request("/none", "{}");
    CHECK(status == 404);
    request("/api/none", "{}");
    CHECK(status == 404);
    request("/api/search", "{깨진 JSON");
    CHECK(status == 400);
    std::string token = GuiServer::newToken();
    CHECK(token.size() == 32 && token != GuiServer::newToken());

    // 색인 전
    CHECK(!api("status", Json::object())["ready"].asBool());
    api("search", Json::object({{"query", "예산"}}));
    CHECK(status == 500);
    api("index", Json::object({{"folders", Json::array({"/없는/폴더"})}}));
    CHECK(status == 400);
    api("index", Json::object());
    gui.waitForIndexing();
    CHECK(api("status", Json::object())["job"]["failed"].asBool());

    // 폴더 색인
    api("index", Json::object({{"folders", Json::array({pathToUtf8(dir.path() / "docs")})}}));
    CHECK(status == 200);
    gui.waitForIndexing();
    Json s = api("status", Json::object());
    CHECK(s["ready"].asBool() && s["documents"].asNumber() == 2 && !s["job"]["running"].asBool());
    CHECK(!s["job"]["failed"].asBool() && s["roots"].items().size() == 1);

    // 검색, 강조 표시, 필터
    Json r = api("search", Json::object({{"query", "예산 집행"}}));
    CHECK(r["total"].asNumber() == 1 && r["hits"].items().size() == 1);
    CHECK(r["hits"].items().at(0)["path"].asString() == canonicalUtf8(a));
    CHECK(r["hits"].items().at(0)["snippets"].items().at(0)["text"].asString() == "2026년 \x01예산\x02을 \x01집행\x02한 결과");
    CHECK(api("search", Json::object({{"query", "예산"}, {"type", "pdf"}}))["total"].asNumber() == 0);
    CHECK(api("search", Json::object({{"query", "예산"}, {"limit", 1}}))["hits"].items().size() == 1);
    for (Json bad : {Json::object({{"query", ""}}), Json::object({{"query", "-예산"}}), Json::object({{"query", 3}}),
                     Json::object({{"query", "예산"}, {"after", "어제"}}), Json::object({{"query", "예산"}, {"limit", -1}})}) {
        api("search", bad);
        CHECK(status == 400);
    }

    // 본문 보기와 파일 열기는 색인한 문서만
    r = api("text", Json::object({{"path", canonicalUtf8(a)}, {"from", 1}}));
    CHECK(r["total"].asNumber() == 2 && r["paragraphs"].items().size() == 1);
    CHECK(r["paragraphs"].items().at(0)["text"].asString() == "둘째 문단");
    api("text", Json::object({{"path", canonicalUtf8(secret)}}));
    CHECK(status == 404);
    api("open", Json::object({{"path", canonicalUtf8(secret)}}));
    CHECK(status == 404 && opened.empty());
    api("open", Json::object({{"path", canonicalUtf8(a)}, {"reveal", true}}));
    CHECK(status == 200 && opened.size() == 1 && opened[0].first == canonicalUtf8(a) && opened[0].second);
    std::filesystem::remove(a);
    api("open", Json::object({{"path", canonicalUtf8(a)}}));
    CHECK(status == 404 && opened.size() == 1);  // 색인한 뒤 지운 파일

    // 폴더 목록
    r = api("folders", Json::object({{"path", pathToUtf8(dir.path() / "docs")}}));
    CHECK(r["folders"].items().size() == 1 && r["folders"].items().at(0)["name"].asString() == "하위");
    CHECK(!r["parent"].asString().empty());
    api("folders", Json::object({{"path", "docs"}}));
    CHECK(status == 404);

    bool quit = false;
    gui.onQuit([&] { quit = true; });
    api("quit", Json::object());
    CHECK(quit && status == 200);
}

void testPaths() {
    CHECK(isInside("/a/b/c.txt", "/a/b"));
    CHECK(!isInside("/a/bc/c.txt", "/a/b"));  // 이름 앞부분만 같은 폴더
    CHECK(isInside("/a.txt", "/"));
    CHECK(isInside("C:\\문서\\a.hwp", "C:\\문서"));
    CHECK(contentHash({}) == 14695981039346656037ull);
    CHECK(contentHash({'a'}) == 0xaf63dc4c8601ec8cull);  // FNV-1a 공개 예시값
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1) g_fixtures = argv[1];
    std::vector<std::pair<std::string, std::function<void()>>> tests = {
        {"인코딩 변환", testUtf},
        {"한글 인코딩", testKoreanEncodings},
        {"토큰화", testTokenizer},
        {"HWP PARA_TEXT 해석", testParaText},
        {"HWPX XML 해석", testHwpxXml},
        {"HWP 파일 읽기", testHwpFile},
        {"배포용 HWP 파일", testDistributionHwp},
        {"깨진 HWP 파일", testBrokenHwp},
        {"HWPX 파일 읽기", testHwpxFile},
        {"PDF 파일 읽기", testPdfFile},
        {"PDF 본문 해석", testPdfContent},
        {"PDF 글자 변환표", testPdfCMap},
        {"PDF 복호화", testPdfCrypt},
        {"지원하지 않는 파일", testUnsupported},
        {"검색어 해석", testQueryParse},
        {"검색", testSearch},
        {"문맥 미리보기", testSnippet},
        {"색인 저장과 불러오기", testSaveLoad},
        {"깨진 색인 파일", testBrokenIndexFile},
        {"폴더 색인", testBuildIndex},
        {"경로와 해시", testPaths},
        {"BM25 순위", testBm25},
        {"필터", testFilter},
        {"JSON", testJson},
        {"MCP 서버", testMcp},
        {"멀티스레드 색인", testThreads},
        {"증분 색인", testIncremental},
        {"색인 파일 갱신", testIndexFile},
        {"HTTP 요청 해석", testHttp},
        {"GUI 서버", testGui},
    };
    int passedTests = 0;
    for (auto& t : tests) {
        int before = g_failed;
        try {
            t.second();
        } catch (const std::exception& e) {
            ++g_failed;
            std::cout << "    예외: " << e.what() << "\n";
        }
        bool ok = g_failed == before;
        if (ok) ++passedTests;
        std::cout << (ok ? "[통과] " : "[실패] ") << t.first << "\n";
    }
    std::cout << "\n테스트 " << tests.size() << "개 중 " << passedTests << "개 통과, 검사 " << g_checks << "개 중 "
              << g_checks - g_failed << "개 통과\n";
    return g_failed == 0 ? 0 : 1;
}
