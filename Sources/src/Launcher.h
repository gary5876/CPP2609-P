// 운영체제 기본 프로그램으로 파일, 폴더, 웹 주소 열기
#pragma once

#include <string>

namespace hanseek {

bool openFile(const std::string& path);      // 기본 연결 프로그램으로 열기
bool revealFile(const std::string& path);    // 탐색기, Finder에서 파일 위치 표시
bool openUrl(const std::string& url);        // 기본 브라우저로 열기

}  // namespace hanseek
