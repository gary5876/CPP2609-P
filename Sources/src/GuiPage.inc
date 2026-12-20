// GUI 화면. MSVC의 문자열 길이 제한(16KB) 때문에 나눠 둠
const char* const kGuiPage[] = {
R"GUI(<!doctype html>
<html lang="ko">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>HanSeek</title>
<style>
:root {
  --paper: #ffffff; --desk: #f3f5f4; --ink: #1c2422; --soft: #5d6a66; --line: #d9dfdc;
  --brand: #0b6e5f; --brand-ink: #ffffff; --pick: #e3f1ed; --mark: #ffe27a; --mark-ink: #1c2422; --bad: #b3261e;
  color-scheme: light;
}
@media (prefers-color-scheme: dark) {
  :root {
    --paper: #1b2120; --desk: #121716; --ink: #e6ecea; --soft: #9aa8a3; --line: #303a37;
    --brand: #5cc4b0; --brand-ink: #0d1a17; --pick: #21332f; --mark: #8a6d10; --mark-ink: #fff8df; --bad: #ff9c93;
    color-scheme: dark;
  }
}
* { box-sizing: border-box; }
[hidden] { display: none !important; }
html, body { height: 100%; margin: 0; }
body {
  display: flex; flex-direction: column; background: var(--desk); color: var(--ink);
  font: 15px/1.6 "Pretendard", "Apple SD Gothic Neo", "Malgun Gothic", "Noto Sans KR", sans-serif;
}
button, input, select { font: inherit; color: inherit; }
button {
  border: 1px solid var(--line); background: var(--paper); border-radius: 7px; padding: 5px 12px; cursor: pointer;
  white-space: nowrap;
}
button:hover { border-color: var(--brand); }
button:disabled { opacity: .5; cursor: default; }
button.main { background: var(--brand); border-color: var(--brand); color: var(--brand-ink); font-weight: 600; }
:focus-visible { outline: 2px solid var(--brand); outline-offset: 2px; }
header { background: var(--paper); border-bottom: 1px solid var(--line); padding: 14px 20px 10px; }
#form { display: flex; gap: 10px; align-items: center; }
h1 { font-size: 20px; margin: 0 8px 0 0; color: var(--brand); letter-spacing: -.02em; }
#query {
  flex: 1; min-width: 0; font-size: 17px; padding: 8px 12px; border: 1px solid var(--line); border-radius: 7px;
  background: var(--desk);
}
#filters { display: flex; flex-wrap: wrap; gap: 6px 14px; align-items: center; margin-top: 10px; font-size: 14px; color: var(--soft); }
#formats { display: flex; gap: 6px; }
#formats button { padding: 2px 10px; font-size: 13px; }
#formats button[aria-pressed="true"] { background: var(--pick); border-color: var(--brand); color: var(--ink); }
#filters select, #filters input { border: 1px solid var(--line); border-radius: 6px; background: var(--paper); padding: 3px 6px; }
#folder { max-width: 260px; }
main { flex: 1; min-height: 0; display: grid; grid-template-columns: minmax(320px, 5fr) 6fr; }
#left { overflow: auto; border-right: 1px solid var(--line); }
#summary { padding: 10px 20px; color: var(--soft); font-size: 14px; }
#results { list-style: none; margin: 0; padding: 0 0 20px; }
#results li { padding: 12px 20px; border-top: 1px solid var(--line); cursor: pointer; }
#results li:hover { background: var(--paper); }
#results li[aria-selected="true"] { background: var(--pick); box-shadow: inset 4px 0 var(--brand); }
.name { font-weight: 650; overflow-wrap: anywhere; }
.meta { font-size: 13px; color: var(--soft); overflow-wrap: anywhere; }
.snippet { margin-top: 4px; font-size: 14px; overflow-wrap: anywhere; }
.page { color: var(--soft); font-size: 13px; }
mark { background: var(--mark); color: var(--mark-ink); border-radius: 2px; padding: 0 1px; }
#right { display: flex; flex-direction: column; min-width: 0; min-height: 0; background: var(--paper); }
#docbar { display: flex; gap: 8px; align-items: center; padding: 12px 24px; border-bottom: 1px solid var(--line); }
#docname { flex: 1; min-width: 0; font-weight: 650; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
#body { flex: 1; overflow: auto; padding: 16px 24px 40px; }
#body p { margin: 0 0 8px; max-width: 46em; overflow-wrap: anywhere; white-space: pre-wrap; }
#body .split { color: var(--soft); font-size: 13px; border-top: 1px solid var(--line); margin: 18px 0 8px; padding-top: 4px; }
.empty { color: var(--soft); padding: 40px 24px; max-width: 34em; }
.empty strong { color: var(--ink); font-size: 18px; display: block; margin-bottom: 6px; }
.empty button { margin-top: 14px; }
footer {
  display: flex; gap: 10px; align-items: center; padding: 8px 20px; background: var(--paper);
  border-top: 1px solid var(--line); font-size: 14px;
}
#state { flex: 1; min-width: 0; color: var(--soft); overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
#state.bad, #summary.error, .error { color: var(--bad); }
dialog { border: 1px solid var(--line); border-radius: 10px; background: var(--paper); color: var(--ink); width: min(560px, 92vw); padding: 18px 20px; }
dialog::backdrop { background: rgba(0, 0, 0, .4); }
dialog h2 { font-size: 17px; margin: 0 0 8px; }
#where { display: flex; gap: 8px; margin-bottom: 8px; }
#where input { flex: 1; min-width: 0; padding: 5px 8px; border: 1px solid var(--line); border-radius: 6px; background: var(--desk); }
.list { height: 270px; overflow: auto; border: 1px solid var(--line); border-radius: 6px; margin: 0; padding: 4px; list-style: none; }
.list button { display: block; width: 100%; text-align: left; border: 0; background: none; padding: 4px 8px; white-space: normal; overflow-wrap: anywhere; }
.list button:hover { background: var(--pick); }
.list li.plain { padding: 5px 8px; font-size: 14px; overflow-wrap: anywhere; }
.actions { display: flex; gap: 8px; justify-content: flex-end; margin-top: 12px; }
@media (max-width: 760px) {
  main { grid-template-columns: 1fr; grid-template-rows: 1fr 1fr; }
  #left { border-right: 0; border-bottom: 1px solid var(--line); }
}
</style>
</head>
)GUI",
R"GUI(<body>
<header>
  <form id="form" role="search">
    <h1>HanSeek</h1>
    <input id="query" type="search" autocomplete="off" autofocus aria-label="검색어" placeholder="문서 안의 낱말로 찾기  예: 예산 집행">
    <button class="main">검색</button>
  </form>
  <div id="filters">
    <div id="formats" role="group" aria-label="파일 형식"></div>
    <label>폴더 <select id="folder"><option value="">전체</option></select></label>
    <label>수정한 날 <input id="after" type="date" aria-label="이날부터"></label>
    <label>~ <input id="before" type="date" aria-label="이날까지"></label>
  </div>
</header>
<main>
  <section id="left" aria-label="검색 결과">
    <div id="summary" role="status"></div>
    <ul id="results" role="listbox" aria-label="찾은 문서"></ul>
    <div id="guide" class="empty" hidden></div>
  </section>
  <section id="right" aria-label="문서 본문">
    <div id="docbar" hidden>
      <div id="docname"></div>
      <button id="reveal">위치 보기</button>
      <button id="open" class="main">파일 열기</button>
    </div>
    <div id="body" tabindex="0"><div class="empty">왼쪽에서 문서를 고르면 본문을 여기서 볼 수 있습니다.</div></div>
  </section>
</main>
<footer>
  <div id="state" role="status"></div>
  <button id="failures" hidden></button>
  <button id="add">폴더 추가</button>
  <button id="refresh">새로 고침</button>
  <button id="quit">끄기</button>
</footer>
<dialog id="picker" aria-labelledby="pickTitle">
  <h2 id="pickTitle">검색할 폴더 고르기</h2>
  <div id="where">
    <button id="up" type="button">위로</button>
    <input id="path" aria-label="폴더 경로" autocomplete="off">
    <button id="go" type="button">이동</button>
  </div>
  <ul id="folders" class="list"></ul>
  <div id="pickError" class="error" role="alert"></div>
  <div class="actions"><button id="cancel" type="button">취소</button><button id="choose" type="button" class="main">이 폴더 추가</button></div>
</dialog>
<dialog id="failed" aria-labelledby="failTitle">
  <h2 id="failTitle">읽지 못한 문서</h2>
  <ul id="failList" class="list"></ul>
  <div class="actions"><button id="failClose" type="button">닫기</button></div>
</dialog>
)GUI",
R"GUI(<script>
"use strict";
const $ = id => document.getElementById(id);
const token = location.hash.slice(1) || sessionStorage.getItem("hanseek") || "";
sessionStorage.setItem("hanseek", token);
history.replaceState(null, "", "/");
let state = {}, hits = [], terms = [], picked = -1, types = new Set(), searchNo = 0, textNo = 0, stopped = false;

async function call(name, args = {}) {
  let r;
  try {
    r = await fetch("/api/" + name, {method: "POST", headers: {"X-HanSeek-Token": token}, body: JSON.stringify(args)});
  } catch (e) {
    throw new Error("HanSeek이 꺼져 있습니다. 프로그램을 다시 실행하세요");
  }
  const data = await r.json();
  if (!r.ok) throw new Error(data.error || "요청을 처리하지 못했습니다");
  return data;
}
function el(tag, cls, text) {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text !== undefined) e.textContent = text;
  return e;
}
const fileName = p => p.split(/[\\/]/).pop().normalize("NFC");
const folderName = p => p.slice(0, p.length - p.split(/[\\/]/).pop().length - 1).normalize("NFC");
function say(text, bad) { $("state").textContent = text; $("state").classList.toggle("bad", !!bad); }

// \x01과 \x02 사이를 강조
function addMarked(parent, text) {
  for (const part of text.split("\x01")) {
    const i = part.indexOf("\x02");
    if (i < 0) { parent.append(part); continue; }
    parent.append(el("mark", "", part.slice(0, i)), part.slice(i + 1));
  }
}
function markTerms(text) {
  const words = terms.filter(t => t).map(t => t.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")).sort((a, b) => b.length - a.length);
  return words.length ? text.replace(new RegExp(words.join("|"), "gi"), m => "\x01" + m + "\x02") : text;
}

async function refreshStatus() {
  state = await call("status");
  const job = state.job;
  const none = !state.ready || !state.roots.length;
  $("add").disabled = job.running;
  $("refresh").disabled = job.running || none;
  if (job.running) say(job.total ? `색인하는 중: ${job.done.toLocaleString()} / ${job.total.toLocaleString()}` : "바뀐 파일을 찾는 중");
  else if (job.failed) say(job.message, true);
  else if (none) say("색인한 폴더 없음");
  else say(`문서 ${state.documents.toLocaleString()}개 색인됨` + (job.message ? `. 마지막 갱신: ${job.message}` : ""));
  $("failures").hidden = !job.failures.length;
  $("failures").textContent = `읽지 못한 문서 ${job.failures.length}개`;
  if (!none) drawFilters();
  if (!hits.length && !$("query").value.trim()) guide(none && !job.running);
  if (job.running) setTimeout(() => refreshStatus().then(() => { if (!state.job.running && $("query").value.trim()) search(); }).catch(fail), 300);
}
function fail(e) { if (!stopped) say(e.message, true); }
function drawFilters() {
  $("formats").replaceChildren(...state.formats.map(f => {
    const b = el("button", "", `${f.name.toUpperCase()} ${f.count.toLocaleString()}`);
    b.type = "button";
    b.setAttribute("aria-pressed", types.has(f.name));
    b.onclick = () => { types.has(f.name) ? types.delete(f.name) : types.add(f.name); drawFilters(); search(); };
    return b;
  }));
  const before = $("folder").value;
  $("folder").replaceChildren(new Option("전체", ""), ...state.roots.map(r => new Option(r.normalize("NFC"), r)));
  $("folder").value = state.roots.includes(before) ? before : "";
}
function guide(first) {
  const box = $("guide");
  box.hidden = false;
  $("summary").textContent = "";
  if (first) {
    const b = el("button", "main", "폴더 고르기");
    b.onclick = () => showFolder("");
    box.replaceChildren(el("strong", "", "검색할 폴더를 고르세요"), "폴더 안의 HWP, HWPX, PDF, TXT 문서를 읽어 본문으로 찾을 수 있게 합니다. 문서는 이 컴퓨터 밖으로 나가지 않습니다.", el("br"), b);
  } else {
    box.replaceChildren(el("strong", "", "문서에 있는 낱말을 적으세요"), "여러 낱말은 모두 들어 있는 문서를 찾습니다. \"예산 집행\"처럼 큰따옴표로 묶으면 그대로 이어진 구문을, -추경처럼 빼기를 붙이면 그 낱말이 없는 문서를 찾습니다.");
  }
}

async function search() {
  const query = $("query").value.trim();
  const no = ++searchNo;
  if (!query) { hits = []; $("results").replaceChildren(); clearDoc(); guide(!state.ready); return; }
  try {
    const r = await call("search", {query, type: [...types].join(","), folder: $("folder").value, after: $("after").value, before: $("before").value});
    if (no !== searchNo) return;  // 늦게 온 이전 결과는 버림
    hits = r.hits; terms = r.terms; picked = -1;
    $("guide").hidden = true;
    const more = r.total > hits.length ? `, 앞의 ${hits.length}개 표시` : "";
    $("summary").classList.remove("error");
    $("summary").textContent = r.total ? `문서 ${r.total.toLocaleString()}개 (${r.milliseconds.toFixed(1)} ms${more})` : "찾은 문서가 없습니다. 낱말을 줄이거나 필터를 풀어 보세요.";
    $("results").replaceChildren(...hits.map(drawHit));
    clearDoc();
    if (hits.length) pick(0);
    $("left").scrollTop = 0;
  } catch (e) {
    if (no !== searchNo) return;
    hits = []; $("results").replaceChildren(); $("guide").hidden = true; clearDoc();
    $("summary").classList.add("error");
    $("summary").textContent = e.message;
  }
}
)GUI",
R"GUI(
function drawHit(h, i) {
  const li = el("li");
  li.setAttribute("role", "option");
  li.append(el("div", "name", fileName(h.path)));
  const day = new Date(h.modified * 1000).toLocaleDateString("sv-SE");  // 2026-11-22 형식
  li.append(el("div", "meta", `${h.format.toUpperCase()}, ${day}, 일치 문단 ${h.matches}개, ${folderName(h.path)}`));
  for (const s of h.snippets) {
    const d = el("div", "snippet");
    if (s.page) d.append(el("span", "page", `${s.page}쪽 `));
    addMarked(d, s.text);
    li.append(d);
  }
  li.onclick = () => pick(i);
  li.ondblclick = () => openDoc(false);
  return li;
}
function clearDoc() {
  ++textNo;
  $("docbar").hidden = true;
  $("body").replaceChildren(el("div", "empty", "왼쪽에서 문서를 고르면 본문을 여기서 볼 수 있습니다."));
}
async function pick(i) {
  if (i < 0 || i >= hits.length || i === picked) return;
  picked = i;
  [...$("results").children].forEach((li, k) => li.setAttribute("aria-selected", k === i));
  $("results").children[i].scrollIntoView({block: "nearest"});
  const h = hits[i], no = ++textNo;
  $("docname").textContent = fileName(h.path);
  $("docname").title = h.path;
  $("docbar").hidden = false;
  // 첫 일치 문단이 보이도록 그 조금 앞부터 읽음
  const target = h.snippets.length ? h.snippets[0].paragraph : 0;
  try {
    const r = await call("text", {path: h.path, from: target < 300 ? 0 : target - 20});
    if (no !== textNo) return;
    $("body").replaceChildren();
    if (r.from > 0) $("body").append(moreButton(h, r, true));
    addParagraphs(r, no, h, target);
  } catch (e) {
    if (no === textNo) $("body").replaceChildren(el("div", "empty error", e.message));
  }
}
function addParagraphs(r, no, h, target) {
  let page = 0;
  r.paragraphs.forEach((p, k) => {
    if (p.page !== page) { page = p.page; $("body").append(el("div", "split", `${page}쪽`)); }
    const line = el("p");
    addMarked(line, markTerms(p.text));
    $("body").append(line);
    if (r.from + k === target) requestAnimationFrame(() => line.scrollIntoView({block: "center"}));
  });
  if (r.from + r.paragraphs.length < r.total) $("body").append(moreButton(h, r, false));
}
function moreButton(h, r, first) {
  const b = el("button", "", first ? "처음부터 보기" : "이어서 보기");
  b.onclick = async () => {
    const no = textNo;
    try {
      const next = await call("text", {path: h.path, from: first ? 0 : r.from + r.paragraphs.length});
      if (no !== textNo) return;
      if (first) $("body").replaceChildren(); else b.remove();
      addParagraphs(next, no, h, first ? 0 : -1);
    } catch (e) { fail(e); }
  };
  return b;
}
async function openDoc(reveal) {
  if (picked < 0) return;
  try { await call("open", {path: hits[picked].path, reveal}); } catch (e) { say(e.message, true); }
}

async function showFolder(path) {
  if (!$("picker").open) $("picker").showModal();
  $("pickError").textContent = "";
  try {
    const r = await call("folders", {path});
    $("path").value = r.path;
    $("up").disabled = !r.parent;
    $("up").onclick = () => showFolder(r.parent);
    $("choose").disabled = !r.path;
    $("folders").replaceChildren(...r.folders.map(f => {
      const li = el("li"), b = el("button", "", f.name);
      b.type = "button";
      b.onclick = () => showFolder(f.path);
      li.append(b);
      return li;
    }));
    if (!r.folders.length) $("folders").append(el("li", "plain", "하위 폴더 없음"));
    $("folders").scrollTop = 0;
  } catch (e) { $("pickError").textContent = e.message; }
}
async function startIndex(folders) {
  try { await call("index", {folders}); $("picker").close(); $("guide").hidden = true; await refreshStatus(); }
  catch (e) { $("picker").open ? $("pickError").textContent = e.message : say(e.message, true); }
}

$("form").onsubmit = e => { e.preventDefault(); search(); };
let typing;
$("query").oninput = e => { clearTimeout(typing); if (!e.isComposing) typing = setTimeout(search, 250); };
$("query").addEventListener("compositionend", () => { clearTimeout(typing); typing = setTimeout(search, 250); });
for (const id of ["folder", "after", "before"]) $(id).onchange = search;
document.onkeydown = e => {
  if ($("picker").open || $("failed").open || e.isComposing) return;
  const inField = e.target.matches("select, input[type=date]");
  if (!inField && (e.key === "ArrowDown" || e.key === "ArrowUp") && hits.length) { e.preventDefault(); pick(picked + (e.key === "ArrowDown" ? 1 : -1)); }
  else if (e.key === "/" && !e.target.matches("input, select")) { e.preventDefault(); $("query").select(); }
};
$("open").onclick = () => openDoc(false);
$("reveal").onclick = () => openDoc(true);
$("add").onclick = () => showFolder("");
$("refresh").onclick = () => startIndex([]);
$("cancel").onclick = () => $("picker").close();
$("go").onclick = () => showFolder($("path").value.trim());
$("path").onkeydown = e => { if (e.key === "Enter" && !e.isComposing) { e.preventDefault(); showFolder($("path").value.trim()); } };
$("choose").onclick = () => startIndex([$("path").value.trim()]);
$("failures").onclick = () => {
  $("failList").replaceChildren(...state.job.failures.map(f => el("li", "plain", `${f.path.normalize("NFC")} (${f.reason})`)));
  $("failed").showModal();
};
$("failClose").onclick = () => $("failed").close();
$("quit").onclick = async () => {
  try { await call("quit"); } catch (e) { return fail(e); }
  stopped = true;
  document.body.replaceChildren(el("div", "empty", "HanSeek을 껐습니다. 이 창은 닫아도 됩니다."));
};
window.onhashchange = () => { if (location.hash.length > 1) location.reload(); };  // 다시 켠 프로그램의 새 주소
refreshStatus().catch(fail);
</script>
</body>
</html>
)GUI"};
