// 암호 기본 함수 (PDF 복호화, 배포용 HWP)
#pragma once

#include <vector>

namespace hanseek {

using Bytes = std::vector<unsigned char>;

Bytes md5(const Bytes& in);
Bytes sha2(const Bytes& in, int bits);  // 256, 384, 512
Bytes rc4(const Bytes& key, const Bytes& in);
Bytes aesCbcDecrypt(const Bytes& key, const Bytes& iv, const Bytes& in);  // 패딩 유지
Bytes aesCbcEncrypt(const Bytes& key, const Bytes& iv, const Bytes& in);  // 블록 배수 입력
Bytes aesEcbDecrypt(const Bytes& key, const Bytes& in);                   // 남는 바이트는 버림

}  // namespace hanseek
