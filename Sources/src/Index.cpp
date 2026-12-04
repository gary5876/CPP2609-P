#include "Index.h"

#include <algorithm>
#include <atomic>
#include <thread>
#include <cstring>
#include <fstream>

#include "Tokenizer.h"
#include "Utf.h"

namespace hanseek {

namespace {

// 색인 파일 형식 (리틀 엔디언)
//   머리부: "HSIX", 버전, 문단 수, 토큰 수, 구역 위치 7개
//   문서 구역 | 쪽 번호 표 | 문단 위치 표 | 문단 본문 | 토큰 표(정렬) | 토큰 이름 | 문단 목록(차이값 varint)
const char kMagic[4] = {'H', 'S', 'I', 'X'};
const std::uint32_t kVersion = 2;
const std::size_t kHeaderSize = 4 + 4 + 4 + 4 + 8 * 7;
const std::size_t kTokenEntrySize = 8 + 4 + 4 + 8;  // 이름 위치, 이름 길이, 문단 수, 목록 위치

template <typename T>
void putNum(std::string& out, T v) {
    char buf[sizeof(T)];
    for (std::size_t i = 0; i < sizeof(T); ++i) buf[i] = static_cast<char>((static_cast<std::uint64_t>(v) >> (8 * i)) & 0xFF);
    out.append(buf, sizeof(T));
}

void putStr(std::string& out, const std::string& s) {
    putNum<std::uint32_t>(out, static_cast<std::uint32_t>(s.size()));
    out += s;
}

void putVarint(std::string& out, std::uint32_t v) {
    char buf[5];
    std::size_t n = 0;
    while (v >= 0x80) {
        buf[n++] = static_cast<char>(v | 0x80);
        v >>= 7;
    }
    buf[n++] = static_cast<char>(v);
    out.append(buf, n);
}

template <typename T>
T getNum(const unsigned char* p) {
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) v |= static_cast<std::uint64_t>(p[i]) << (8 * i);
    return static_cast<T>(v);
}

// 문서 구역 순차 읽기
class Cursor {
public:
    Cursor(const unsigned char* p, std::size_t n) : p_(p), left_(n) {}
    template <typename T>
    T num() {
        need(sizeof(T));
        T v = getNum<T>(p_);
        p_ += sizeof(T);
        left_ -= sizeof(T);
        return v;
    }
    std::string str() {
        std::uint32_t n = num<std::uint32_t>();
        need(n);
        std::string s(reinterpret_cast<const char*>(p_), n);
        p_ += n;
        left_ -= n;
        return s;
    }

private:
    void need(std::size_t n) const {
        if (n > left_) throw ReadError("색인 파일이 잘렸습니다");
    }
    const unsigned char* p_;
    std::size_t left_;
};

void writeAll(std::ofstream& out, const std::string& s) { out.write(s.data(), static_cast<std::streamsize>(s.size())); }

}  // namespace

// ---------------- IndexView ----------------

std::uint32_t IndexView::paragraphDoc(std::uint32_t id) const {
    const std::vector<DocEntry>& docs = documents();
    auto it = std::upper_bound(docs.begin(), docs.end(), id,
                               [](std::uint32_t v, const DocEntry& d) { return v < d.firstPara; });
    return static_cast<std::uint32_t>(it - docs.begin()) - 1;
}

double IndexView::averageLength() const {
    const std::vector<DocEntry>& docs = documents();
    if (docs.empty()) return 0;
    double sum = 0;
    for (const DocEntry& d : docs) sum += d.length;
    return sum / static_cast<double>(docs.size());
}

// ---------------- Index ----------------

std::size_t Index::shardOf(const std::string& token) {
    std::uint32_t h = 2166136261u;  // FNV-1a 32비트 (플랫폼 무관)
    for (unsigned char c : token) h = (h ^ c) * 16777619u;
    return h % kShards;
}

std::size_t Index::tokenCount() const {
    std::size_t n = 0;
    for (const Postings& p : shards_) n += p.size();
    return n;
}

bool Index::postings(const std::string& token, std::vector<std::uint32_t>& out) const {
    const Postings& shard = shards_[shardOf(token)];
    auto it = shard.find(token);
    if (it == shard.end()) return false;
    out = it->second;
    return true;
}

void Index::addDocument(const Document& doc, std::int64_t mtime, std::uint64_t size, std::uint64_t hash,
                        std::int64_t modified) {
    DocEntry e;
    e.path = doc.path;
    e.format = doc.format;
    e.mtime = mtime;
    e.size = size;
    e.hash = hash;
    e.modified = modified;
    e.firstPara = static_cast<std::uint32_t>(paras_.size());
    e.paraCount = static_cast<std::uint32_t>(doc.paragraphs.size());
    for (std::size_t i = 0; i < doc.paragraphs.size(); ++i) {
        std::uint32_t id = static_cast<std::uint32_t>(paras_.size());
        paras_.push_back(doc.paragraphs[i]);
        pages_.push_back(i < doc.pages.size() ? doc.pages[i] : 0);
        std::vector<std::string> tokens = tokenize(doc.paragraphs[i]);
        e.length += static_cast<std::uint32_t>(tokens.size());
        std::sort(tokens.begin(), tokens.end());
        tokens.erase(std::unique(tokens.begin(), tokens.end()), tokens.end());
        for (const std::string& t : tokens) shards_[shardOf(t)][t].push_back(id);  // 문단 번호 오름차순 유지
    }
    docs_.push_back(std::move(e));
}

void Index::append(Index&& other) {
    std::uint32_t base = static_cast<std::uint32_t>(paras_.size());
    for (DocEntry& d : other.docs_) {
        d.firstPara += base;
        docs_.push_back(std::move(d));
    }
    paras_.insert(paras_.end(), std::make_move_iterator(other.paras_.begin()),
                  std::make_move_iterator(other.paras_.end()));
    pages_.insert(pages_.end(), other.pages_.begin(), other.pages_.end());
    failed_.insert(failed_.end(), other.failed_.begin(), other.failed_.end());
    for (std::size_t s = 0; s < kShards; ++s) {
        Postings& mine = shards_[s];
        if (mine.empty()) {  // 빈 구획이면 통째로 이동 (base는 0일 때만 그대로)
            mine.swap(other.shards_[s]);
            if (base != 0) {
                for (auto& kv : mine) {
                    for (std::uint32_t& id : kv.second) id += base;
                }
            }
            continue;
        }
        for (auto& kv : other.shards_[s]) {
            std::vector<std::uint32_t>& list = mine[kv.first];
            list.reserve(list.size() + kv.second.size());
            for (std::uint32_t id : kv.second) list.push_back(id + base);
        }
    }
    other = Index();
}

Index Index::merge(std::vector<Index>& parts, unsigned threads) {
    Index out;
    std::vector<std::uint32_t> bases;
    for (Index& p : parts) {
        std::uint32_t base = static_cast<std::uint32_t>(out.paras_.size());
        bases.push_back(base);
        for (DocEntry& d : p.docs_) {
            d.firstPara += base;
            out.docs_.push_back(std::move(d));
        }
        out.paras_.insert(out.paras_.end(), std::make_move_iterator(p.paras_.begin()), std::make_move_iterator(p.paras_.end()));
        out.pages_.insert(out.pages_.end(), p.pages_.begin(), p.pages_.end());
        out.failed_.insert(out.failed_.end(), p.failed_.begin(), p.failed_.end());
    }
    // 구획마다 독립이므로 스레드별로 나눠 결합. 결합 순서는 부분 색인 순서 그대로
    std::atomic<std::size_t> next{0};
    auto work = [&] {
        for (std::size_t s; (s = next.fetch_add(1)) < kShards;) {
            Postings& mine = out.shards_[s];
            for (std::size_t k = 0; k < parts.size(); ++k) {
                for (auto& kv : parts[k].shards_[s]) {
                    std::vector<std::uint32_t>& list = mine[kv.first];
                    if (list.empty() && bases[k] == 0) {
                        list.swap(kv.second);
                        continue;
                    }
                    for (std::uint32_t id : kv.second) list.push_back(id + bases[k]);
                }
                Postings().swap(parts[k].shards_[s]);  // 메모리 즉시 반환
            }
        }
    };
    std::vector<std::thread> pool;
    for (unsigned t = 1; t < std::max(1u, threads); ++t) pool.emplace_back(work);
    work();
    for (std::thread& t : pool) t.join();
    parts.clear();
    return out;
}

void Index::retain(const std::vector<bool>& keep) {
    const std::uint32_t kGone = UINT32_MAX;
    std::vector<std::uint32_t> remap(paras_.size(), kGone);
    std::vector<DocEntry> docs;
    std::vector<std::string> paras;
    std::vector<std::uint32_t> pages;
    for (std::size_t i = 0; i < docs_.size(); ++i) {
        if (!keep[i]) continue;
        DocEntry d = docs_[i];
        std::uint32_t first = static_cast<std::uint32_t>(paras.size());
        for (std::uint32_t k = 0; k < d.paraCount; ++k) {
            remap[d.firstPara + k] = first + k;
            paras.push_back(std::move(paras_[d.firstPara + k]));
            pages.push_back(pages_[d.firstPara + k]);
        }
        d.firstPara = first;
        docs.push_back(std::move(d));
    }
    for (Postings& shard : shards_) {
        for (auto it = shard.begin(); it != shard.end();) {
            std::vector<std::uint32_t>& list = it->second;
            std::size_t n = 0;
            for (std::uint32_t id : list) {
                if (remap[id] != kGone) list[n++] = remap[id];
            }
            list.resize(n);
            it = list.empty() ? shard.erase(it) : std::next(it);
        }
    }
    docs_.swap(docs);
    paras_.swap(paras);
    pages_.swap(pages);
}

void Index::updateTimes(std::uint32_t doc, std::int64_t mtime, std::int64_t modified) {
    docs_[doc].mtime = mtime;
    docs_[doc].modified = modified;
}

void Index::save(const std::filesystem::path& file) const {
    std::string meta;
    putNum<std::uint32_t>(meta, static_cast<std::uint32_t>(roots_.size()));
    for (const std::string& r : roots_) putStr(meta, r);
    putNum<std::uint32_t>(meta, static_cast<std::uint32_t>(docs_.size()));
    for (const DocEntry& e : docs_) {
        putStr(meta, e.path);
        putStr(meta, e.format);
        putNum<std::int64_t>(meta, e.mtime);
        putNum<std::uint64_t>(meta, e.size);
        putNum<std::uint32_t>(meta, e.firstPara);
        putNum<std::uint32_t>(meta, e.paraCount);
        putNum<std::uint64_t>(meta, e.hash);
        putNum<std::int64_t>(meta, e.modified);
        putNum<std::uint32_t>(meta, e.length);
    }
    putNum<std::uint32_t>(meta, static_cast<std::uint32_t>(failed_.size()));
    for (const FailedFile& f : failed_) {
        putStr(meta, f.path);
        putStr(meta, f.reason);
        putNum<std::int64_t>(meta, f.mtime);
        putNum<std::uint64_t>(meta, f.size);
    }

    std::string pages, offsets;
    std::uint64_t textSize = 0;
    for (std::size_t i = 0; i < paras_.size(); ++i) {
        putNum<std::uint32_t>(pages, pages_[i]);
        putNum<std::uint64_t>(offsets, textSize);
        textSize += paras_[i].size();
    }
    putNum<std::uint64_t>(offsets, textSize);

    // 이진 탐색을 위한 토큰 정렬
    std::vector<const std::pair<const std::string, std::vector<std::uint32_t>>*> sorted;
    sorted.reserve(tokenCount());
    for (const Postings& shard : shards_) {
        for (const auto& kv : shard) sorted.push_back(&kv);
    }
    std::sort(sorted.begin(), sorted.end(), [](auto a, auto b) { return a->first < b->first; });
    std::string table, names, lists;
    std::size_t listBytes = 0, nameBytes = 0;
    for (const auto* kv : sorted) {
        listBytes += kv->second.size() * 2;
        nameBytes += kv->first.size();
    }
    table.reserve(sorted.size() * kTokenEntrySize);
    names.reserve(nameBytes);
    lists.reserve(listBytes);
    for (const auto* kv : sorted) {
        putNum<std::uint64_t>(table, names.size());
        putNum<std::uint32_t>(table, static_cast<std::uint32_t>(kv->first.size()));
        putNum<std::uint32_t>(table, static_cast<std::uint32_t>(kv->second.size()));
        putNum<std::uint64_t>(table, lists.size());
        names += kv->first;
        std::uint32_t prev = 0;
        for (std::uint32_t id : kv->second) {
            putVarint(lists, id - prev);
            prev = id;
        }
    }

    std::string header(kMagic, 4);
    putNum<std::uint32_t>(header, kVersion);
    putNum<std::uint32_t>(header, static_cast<std::uint32_t>(paras_.size()));
    putNum<std::uint32_t>(header, static_cast<std::uint32_t>(sorted.size()));
    std::uint64_t pos = kHeaderSize + meta.size();
    for (std::uint64_t len : {static_cast<std::uint64_t>(pages.size()), static_cast<std::uint64_t>(offsets.size()),
                              textSize, static_cast<std::uint64_t>(table.size()),
                              static_cast<std::uint64_t>(names.size()), static_cast<std::uint64_t>(lists.size())}) {
        putNum<std::uint64_t>(header, pos);
        pos += len;
    }
    putNum<std::uint64_t>(header, pos);

    std::filesystem::path tmp = file;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) throw ReadError("색인 파일을 쓸 수 없습니다: " + pathToUtf8(file));
        writeAll(out, header);
        writeAll(out, meta);
        writeAll(out, pages);
        writeAll(out, offsets);
        for (const std::string& p : paras_) writeAll(out, p);
        writeAll(out, table);
        writeAll(out, names);
        writeAll(out, lists);
        out.close();
        if (!out) throw ReadError("색인 파일 저장에 실패했습니다");
    }
    std::error_code ec;
    std::filesystem::rename(tmp, file, ec);
    if (ec) {
        std::filesystem::remove(tmp);
        throw ReadError("색인 파일을 교체하지 못했습니다: " + ec.message());
    }
}

Index Index::load(const std::filesystem::path& file) {
    MappedIndex m(file);
    Index idx;
    idx.roots_ = m.roots();
    idx.docs_ = m.documents();
    idx.failed_ = m.failed();
    std::uint32_t n = static_cast<std::uint32_t>(m.paragraphCount());
    idx.paras_.reserve(n);
    idx.pages_.reserve(n);
    for (std::uint32_t i = 0; i < n; ++i) {
        idx.paras_.emplace_back(m.paragraph(i));
        idx.pages_.push_back(m.paragraphPage(i));
    }
    for (std::size_t i = 0; i < m.tokenCount(); ++i) {
        std::vector<std::uint32_t> list;
        std::string token = m.tokenAt(i, list);
        idx.shards_[shardOf(token)].emplace(std::move(token), std::move(list));
    }
    return idx;
}

// ---------------- MappedIndex ----------------

MappedIndex::MappedIndex(const std::filesystem::path& file) {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        throw ReadError("색인 파일이 없습니다. 먼저 index 명령으로 색인을 만드세요: " + pathToUtf8(file));
    }
    file_ = MappedFile(file);
    const unsigned char* h = file_.data();
    if (file_.size() < 8 || std::memcmp(h, kMagic, 4) != 0) throw ReadError("HanSeek 색인 파일이 아닙니다");
    if (getNum<std::uint32_t>(h + 4) != kVersion) throw ReadError("색인 파일 버전이 다릅니다. 다시 색인하세요");
    if (file_.size() < kHeaderSize) throw ReadError("색인 파일이 잘렸습니다");
    paraCount_ = getNum<std::uint32_t>(h + 8);
    tokenCount_ = getNum<std::uint32_t>(h + 12);
    std::uint64_t* fields[] = {&pagesOff_, &paraOff_, &textOff_, &tokenOff_, &nameOff_, &postOff_, &endOff_};
    std::uint64_t prev = kHeaderSize;
    for (int i = 0; i < 7; ++i) {
        *fields[i] = getNum<std::uint64_t>(h + 16 + 8 * i);
        if (*fields[i] < prev) throw ReadError("색인 파일이 깨졌습니다");
        prev = *fields[i];
    }
    if (endOff_ != file_.size() || paraOff_ - pagesOff_ != 4ull * paraCount_ ||
        textOff_ - paraOff_ != 8ull * (paraCount_ + 1) || nameOff_ - tokenOff_ != kTokenEntrySize * tokenCount_) {
        throw ReadError("색인 파일이 깨졌습니다");
    }

    Cursor c(h + kHeaderSize, static_cast<std::size_t>(pagesOff_ - kHeaderSize));
    std::uint32_t nRoots = c.num<std::uint32_t>();
    for (std::uint32_t i = 0; i < nRoots; ++i) roots_.push_back(c.str());
    std::uint32_t nDocs = c.num<std::uint32_t>();
    std::uint64_t expected = 0;
    for (std::uint32_t i = 0; i < nDocs; ++i) {
        DocEntry e;
        e.path = c.str();
        e.format = c.str();
        e.mtime = c.num<std::int64_t>();
        e.size = c.num<std::uint64_t>();
        e.firstPara = c.num<std::uint32_t>();
        e.paraCount = c.num<std::uint32_t>();
        e.hash = c.num<std::uint64_t>();
        e.modified = c.num<std::int64_t>();
        e.length = c.num<std::uint32_t>();
        if (e.firstPara != expected) throw ReadError("색인 파일이 깨졌습니다");
        expected += e.paraCount;
        docs_.push_back(std::move(e));
    }
    if (expected != paraCount_) throw ReadError("색인 파일이 깨졌습니다");
    std::uint32_t nFailed = c.num<std::uint32_t>();
    for (std::uint32_t i = 0; i < nFailed; ++i) {
        FailedFile f;
        f.path = c.str();
        f.reason = c.str();
        f.mtime = c.num<std::int64_t>();
        f.size = c.num<std::uint64_t>();
        failed_.push_back(std::move(f));
    }
}

const unsigned char* MappedIndex::at(std::uint64_t offset, std::uint64_t length) const {
    if (offset > file_.size() || length > file_.size() - offset) throw ReadError("색인 파일이 깨졌습니다");
    return file_.data() + offset;
}

std::string_view MappedIndex::paragraph(std::uint32_t id) const {
    const unsigned char* p = at(paraOff_ + 8ull * id, 16);
    std::uint64_t from = getNum<std::uint64_t>(p), to = getNum<std::uint64_t>(p + 8);
    if (to < from || to > tokenOff_ - textOff_) throw ReadError("색인 파일이 깨졌습니다");
    return std::string_view(reinterpret_cast<const char*>(at(textOff_ + from, to - from)),
                            static_cast<std::size_t>(to - from));
}

std::uint32_t MappedIndex::paragraphPage(std::uint32_t id) const {
    return getNum<std::uint32_t>(at(pagesOff_ + 4ull * id, 4));
}

std::string_view MappedIndex::tokenName(std::size_t i) const {
    const unsigned char* e = at(tokenOff_ + kTokenEntrySize * i, kTokenEntrySize);
    std::uint64_t off = getNum<std::uint64_t>(e);
    std::uint32_t len = getNum<std::uint32_t>(e + 8);
    return std::string_view(reinterpret_cast<const char*>(at(nameOff_ + off, len)), len);
}

void MappedIndex::decodePostings(std::size_t i, std::vector<std::uint32_t>& out) const {
    const unsigned char* e = at(tokenOff_ + kTokenEntrySize * i, kTokenEntrySize);
    std::uint32_t count = getNum<std::uint32_t>(e + 12);
    const unsigned char* p = at(postOff_ + getNum<std::uint64_t>(e + 16), 0);
    const unsigned char* end = file_.data() + file_.size();
    if (count > static_cast<std::size_t>(end - p)) throw ReadError("색인 파일이 깨졌습니다");
    out.clear();
    out.reserve(count);
    std::uint32_t value = 0;
    for (std::uint32_t k = 0; k < count; ++k) {
        std::uint32_t delta = 0;
        for (int shift = 0;; shift += 7) {
            if (p == end || shift > 28) throw ReadError("색인 파일이 깨졌습니다");
            unsigned char b = *p++;
            delta |= static_cast<std::uint32_t>(b & 0x7F) << shift;
            if (!(b & 0x80)) break;
        }
        value += delta;
        if (value >= paraCount_) throw ReadError("색인 파일이 깨졌습니다");
        out.push_back(value);
    }
}

std::string MappedIndex::tokenAt(std::size_t i, std::vector<std::uint32_t>& out) const {
    decodePostings(i, out);
    return std::string(tokenName(i));
}

bool MappedIndex::postings(const std::string& token, std::vector<std::uint32_t>& out) const {
    std::size_t lo = 0, hi = tokenCount_;
    while (lo < hi) {
        std::size_t mid = lo + (hi - lo) / 2;
        if (tokenName(mid) < token) lo = mid + 1;
        else hi = mid;
    }
    if (lo == tokenCount_ || tokenName(lo) != token) return false;
    decodePostings(lo, out);
    return true;
}

}  // namespace hanseek
