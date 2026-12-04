#include "Crypto.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace hanseek {

namespace {

std::uint32_t rotl(std::uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }
std::uint32_t rotr(std::uint32_t v, int n) { return (v >> n) | (v << (32 - n)); }
std::uint64_t rotr64(std::uint64_t v, int n) { return (v >> n) | (v << (64 - n)); }

// 앞에서부터 소수의 제곱근, 세제곱근 소수부로 SHA-2 상수 생성 (정수 연산)
std::vector<unsigned> firstPrimes(std::size_t n) {
    std::vector<unsigned> out;
    for (unsigned c = 2; out.size() < n; ++c) {
        bool prime = std::all_of(out.begin(), out.end(), [c](unsigned p) { return c % p != 0; });
        if (prime) out.push_back(c);
    }
    return out;
}

// 큰 정수(16비트 자릿수, 낮은 자리 먼저)의 곱
std::vector<std::uint32_t> mulBig(const std::vector<std::uint32_t>& a, const std::vector<std::uint32_t>& b) {
    std::vector<std::uint32_t> out(a.size() + b.size(), 0);
    for (std::size_t i = 0; i < a.size(); ++i) {
        std::uint64_t carry = 0;
        for (std::size_t j = 0; j < b.size() || carry != 0; ++j) {
            if (i + j >= out.size()) break;
            std::uint64_t t = out[i + j] + carry + (j < b.size() ? static_cast<std::uint64_t>(a[i]) * b[j] : 0);
            out[i + j] = static_cast<std::uint32_t>(t & 0xFFFF);
            carry = t >> 16;
        }
    }
    return out;
}

// p의 root제곱근 소수부 앞 64비트
std::uint64_t fractionalRoot(unsigned p, int root) {
    unsigned whole = 1;
    while ((root == 2 ? (whole + 1) * (whole + 1) : (whole + 1) * (whole + 1) * (whole + 1)) <= p) ++whole;
    std::uint64_t frac = 0;
    for (int bit = 63; bit >= 0; --bit) {
        std::uint64_t trial = frac | (1ull << bit);
        std::vector<std::uint32_t> x;  // whole + trial / 2^64
        for (int i = 0; i < 4; ++i) x.push_back(static_cast<std::uint32_t>((trial >> (16 * i)) & 0xFFFF));
        x.push_back(whole);
        std::vector<std::uint32_t> y = mulBig(x, x);
        if (root == 3) y = mulBig(y, x);
        // y의 정수부가 p보다 작으면 채택 (소수의 제곱근은 무리수라 같아지는 경우 없음)
        std::size_t intPos = static_cast<std::size_t>(4 * root);
        std::uint64_t intPart = 0;
        for (std::size_t i = y.size(); i-- > intPos;) intPart = (intPart << 16) | y[i];
        if (intPart < p) frac = trial;
    }
    return frac;
}

struct Sha2Constants {
    std::vector<std::uint64_t> k, h512, h384;
    Sha2Constants() {
        std::vector<unsigned> primes = firstPrimes(80);
        for (unsigned p : primes) k.push_back(fractionalRoot(p, 3));
        for (int i = 0; i < 8; ++i) h512.push_back(fractionalRoot(primes[static_cast<std::size_t>(i)], 2));
        for (int i = 8; i < 16; ++i) h384.push_back(fractionalRoot(primes[static_cast<std::size_t>(i)], 2));
    }
};

const Sha2Constants& sha2Constants() {
    static const Sha2Constants c;
    return c;
}

Bytes sha256(const Bytes& in) {
    const Sha2Constants& c = sha2Constants();
    std::uint32_t h[8];
    for (int i = 0; i < 8; ++i) h[i] = static_cast<std::uint32_t>(c.h512[static_cast<std::size_t>(i)] >> 32);
    Bytes m = in;
    m.push_back(0x80);
    while (m.size() % 64 != 56) m.push_back(0);
    std::uint64_t bits = static_cast<std::uint64_t>(in.size()) * 8;
    for (int i = 7; i >= 0; --i) m.push_back(static_cast<unsigned char>(bits >> (8 * i)));
    for (std::size_t off = 0; off < m.size(); off += 64) {
        std::uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            const unsigned char* p = &m[off + static_cast<std::size_t>(4 * i)];
            w[i] = (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
                   (static_cast<std::uint32_t>(p[2]) << 8) | p[3];
        }
        for (int i = 16; i < 64; ++i) {
            std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t v[8];
        std::copy(h, h + 8, v);
        for (int i = 0; i < 64; ++i) {
            std::uint32_t s1 = rotr(v[4], 6) ^ rotr(v[4], 11) ^ rotr(v[4], 25);
            std::uint32_t ch = (v[4] & v[5]) ^ (~v[4] & v[6]);
            std::uint32_t t1 = v[7] + s1 + ch + static_cast<std::uint32_t>(c.k[static_cast<std::size_t>(i)] >> 32) + w[i];
            std::uint32_t s0 = rotr(v[0], 2) ^ rotr(v[0], 13) ^ rotr(v[0], 22);
            std::uint32_t maj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
            std::uint32_t t2 = s0 + maj;
            for (int j = 7; j > 0; --j) v[j] = v[j - 1];
            v[4] += t1;
            v[0] = t1 + t2;
        }
        for (int i = 0; i < 8; ++i) h[i] += v[i];
    }
    Bytes out;
    for (std::uint32_t x : h) {
        for (int i = 3; i >= 0; --i) out.push_back(static_cast<unsigned char>(x >> (8 * i)));
    }
    return out;
}

Bytes sha512or384(const Bytes& in, int bits) {
    const Sha2Constants& c = sha2Constants();
    std::uint64_t h[8];
    for (std::size_t i = 0; i < 8; ++i) h[i] = bits == 512 ? c.h512[i] : c.h384[i];
    Bytes m = in;
    m.push_back(0x80);
    while (m.size() % 128 != 120) m.push_back(0);
    std::uint64_t len = static_cast<std::uint64_t>(in.size()) * 8;
    for (int i = 7; i >= 0; --i) m.push_back(static_cast<unsigned char>(len >> (8 * i)));
    for (std::size_t off = 0; off < m.size(); off += 128) {
        std::uint64_t w[80];
        for (int i = 0; i < 16; ++i) {
            w[i] = 0;
            for (int j = 0; j < 8; ++j) w[i] = (w[i] << 8) | m[off + static_cast<std::size_t>(8 * i + j)];
        }
        for (int i = 16; i < 80; ++i) {
            std::uint64_t s0 = rotr64(w[i - 15], 1) ^ rotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
            std::uint64_t s1 = rotr64(w[i - 2], 19) ^ rotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint64_t v[8];
        std::copy(h, h + 8, v);
        for (int i = 0; i < 80; ++i) {
            std::uint64_t s1 = rotr64(v[4], 14) ^ rotr64(v[4], 18) ^ rotr64(v[4], 41);
            std::uint64_t ch = (v[4] & v[5]) ^ (~v[4] & v[6]);
            std::uint64_t t1 = v[7] + s1 + ch + c.k[static_cast<std::size_t>(i)] + w[i];
            std::uint64_t s0 = rotr64(v[0], 28) ^ rotr64(v[0], 34) ^ rotr64(v[0], 39);
            std::uint64_t maj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
            std::uint64_t t2 = s0 + maj;
            for (int j = 7; j > 0; --j) v[j] = v[j - 1];
            v[4] += t1;
            v[0] = t1 + t2;
        }
        for (int i = 0; i < 8; ++i) h[i] += v[i];
    }
    Bytes out;
    for (std::uint64_t x : h) {
        for (int i = 7; i >= 0; --i) out.push_back(static_cast<unsigned char>(x >> (8 * i)));
    }
    out.resize(static_cast<std::size_t>(bits / 8));
    return out;
}

// ---------------- AES ----------------

struct AesTables {
    unsigned char sbox[256], inverse[256];
    AesTables() {
        unsigned char p = 1, q = 1;  // GF(2^8) 역원 생성
        do {
            p = static_cast<unsigned char>(p ^ (p << 1) ^ ((p & 0x80) ? 0x1B : 0));
            q = static_cast<unsigned char>(q ^ (q << 1));
            q = static_cast<unsigned char>(q ^ (q << 2));
            q = static_cast<unsigned char>(q ^ (q << 4));
            if (q & 0x80) q ^= 0x09;
            auto r = [](unsigned char x, int n) { return static_cast<unsigned char>((x << n) | (x >> (8 - n))); };
            sbox[p] = static_cast<unsigned char>(q ^ r(q, 1) ^ r(q, 2) ^ r(q, 3) ^ r(q, 4) ^ 0x63);
        } while (p != 1);
        sbox[0] = 0x63;
        for (int i = 0; i < 256; ++i) inverse[sbox[i]] = static_cast<unsigned char>(i);
    }
};

const AesTables& aesTables() {
    static const AesTables t;
    return t;
}

unsigned char mulGf(unsigned char a, unsigned char b) {
    unsigned char r = 0;
    while (b) {
        if (b & 1) r ^= a;
        a = static_cast<unsigned char>((a << 1) ^ ((a & 0x80) ? 0x1B : 0));
        b >>= 1;
    }
    return r;
}

class Aes {
public:
    explicit Aes(const Bytes& key) {
        std::size_t nk = key.size() / 4;
        rounds_ = static_cast<int>(nk) + 6;
        words_ = key;
        unsigned char rcon = 1;
        for (std::size_t i = nk; i < 4 * (static_cast<std::size_t>(rounds_) + 1); ++i) {
            unsigned char t[4];
            std::copy(words_.end() - 4, words_.end(), t);
            if (i % nk == 0) {
                unsigned char first = t[0];
                t[0] = static_cast<unsigned char>(aesTables().sbox[t[1]] ^ rcon);
                t[1] = aesTables().sbox[t[2]];
                t[2] = aesTables().sbox[t[3]];
                t[3] = aesTables().sbox[first];
                rcon = mulGf(rcon, 2);
            } else if (nk > 6 && i % nk == 4) {
                for (unsigned char& b : t) b = aesTables().sbox[b];
            }
            for (int j = 0; j < 4; ++j) words_.push_back(words_[words_.size() - 4 * nk] ^ t[j]);
        }
    }

    void decryptBlock(unsigned char* s) const {
        addKey(s, rounds_);
        for (int round = rounds_ - 1; round >= 0; --round) {
            unsigned char t[16];
            for (int c = 0; c < 4; ++c) {
                for (int r = 0; r < 4; ++r) t[4 * ((c + r) % 4) + r] = aesTables().inverse[s[4 * c + r]];
            }
            std::copy(t, t + 16, s);
            addKey(s, round);
            if (round == 0) break;
            for (int c = 0; c < 4; ++c) mix(s + 4 * c, 14, 11, 13, 9);
        }
    }

    void encryptBlock(unsigned char* s) const {
        addKey(s, 0);
        for (int round = 1; round <= rounds_; ++round) {
            unsigned char t[16];
            for (int c = 0; c < 4; ++c) {
                for (int r = 0; r < 4; ++r) t[4 * c + r] = aesTables().sbox[s[4 * ((c + r) % 4) + r]];
            }
            std::copy(t, t + 16, s);
            if (round < rounds_) {
                for (int c = 0; c < 4; ++c) mix(s + 4 * c, 2, 3, 1, 1);
            }
            addKey(s, round);
        }
    }

private:
    void addKey(unsigned char* s, int round) const {
        for (int i = 0; i < 16; ++i) s[i] ^= words_[static_cast<std::size_t>(16 * round + i)];
    }
    static void mix(unsigned char* c, unsigned char a, unsigned char b, unsigned char d, unsigned char e) {
        unsigned char t[4] = {c[0], c[1], c[2], c[3]};
        const unsigned char f[4] = {a, b, d, e};
        for (int r = 0; r < 4; ++r) {
            c[r] = 0;
            for (int k = 0; k < 4; ++k) c[r] ^= mulGf(t[k], f[(k - r + 4) % 4]);
        }
    }
    Bytes words_;
    int rounds_;
};

}  // namespace

Bytes md5(const Bytes& in) {
    static const int kShift[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
    std::uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    Bytes m = in;
    m.push_back(0x80);
    while (m.size() % 64 != 56) m.push_back(0);
    std::uint64_t bits = static_cast<std::uint64_t>(in.size()) * 8;
    for (int i = 0; i < 8; ++i) m.push_back(static_cast<unsigned char>(bits >> (8 * i)));
    for (std::size_t off = 0; off < m.size(); off += 64) {
        std::uint32_t w[16];
        for (int i = 0; i < 16; ++i) {
            const unsigned char* p = &m[off + static_cast<std::size_t>(4 * i)];
            w[i] = p[0] | (static_cast<std::uint32_t>(p[1]) << 8) | (static_cast<std::uint32_t>(p[2]) << 16) |
                   (static_cast<std::uint32_t>(p[3]) << 24);
        }
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        for (int i = 0; i < 64; ++i) {
            std::uint32_t f;
            int g;
            if (i < 16) {
                f = (b & c) | (~b & d);
                g = i;
            } else if (i < 32) {
                f = (d & b) | (~d & c);
                g = (5 * i + 1) % 16;
            } else if (i < 48) {
                f = b ^ c ^ d;
                g = (3 * i + 5) % 16;
            } else {
                f = c ^ (b | ~d);
                g = (7 * i) % 16;
            }
            auto k = static_cast<std::uint32_t>(std::floor(std::fabs(std::sin(i + 1.0)) * 4294967296.0));
            std::uint32_t t = a + f + k + w[g];
            a = d;
            d = c;
            c = b;
            b += rotl(t, kShift[i / 16][i % 4]);
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
    }
    Bytes out;
    for (std::uint32_t x : h) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<unsigned char>(x >> (8 * i)));
    }
    return out;
}

Bytes sha2(const Bytes& in, int bits) { return bits == 256 ? sha256(in) : sha512or384(in, bits); }

Bytes rc4(const Bytes& key, const Bytes& in) {
    unsigned char s[256];
    for (int i = 0; i < 256; ++i) s[i] = static_cast<unsigned char>(i);
    for (int i = 0, j = 0; i < 256; ++i) {
        j = (j + s[i] + key[static_cast<std::size_t>(i) % key.size()]) & 0xFF;
        std::swap(s[i], s[j]);
    }
    Bytes out(in.size());
    int i = 0, j = 0;
    for (std::size_t n = 0; n < in.size(); ++n) {
        i = (i + 1) & 0xFF;
        j = (j + s[i]) & 0xFF;
        std::swap(s[i], s[j]);
        out[n] = static_cast<unsigned char>(in[n] ^ s[(s[i] + s[j]) & 0xFF]);
    }
    return out;
}

Bytes aesCbcDecrypt(const Bytes& key, const Bytes& iv, const Bytes& in) {
    Aes aes(key);
    Bytes out;
    Bytes prev = iv;
    for (std::size_t off = 0; off + 16 <= in.size(); off += 16) {
        unsigned char b[16];
        std::copy(in.begin() + static_cast<std::ptrdiff_t>(off), in.begin() + static_cast<std::ptrdiff_t>(off + 16), b);
        aes.decryptBlock(b);
        for (std::size_t i = 0; i < 16; ++i) out.push_back(static_cast<unsigned char>(b[i] ^ prev[i]));
        prev.assign(in.begin() + static_cast<std::ptrdiff_t>(off), in.begin() + static_cast<std::ptrdiff_t>(off + 16));
    }
    return out;
}

Bytes aesCbcEncrypt(const Bytes& key, const Bytes& iv, const Bytes& in) {
    Aes aes(key);
    Bytes out;
    out.reserve(in.size());
    unsigned char b[16];
    std::copy(iv.begin(), iv.begin() + 16, b);
    for (std::size_t off = 0; off + 16 <= in.size(); off += 16) {
        for (std::size_t i = 0; i < 16; ++i) b[i] ^= in[off + i];
        aes.encryptBlock(b);
        out.insert(out.end(), b, b + 16);
    }
    return out;
}

Bytes aesEcbDecrypt(const Bytes& key, const Bytes& in) {
    Aes aes(key);
    Bytes out(in.begin(), in.begin() + static_cast<std::ptrdiff_t>(in.size() / 16 * 16));
    for (std::size_t off = 0; off < out.size(); off += 16) aes.decryptBlock(out.data() + off);
    return out;
}

}  // namespace hanseek
