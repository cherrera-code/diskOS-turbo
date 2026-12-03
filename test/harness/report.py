import glob
import html
import json
import os
import sys
import xml.etree.ElementTree as ET


def junit_counts(out, part):
    rows = []
    for path in sorted(glob.glob(os.path.join(out, f"junit-{'*' if part == 'all' else part}.xml"))):
        root = ET.parse(path).getroot()
        suites = [root] if root.tag == "testsuite" else root.findall("testsuite")
        c = {k: sum(int(s.get(k, 0)) for s in suites) for k in ("tests", "failures", "errors", "skipped")}
        name = os.path.basename(path)[6:-4]
        rows.append(f"| {name} | {c['tests'] - c['failures'] - c['errors'] - c['skipped']} | "
                    f"{c['failures'] + c['errors']} | {c['skipped']} |")
        for s in suites:
            for case in s.iter("testcase"):
                if case.find("failure") is not None or case.find("error") is not None:
                    rows.append(f"| ❌ `{case.get('name')}` | | | |")
    return rows


def crawl_summary(out, part):
    if part not in ("all", "crawl", "monkey"):
        return []
    crawls = []
    for path in sorted(glob.glob(os.path.join(out, "artifacts", "*", "crawl.json"))):
        with open(path) as f:
            crawls.append(json.load(f))
    lines = [] if not crawls else [f"**Crawl**: {len(crawls)} roots, {sum(c['states'] for c in crawls)} states, "
             f"{sum(c['edges'] for c in crawls)} edges, {sum(c['dead'] for c in crawls)} dead taps, "
             f"{sum(len(c['warnings']) for c in crawls)} warnings, {sum(len(c['unreachable']) for c in crawls)} "
             f"unreachable"]
    monkeys = []
    for path in sorted(glob.glob(os.path.join(out, "artifacts", "*", "monkey.json"))):
        with open(path) as f:
            monkeys.append(json.load(f))
    for m in monkeys:
        lines.append(f"**Monkey** seed {m['seed']}: {m.get('actions', len(m.get('log', [])))} actions, "
                     f"{m.get('states', '?')} states")
    return lines


def contact_sheet(out):
    groups = []
    for d in sorted(glob.glob(os.path.join(out, "artifacts", "*"))):
        shots = sorted(glob.glob(os.path.join(d, "**", "*.png"), recursive=True))
        if shots:
            groups.append((os.path.basename(d), shots))
    parts = ["<!doctype html><meta charset=utf-8><title>discfw UI screenshots</title><style>",
             "body{font:13px sans-serif;background:#111;color:#ddd}h2{font-size:14px;margin:24px 0 6px}",
             "figure{display:inline-block;margin:4px;width:184px;vertical-align:top}",
             "img{width:180px;height:180px;border-radius:50%;background:#000}",
             "figcaption{font-size:11px;word-break:break-all}</style>",
             f"<h1>discfw UI: {sum(len(s) for _, s in groups)} screenshots</h1>"]
    for name, shots in groups:
        parts.append(f"<h2>{html.escape(name)}</h2>")
        for s in shots:
            rel = os.path.relpath(s, out)
            parts.append(f"<figure><a href='{html.escape(rel)}'><img loading=lazy src='{html.escape(rel)}'></a>"
                         f"<figcaption>{html.escape(os.path.basename(s))}</figcaption></figure>")
    with open(os.path.join(out, "index.html"), "w") as f:
        f.write("\n".join(parts))
    return sum(len(s) for _, s in groups)


def main(out, part):
    lines = []
    rows = junit_counts(out, part)
    if rows:
        lines += ["", "| suite | passed | failed | skipped |", "|---|---|---|---|", *rows]
    lines += [""] + crawl_summary(out, part)
    n = contact_sheet(out)
    lines.append(f"{n} screenshots in `index.html` (artifact)")
    print("\n".join(lines))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else "all")
