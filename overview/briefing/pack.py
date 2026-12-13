"""Build the single-file offline presentation using the Python standard library."""
from base64 import b64encode
import json
from pathlib import Path
import re

BASE = Path(__file__).resolve().parent
ROOT = BASE.parents[1]
OUTPUT = ROOT / "build/briefing"
VENDOR = BASE.parent / "vendor"
DATA = BASE / "experiment/observed.json"


def checked_data():
    data = json.loads(DATA.read_text())
    rows = data["trials"]
    # The narrative, chart labels and selection indices assume this particular
    # experiment. Fail loudly if a new capture changes its interpretation.
    expected = [(m, f, r, clk) for m, f, r in ("AAA", "AAB", "BAB", "BBB")
                for clk in (1, 2, 4, 6, 99)]
    keys = [(t["model"], t["fw"], t["rtl"], t["clock"]) for t in rows]
    if keys != expected or data["startMask"] != {"A": 1, "B": 3}:
        raise ValueError("Review the case labels and slide order before exporting")
    for i, row in enumerate(rows):
        result = "active"
        if i in (7, 8, 9, 12, 13, 14):
            result = "rejected"
        if i == 19:
            result = "no_start"
        same = i not in (7, 8, 9)
        sw = "timeout" if i == 19 else result if same else "active"
        if (row["same"], row["rtlResult"], row["swResult"]) != (
                same, result, sw):
            raise ValueError(f"Review narrative for case {i+1}")
        trace = row["trace"]
        starts = [k for k, (_, a, _, _) in enumerate(trace) if a == 8]
        if starts != ([] if i == 19 else [row["clock"]+1] if i >= 15 else [2]):
            raise ValueError(f"Unexpected START position in case {i+1}")
        if same != all(q == r for op, _, q, r in trace if op == "R"):
            raise ValueError(f"Read comparison failed for case {i+1}")
    return data


def url(path, mime):
    return "data:" + mime + ";base64," + b64encode(path.read_bytes()).decode()


def evidence():
    """Use actual source lines. The code tour should change with the lab."""
    def fragment(name, first, last):
        lines = (BASE / "experiment" / name).read_text().splitlines()
        a = next(i for i, line in enumerate(lines) if first in line)
        b = next(i for i, line in enumerate(lines[a:], a) if last in line)
        return dict(name=name, start=a+1, lines=lines[a:b+1])
    return [
        [fragment("isp_gate.sv", "wire [1:0] ready", "`endif"),
         fragment("isp_gate.sv", "8'h08:", "active <= 1;")],
        [fragment("run.py", "body = run(['iverilog'", "masks[rev] ="),
         fragment("isp_model.c", "else if (addr == 8", "s->slot++;")],
        [fragment("start.c", "ISP(0x00) = 1", "    REG(0x13820030)")],
        [fragment("run.py", "tx = ''.join", "observed = {int"),
         fragment("replay.sv", "if (!wr) $display", "slot=slot+1;")],
    ]


def build():
    html = (BASE / "index.html").read_text()
    excerpt = html.split('<template id="projectExcerpt">', 1)[1].split("</template>", 1)[0]
    for name, body in re.findall(r"<article><b>(.*?)</b>\s*<pre>(.*?)</pre>", excerpt, re.S):
        path = ROOT / name
        lines = iter(line.strip() for line in path.read_text().splitlines())
        if any(line.strip() not in lines for line in body.splitlines()):
            raise ValueError(f"Quoted log excerpts have changed in {name}")
    data = json.dumps(checked_data(), separators=(",", ":"))
    excerpts = json.dumps(evidence(), ensure_ascii=False, separators=(",", ":"))
    (BASE / "trials.js").write_text(f"const ISP = {data};\nconst EXCERPTS = {excerpts};\n")
    style = (BASE / "briefing.css").read_text()
    style = style.replace("../vendor/PretendardVariable.woff2",
                          url(VENDOR / "PretendardVariable.woff2", "font/woff2"))
    license_text = (VENDOR / "pretendard-LICENSE.txt").read_text()
    html = html.replace('<link rel="stylesheet" href="briefing.css">',
                        f'<style data-deck>\n/* {license_text} */\n{style}</style>')
    html = html.replace("../../logs/shots/s5_p384_home.png",
                        url(ROOT / "logs/shots/s5_p384_home.png", "image/png"))
    for script in re.findall(r'<script src="([a-z]+\.js)"></script>', html):
        content = (BASE / script).read_text()
        if "</script" in content.lower():
            raise ValueError(f"Unexpected closing tag in {script}")
        html = html.replace(f'<script src="{script}"></script>',
                            f"<script>\n{content}\n</script>")
    if re.search(r'<(?:img|script) src="(?!data:)|<link rel="stylesheet"', html):
        raise ValueError("Offline asset not inlined")
    OUTPUT.mkdir(parents=True, exist_ok=True)
    path = OUTPUT / "Mobile-SoC.html"
    path.write_text(html)
    print(f"{path.relative_to(ROOT)}  {path.stat().st_size:,} bytes")


if __name__ == "__main__":
    build()
