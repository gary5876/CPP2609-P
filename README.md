# HanSeek

한컴오피스 없이 HWP, HWPX, PDF 문서의 본문을 검색하는 C++ 로컬 검색 엔진입니다. 같은 색인을 AI 에이전트가 MCP로 검색할 수도 있습니다.

전남대학교 2026-2학기 C++프로그래밍 및 실습 개인 프로젝트 (고준서, 234460)

- `Sources/`: 소스 코드, 테스트, 빌드 파일
- `Reports/`: 제안서와 중간 보고서 (PDF)
  - 1차 중간 보고서: `Reports/중간보고서_1차.pdf`
  - 2차 중간 보고서: `Reports/중간보고서_2차.pdf`

## 빌드

GitHub Actions가 push할 때마다 Windows(MSVC), macOS, Ubuntu에서 빌드와 테스트를 실행합니다. Windows 실행 파일은 Actions 실행 결과의 `hanseek-windows`에서 받을 수 있습니다.

### Windows (Visual Studio 2019 이상)

"x64 Native Tools Command Prompt"에서:

```
cd Sources
cmake -S . -B build
cmake --build build --config Release
build\Release\hanseek.exe help
```

### macOS, Linux

```
cd Sources
make          # bin/hanseek, bin/hanseek_tests 생성
make test     # 단위 테스트 실행
```

CMake로도 빌드할 수 있습니다: `cmake -S . -B build && cmake --build build`

## 사용법

```
hanseek index [폴더...] [--full] [--threads N]   폴더 안의 HWP, HWPX, PDF, TXT 문서를 색인
hanseek search <검색어> [필터] [--limit N]       색인에서 검색
hanseek extract <파일>                           문서 한 개의 본문 출력
hanseek stats                                    색인 정보 출력
hanseek mcp                                      AI 에이전트용 MCP 서버 실행
```

- 색인 파일은 홈 폴더의 `.hanseek/hanseek.idx`에 저장됩니다. `--db 파일`이나 환경 변수 `HANSEEK_DB`로 바꿀 수 있습니다.
- `index`를 다시 실행하면 바뀐 파일만 다시 읽습니다. 폴더를 생략하면 지금까지 색인한 폴더를 모두 갱신합니다.
- 색인은 CPU 코어 수만큼 스레드를 써서 만듭니다.

### 검색어

| 입력 | 뜻 |
|---|---|
| `hanseek search 예산 집행` | 두 단어가 모두 들어 있는 문서 |
| `hanseek search '"예산 집행"'` | 구문이 그대로 들어 있는 문서 |
| `hanseek search 예산 -추경` | "추경"이 들어 있는 문서는 제외 |

조사가 붙은 말("예산을", "예산은")도 "예산"으로 찾을 수 있습니다. 결과는 BM25 점수 순으로 보여 줍니다.

### 필터

| 옵션 | 뜻 |
|---|---|
| `--type hwp,pdf` | 파일 형식 |
| `--folder <폴더>` | 이 폴더 안의 문서만 |
| `--after 2026-11-01` | 이날부터 수정된 문서만 |
| `--before 2026-11-30` | 이날까지 수정된 문서만 |

## AI 에이전트에서 쓰기 (MCP)

`hanseek mcp`는 표준 입출력으로 JSON-RPC를 주고받는 MCP 서버입니다. 도구는 `search`(검색)와 `get_text`(문서 본문 읽기) 두 개입니다. `get_text`는 색인한 문서만 읽습니다.

Claude Code에 등록:

```
claude mcp add hanseek -- /경로/hanseek mcp
```

Claude Desktop 등 설정 파일을 쓰는 프로그램:

```json
{"mcpServers": {"hanseek": {"command": "/경로/hanseek", "args": ["mcp"]}}}
```

## 지원 형식

| 형식 | 내용 |
|---|---|
| HWP 5.x | 본문, 표 안의 글자. 배포용 문서 포함 (열기 암호가 걸린 문서는 제외) |
| HWPX | 본문, 표 안의 글자 |
| PDF | 쪽별 본문. 열기 암호가 없는 암호화 PDF(RC4, AES-128, AES-256) 포함. 글자가 그림으로만 된 스캔 PDF는 제외 |
| TXT, MD | UTF-8, UTF-16, CP949(EUC-KR) |

## 진행 상황

| 기능 | 상태 |
|---|---|
| HWP, HWPX, TXT 추출, bigram 역색인, AND와 구문, 제외어 검색, CLI | 1차 중간 (11/22) |
| PDF 추출, 배포용 HWP, 멀티스레드 색인, 증분 색인, BM25, 필터, MCP 서버, 메모리 맵 색인 파일, GitHub Actions | 2차 중간 (12/6) |
| 결과 파일 열기, GUI, 배포와 사용자 피드백 | 최종 (12/21) |

단위 테스트 27개(검사 218개)가 `Sources/tests/test_main.cpp`에 있습니다.

## 사용한 라이브러리

- [miniz](https://github.com/richgel999/miniz) 3.0.2 (MIT): deflate 풀기와 zip 읽기

PDF 해석, JSON, MD5, SHA-2, RC4, AES는 이 프로젝트에서 C++로 구현했습니다.
