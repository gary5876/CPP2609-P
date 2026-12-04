# 문서 1만 개 성능 측정

2차 중간 보고서의 "문서 1만 개 성능" 측정에 쓴 스크립트입니다. 누구나 같은 문서로 다시 잴 수 있도록 공개 자료인 한국어 위키백과 글을 씁니다.

1. 위키백과 덤프 받기 (2026-12-04에 받은 덤프로 측정)

   ```
   curl -L -o kowiki1.bz2 https://dumps.wikimedia.org/kowiki/latest/kowiki-latest-pages-articles1.xml-p1p82407.bz2
   ```

2. 일반 문서 가운데 본문이 800자 이상인 글 앞 1만 개를 HWPX로 저장 (`samples/학생회_정기_회의록.hwpx`의 서식을 씀)

   ```
   python3 make_wiki_corpus.py kowiki1.bz2 10000 wiki10k
   ```

3. 색인 시간(스레드 1, 2, 4, 6개), 다시 색인, 검색어 20종의 응답 시간 측정 (macOS의 `/usr/bin/time -l` 사용)

   ```
   python3 bench.py ../bin/hanseek wiki10k result.json
   ```

`bench.py`는 증분 색인을 재려고 문서 10개를 잠시 고쳤다가 원래대로 되돌립니다.
