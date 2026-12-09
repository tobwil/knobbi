#!/usr/bin/env python3
"""Build the web pages the Knobbi serves, gzipped, for the firmware (main/CMakeLists.txt runs this).

    python3 firmware/web/build.py OUT_DIR

app.html.gz     firmware/web/app.html with the widget catalog (widgets/*.json and their short
                descriptions from the editor) inlined
editor.html.gz  widgets/editor/index.html, the widget editor (built by widgets/editor/build.py)
"""
import gzip
import json
import pathlib
import re
import sys

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent.parent
WIDGETS = ROOT / "widgets"


def descriptions():
    """The short descriptions in the editor's DESC table, in its order."""
    src = (WIDGETS / "editor" / "editor.src.html").read_text(encoding="utf-8")
    block = re.search(r"const DESC=\{(.*?)\};", src, re.S)
    if not block:
        sys.exit("editor.src.html: DESC table not found")
    return dict(re.findall(r"'([a-z0-9-]+)':'((?:[^'\\]|\\.)*)'", block.group(1)))


def catalog():
    desc = descriptions()
    out = []
    for path in sorted(WIDGETS.glob("*.json")):
        spec = json.loads(path.read_text(encoding="utf-8"))
        out.append({"spec": spec, "desc": desc.get(spec["id"], "")})
    order = list(desc)
    out.sort(key=lambda c: order.index(c["spec"]["id"]) if c["spec"]["id"] in order else len(order))
    return out


def js_literal(value):
    text = json.dumps(value, ensure_ascii=False, separators=(",", ":"))
    return text.replace("</", "<\\/").replace("\u2028", "\\u2028").replace("\u2029", "\\u2029")


def write_gz(path, text):
    data = gzip.compress(text.encode("utf-8"), compresslevel=9, mtime=0)
    path.write_bytes(data)
    print("wrote %s (%d bytes, %d gzipped)" % (path.name, len(text.encode("utf-8")), len(data)))


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    out = pathlib.Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    app = (HERE / "app.html").read_text(encoding="utf-8")
    if app.count("/*@CATALOG@*/") != 1:
        sys.exit("app.html: marker /*@CATALOG@*/ must appear exactly once")
    app = app.replace("/*@CATALOG@*/", js_literal(catalog()))
    app = app.replace("<!--@SOURCE@-->", "<!-- Erzeugt von firmware/web/build.py aus app.html. -->")
    write_gz(out / "app.html.gz", app)
    write_gz(out / "editor.html.gz", (WIDGETS / "editor" / "index.html").read_text(encoding="utf-8"))


if __name__ == "__main__":
    main()
