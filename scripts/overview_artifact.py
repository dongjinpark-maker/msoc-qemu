#!/usr/bin/env python3
"""Build the copy of overview/ that is published as the claude.ai artifact.

Usage: scripts/overview_artifact.py            -> build/overview-artifact (recreated)
       then publish every file listed in build/overview-artifact/files.txt, replacing the
       artifact's files (slug in plan.md).

The page in overview/ is opened from disk. It loads three.js and the font from overview/vendor
and links to files of the repository (logs, documents, sources). A published artifact can load
only its own files and a few CDNs, and nothing of the repository is there. So this copy

  - loads three.js r160 from cdnjs (pinned by hash) and Pretendard 1.3.9 from jsdelivr. Both were
    downloaded on 2026-12-12 and are byte-identical to the files in overview/vendor; the hashes
    below are checked against overview/vendor at every build (no network access here);
  - carries the records the pages link to (the logs named in content.js, the lab's four files)
    in records.js and shows them in a dialog (artifact.js). The home directory in them is
    replaced by /home/user;
  - answers a link to any other repository file with the repository path instead of following it;
  - takes the artifact's title and gets the search description the artifact server asks for.

Nothing else of the pages is changed.
"""
import base64, hashlib, json, pathlib, re, shutil, sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
SRC = ROOT / "overview"
OUT = ROOT / "build/overview-artifact"

TITLE = "QEMU Android 부팅 환경 개요"
SEARCH = ("QEMU 기반 가상 SoC 머신 msoc가 Boot ROM에서 Android 17 홈 화면과 Trusty 통신까지 올라가는 과정을 "
          "6개 챕터의 3D 장면으로 재생하는 설명 페이지입니다. 재생과 탐색, 챕터별 상세와 퀴즈, 검증 수치와 로그, "
          "주소별 동작을 살펴보는 SoC 실습 화면이 있습니다. 어두운 배경에 연두색 강조를 쓴 플레이어 형태이고, "
          "부팅 시퀀스 개요나 boot flow explainer에 해당합니다.")
THREE_URL = "https://cdnjs.cloudflare.com/ajax/libs/three.js/0.160.0/three.min.js"
THREE_SHA256 = "170c6789f43217c96b3170f4b42fafe135de7f7cd48497a4218f9757ee1d49fa"
FONT_URL = "https://cdn.jsdelivr.net/npm/pretendard@1.3.9/dist/web/variable/woff2/PretendardVariable.woff2"
FONT_SHA256 = "9599f12fd42fc0bce1cd50b47a0c022e108d7aa64dd0d1bb0ed44f3282d900b4"
HOME = re.compile(r"/home/(?!user\b|cuttlefish\b|metrics\b)[A-Za-z0-9_.-]+")

ARTIFACT_JS = r"""'use strict';
// Published copy only (scripts/overview_artifact.py). Records of the repository that the pages
// link to are in records.js and open in a dialog. Other repository files are named, not followed.
(()=>{
  const depth=Number(document.documentElement.dataset.depth||0), page=depth?'lab':'index';
  const css=document.createElement('style');
  css.textContent='#fileView{width:min(94vw,860px)}'+
    '#fileView .fvHead{display:flex;justify-content:space-between;align-items:center;gap:16px;position:sticky;top:0;background:#14181f;padding:18px 0 10px;font:600 14px ui-monospace,Consolas,monospace;color:var(--lime);overflow-wrap:anywhere}'+
    '#fileView .fvHead button{flex:none;width:32px;height:32px;color:#fff;font-size:16px}'+
    '#fileView p{color:#afb6c2;font-size:14px;margin:0 0 12px}'+
    '#fileView pre{font-size:12.5px;line-height:1.6;margin:0}';
  const dlg=document.createElement('dialog');
  dlg.id='fileView';
  dlg.innerHTML='<div class="fvHead"><b></b><button type="button" aria-label="닫기">✕</button></div><p></p><pre></pre>';
  document.head.append(css);document.body.append(dlg);
  const head=dlg.querySelector('b'), note=dlg.querySelector('p'), pre=dlg.querySelector('pre');
  dlg.querySelector('button').onclick=()=>dlg.close();
  dlg.onclick=e=>{
    if(e.target!==dlg)return;
    const r=dlg.getBoundingClientRect();
    if(e.clientX<r.left||e.clientX>r.right||e.clientY<r.top||e.clientY>r.bottom)dlg.close();
  };
  function show(title,text,body){
    head.textContent=title;note.textContent=text;pre.textContent=body||'';pre.hidden=!body;
    if(!dlg.open)dlg.showModal();
    dlg.scrollTop=0;
  }
  document.addEventListener('click',e=>{
    const a=e.target.closest&&e.target.closest('a[href]');
    if(!a)return;
    const href=a.getAttribute('href');
    if(/^(#|[a-z][a-z0-9+.-]*:)/i.test(href))return;
    const rec=RECORDS[page+':'+href];
    const ups=(href.match(/^(\.\.\/)+/)||[''])[0].length/3;
    if(rec){
      e.preventDefault();show(rec.path,rec.note,rec.text);
    }else if(ups>depth){
      e.preventDefault();show(href.slice(ups*3),'이 파일은 게시본에 넣지 않았습니다. 프로젝트 저장소의 위 경로에 있습니다.');
    }
  });
  // keys typed while the dialog is open are not player shortcuts
  document.addEventListener('keydown',e=>{if(dlg.open)e.stopPropagation()},true);
})();
"""


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def sub1(text, old, new, what):
    if text.count(old) != 1:
        sys.exit(f"{what}: expected exactly one {old!r}")
    return text.replace(old, new)


def record(path, note="프로젝트 저장소의 기록입니다."):
    text = (ROOT / path).read_text()
    clean = HOME.sub("/home/user", text)
    if clean != text:
        note += " 홈 디렉터리 경로는 바꿔 적었습니다."
    return {"path": path, "note": note, "text": clean}


def main():
    if sha256(SRC / "vendor/three.min.js") != THREE_SHA256:
        sys.exit("overview/vendor/three.min.js is not the file the cdnjs URL was checked against")
    if sha256(SRC / "vendor/PretendardVariable.woff2") != FONT_SHA256:
        sys.exit("overview/vendor/PretendardVariable.woff2 is not the file the jsdelivr URL was checked against")
    sri = "sha384-" + base64.b64encode(hashlib.sha384((SRC / "vendor/three.min.js").read_bytes()).digest()).decode()

    if OUT.exists():
        shutil.rmtree(OUT)
    (OUT / "lab").mkdir(parents=True)
    (OUT / "shots").mkdir()

    html = (SRC / "index.html").read_text()
    title = re.search(r"<title>.*?</title>", html).group()
    html = sub1(html, title, f'<title>{TITLE}</title>\n<meta name="claude:search" content="{SEARCH}">', "index.html")
    html = sub1(html, '<script defer src="vendor/three.min.js"></script>',
                f'<script defer src="{THREE_URL}" integrity="{sri}" crossorigin="anonymous"></script>', "index.html")
    html = sub1(html, "</head>", '<script defer src="records.js"></script>\n<script defer src="artifact.js"></script>\n</head>', "index.html")
    (OUT / "index.html").write_text(html)

    css = (SRC / "style.css").read_text()
    (OUT / "style.css").write_text(sub1(css, "url('vendor/PretendardVariable.woff2')", f"url('{FONT_URL}')", "style.css"))

    content = (SRC / "content.js").read_text()
    (OUT / "content.js").write_text(content)
    shutil.copy(SRC / "scene.js", OUT / "scene.js")
    player = (SRC / "player.js").read_text()
    (OUT / "player.js").write_text(sub1(player, "../logs/shots/s5_p384_home.png", "shots/s5_p384_home.png", "player.js"))
    shutil.copy(ROOT / "logs/shots/s5_p384_home.png", OUT / "shots/s5_p384_home.png")
    for shot in sorted((SRC / "shots").glob("[0-9][0-9].webp")):
        shutil.copy(shot, OUT / "shots" / shot.name)

    lab = (SRC / "lab/index.html").read_text()
    lab = sub1(lab, '<html lang="ko">', '<html lang="ko" data-depth="1">', "lab/index.html")
    lab = sub1(lab, '<script src="lab.js"></script>',
               '<script src="lab.js"></script>\n<script src="../records.js"></script>\n<script src="../artifact.js"></script>', "lab/index.html")
    (OUT / "lab/index.html").write_text(lab)
    shutil.copy(SRC / "lab/lab.js", OUT / "lab/lab.js")

    records = {}
    for name in sorted(set(re.findall(r"\b\d+_\w+\.log\b", content))):
        records["index:../logs/" + name] = record("logs/" + name)
    for name in ("observed.txt", "firmware.txt", "probe.S", "probe.py"):
        records["lab:" + name] = record("overview/lab/" + name)
    # every link of the lab page that stays inside overview/lab must be a record or a page
    for href in set(re.findall(r'href="([^"#:]+)"', lab)) | set(re.findall(r"'((?:observed|firmware)\.txt)'", (SRC / "lab/lab.js").read_text())):
        if not href.startswith("../") and "lab:" + href not in records:
            sys.exit(f"lab link without a record: {href}")
    (OUT / "records.js").write_text("// Generated by scripts/overview_artifact.py: text of the records the pages link to.\n"
                                    "const RECORDS=" + json.dumps(records, ensure_ascii=False, indent=0) + ";\n")
    (OUT / "artifact.js").write_text(ARTIFACT_JS)

    for path in OUT.rglob("*"):
        if path.is_file() and path.suffix in (".html", ".js", ".css") and HOME.search(path.read_text()):
            sys.exit(f"{path}: a home directory path is left")
    files = sorted(p for p in OUT.rglob("*") if p.is_file())
    (OUT / "files.txt").write_text("".join(f"{p.relative_to(OUT)}\t{p}\n" for p in files))
    total = sum(p.stat().st_size for p in files)
    print(f"{len(files)} files, {total} bytes -> {OUT}")
    print(f"records: {len(records)} ({', '.join(sorted(r['path'] for r in records.values()))})")


if __name__ == "__main__":
    main()
