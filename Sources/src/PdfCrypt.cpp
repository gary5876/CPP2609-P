#include "PdfCrypt.h"

#include <algorithm>
#include <cstdint>
#include <cstring>

#include "Document.h"

namespace hanseek {

namespace {

const unsigned char kPad[32] = {0x28, 0xBF, 0x4E, 0x5E, 0x4E, 0x75, 0x8A, 0x41, 0x64, 0x00, 0x4E,
                                0x56, 0xFF, 0xFA, 0x01, 0x08, 0x2E, 0x2E, 0x00, 0xB6, 0xD0, 0x68,
                                0x3E, 0x80, 0x2F, 0x0C, 0xA9, 0xFE, 0x64, 0x53, 0x69, 0x7A};

Bytes toBytes(const std::string& s, std::size_t from = 0, std::size_t n = std::string::npos) {
    std::string part = from < s.size() ? s.substr(from, n) : std::string();
    return Bytes(part.begin(), part.end());
}

void appendBytes(Bytes& a, const Bytes& b) { a.insert(a.end(), b.begin(), b.end()); }

// ISO 32000-2 알고리즘 2.B (R6 해시, 사용자 암호 공백)
Bytes hashR6(const Bytes& salt) {
    Bytes k = sha2(salt, 256);
    for (int round = 0;; ++round) {
        Bytes k1;
        for (int i = 0; i < 64; ++i) appendBytes(k1, k);
        Bytes e = aesCbcEncrypt(Bytes(k.begin(), k.begin() + 16), Bytes(k.begin() + 16, k.begin() + 32), k1);
        int mod = 0;
        for (int i = 0; i < 16; ++i) mod += e[static_cast<std::size_t>(i)];
        k = sha2(e, mod % 3 == 0 ? 256 : mod % 3 == 1 ? 384 : 512);
        if (round >= 63 && e.back() <= round - 31) break;
    }
    k.resize(32);
    return k;
}

}  // namespace

PdfCrypt::PdfCrypt(const Params& p) {
    if (p.v >= 4 && p.method == "None") {
        none_ = true;
        return;
    }
    if (p.v == 5) {
        if (p.u.size() < 48 || p.ue.size() < 32) throw ReadError("PDF: 암호화 정보가 깨졌습니다");
        auto hash = [&](std::size_t saltPos) {
            Bytes salt = toBytes(p.u, saltPos, 8);
            return p.r >= 6 ? hashR6(salt) : sha2(salt, 256);
        };
        if (hash(32) != toBytes(p.u, 0, 32)) throw ReadError("암호가 걸린 문서입니다");
        key_ = aesCbcDecrypt(hash(40), Bytes(16, 0), toBytes(p.ue, 0, 32));
        aes_ = true;
        perObject_ = false;
        return;
    }
    if (p.v < 1 || p.v > 4 || p.o.size() < 32 || p.u.size() < 16) throw ReadError("PDF: 지원하지 않는 암호화 방식입니다");
    aes_ = p.v == 4 && p.method == "AESV2";
    std::size_t n = p.r == 2 ? 5 : static_cast<std::size_t>(p.v == 4 ? 16 : p.keyBits / 8);
    if (n < 5 || n > 16) throw ReadError("PDF: 지원하지 않는 암호화 방식입니다");
    const Bytes pad(kPad, kPad + 32);
    Bytes in = pad;
    appendBytes(in, toBytes(p.o, 0, 32));
    for (int i = 0; i < 4; ++i) in.push_back(static_cast<unsigned char>(static_cast<std::uint32_t>(p.permissions) >> (8 * i)));
    appendBytes(in, toBytes(p.id));
    if (p.r >= 4 && !p.encryptMetadata) in.insert(in.end(), 4, 0xFF);
    key_ = md5(in);
    if (p.r >= 3) {
        for (int i = 0; i < 50; ++i) {
            key_.resize(n);
            key_ = md5(key_);
        }
    }
    key_.resize(n);

    // 빈 암호 확인
    Bytes check;
    if (p.r == 2) {
        check = rc4(key_, pad);
    } else {
        Bytes h = pad;
        appendBytes(h, toBytes(p.id));
        check = md5(h);
        for (int i = 0; i < 20; ++i) {
            Bytes k = key_;
            for (unsigned char& b : k) b = static_cast<unsigned char>(b ^ i);
            check = rc4(k, check);
        }
    }
    Bytes expected = toBytes(p.u, 0, check.size());
    if (check != expected) throw ReadError("암호가 걸린 문서입니다");
}

Bytes PdfCrypt::decrypt(const Bytes& in, int number, int generation) const {
    if (none_) return in;
    Bytes key = key_;
    if (perObject_) {
        for (int i = 0; i < 3; ++i) key.push_back(static_cast<unsigned char>(number >> (8 * i)));
        for (int i = 0; i < 2; ++i) key.push_back(static_cast<unsigned char>(generation >> (8 * i)));
        if (aes_) appendBytes(key, {0x73, 0x41, 0x6C, 0x54});
        std::size_t n = std::min<std::size_t>(16, key_.size() + 5);
        key = md5(key);
        key.resize(n);
    }
    if (!aes_) return rc4(key, in);
    if (in.size() < 32) return Bytes();
    Bytes out = aesCbcDecrypt(key, Bytes(in.begin(), in.begin() + 16), Bytes(in.begin() + 16, in.end()));
    if (!out.empty() && out.back() >= 1 && out.back() <= 16) out.resize(out.size() - out.back());
    return out;
}

}  // namespace hanseek
