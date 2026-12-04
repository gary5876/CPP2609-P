// PDF 표준 보안 처리기 (열기 암호가 없는 문서용: 빈 사용자 암호)
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace hanseek {

using Bytes = std::vector<unsigned char>;

Bytes md5(const Bytes& in);
Bytes sha2(const Bytes& in, int bits);  // 256, 384, 512
Bytes rc4(const Bytes& key, const Bytes& in);
Bytes aesCbcDecrypt(const Bytes& key, const Bytes& iv, const Bytes& in);  // 패딩 유지
Bytes aesCbcEncrypt(const Bytes& key, const Bytes& iv, const Bytes& in);  // 블록 배수 입력

class PdfCrypt {
public:
    struct Params {
        int v = 0, r = 0, keyBits = 40;
        long permissions = 0;
        bool encryptMetadata = true;
        std::string method;  // V4, V5: "V2", "AESV2", "AESV3", "None"
        std::string o, u, ue, id;
    };

    // 빈 암호로 열 수 없으면 ReadError
    explicit PdfCrypt(const Params& params);
    Bytes decrypt(const Bytes& in, int number, int generation) const;

private:
    Bytes key_;
    bool aes_ = false;
    bool perObject_ = true;
    bool none_ = false;
};

}  // namespace hanseek
