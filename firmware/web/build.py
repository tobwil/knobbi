#!/usr/bin/env python3
"""Build the web pages the Knobbi serves, gzipped, for the firmware (main/CMakeLists.txt runs this).

    python3 firmware/web/build.py OUT_DIR

app.html.gz     firmware/web/app.html with the widget catalog (widgets/*.json and their short
                descriptions from the editor) inlined
editor.html.gz  widgets/editor/index.html, the widget editor (built by widgets/editor/build.py)
knobd.tar.gz    knobd's sources, for install.sh on another Mac
install.sh      web/install.sh: curl -fsSL http://knobbi.local/install.sh | bash
"""
import gzip
import json
import pathlib
import io
import re
import sys
import tarfile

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


KNOBD_SKIP = {"build", "tests", "__pycache__", ".venv", ".pytest_cache"}


def knobd_tarball():
    """knobd/ as knobd.tar.gz, without build output and tests; fixed times, so builds repeat."""
    src = ROOT / "knobd"
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w") as tar:
        for path in sorted(src.rglob("*")):
            rel = path.relative_to(src)
            if any(part in KNOBD_SKIP or part.endswith(".egg-info") for part in rel.parts) or path.is_dir():
                continue
            info = tar.gettarinfo(str(path), arcname=str(pathlib.Path("knobd") / rel))
            info.mtime, info.uid, info.gid, info.uname, info.gname = 0, 0, 0, "", ""
            with open(path, "rb") as fh:
                tar.addfile(info, fh)
    return gzip.compress(buf.getvalue(), compresslevel=9, mtime=0)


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
    tarball = knobd_tarball()
    (out / "knobd.tar.gz").write_bytes(tarball)
    print("wrote knobd.tar.gz (%d bytes)" % len(tarball))
    (out / "install.sh").write_bytes((HERE / "install.sh").read_text(encoding="utf-8")
                                     .replace("@HOST@", "knobbi.local").encode("utf-8"))


if __name__ == "__main__":
    main()
