#!/usr/bin/env python3
"""Build widgets/editor/index.html from editor.src.html.

Inlines the reference engine, the bundled widgets with their sample responses and the Claude
prompt template, so the editor works as a single file (also from file://).

    python3 widgets/editor/build.py
"""
import json
import pathlib
import re
import sys

HERE = pathlib.Path(__file__).resolve().parent
WIDGETS = HERE.parent
SRC = HERE / "editor.src.html"
OUT = HERE / "index.html"


def js_literal(value):
    """JSON as a JavaScript literal that is safe inside <script>."""
    text = json.dumps(value, ensure_ascii=False, indent=None, separators=(",", ":"))
    return text.replace("</", "<\\/").replace("\u2028", "\\u2028").replace("\u2029", "\\u2029")


def load_widgets():
    out = []
    for path in sorted(WIDGETS.glob("*.json")):
        spec = json.loads(path.read_text(encoding="utf-8"))
        sample_path = WIDGETS / "samples" / path.name
        xml_path = sample_path.with_suffix(".xml")
        if sample_path.exists():
            sample = json.loads(sample_path.read_text(encoding="utf-8"))
        elif xml_path.exists():  # RSS/Atom feed, kept as text; the editor parses it like the Knobbi
            sample = xml_path.read_text(encoding="utf-8")
        else:
            sample = None
        out.append({"id": spec.get("id", path.stem), "spec": spec, "sample": sample})
    if not out:
        sys.exit("no widgets found in " + str(WIDGETS))
    return out


def load_prompt():
    text = (WIDGETS / "PROMPT.md").read_text(encoding="utf-8")
    # The template is the block fenced with four backticks (it contains ``` blocks itself).
    m = re.search(r"^````[a-z]*\n(.*?)^````\s*$", text, re.S | re.M)
    if not m:
        sys.exit("PROMPT.md: no ```` fenced template found")
    template = m.group(1)
    for key in ("{{IDEE}}", "{{API_URL}}", "{{BEISPIEL}}"):
        if key not in template:
            sys.exit("PROMPT.md: placeholder %s missing" % key)
    return template


def main():
    html = SRC.read_text(encoding="utf-8")
    engine = (WIDGETS / "engine.js").read_text(encoding="utf-8")
    if "</script" in engine.lower():
        sys.exit("engine.js contains </script")
    icons = (WIDGETS / "icons.js").read_text(encoding="utf-8")
    if "</script" in icons.lower():
        sys.exit("icons.js contains </script")
    parts = {
        "/*@ENGINE@*/": engine,
        "/*@ICONS@*/": icons,
        "/*@WIDGETS@*/": js_literal(load_widgets()),
        "/*@PROMPT@*/": js_literal(load_prompt()),
    }
    for marker, content in parts.items():
        if html.count(marker) != 1:
            sys.exit("editor.src.html: marker %s must appear exactly once" % marker)
        html = html.replace(marker, content)
    html = html.replace("<!--@SOURCE@-->", "<!-- Erzeugt von widgets/editor/build.py aus editor.src.html. Nicht von Hand ändern. -->")
    OUT.write_text(html, encoding="utf-8")
    print("wrote %s (%d bytes)" % (OUT.relative_to(WIDGETS.parent), len(html.encode("utf-8"))))


if __name__ == "__main__":
    main()
