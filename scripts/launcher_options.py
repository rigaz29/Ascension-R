#!/usr/bin/env python3
"""launcher_options.py - the settings both launchers offer, from the one place they are written.

  python scripts/launcher_options.py          writes launcher/options.json
  python scripts/launcher_options.py --check  exits 1 when that file is not what the sources say

port/launcher.cpp holds the table (s_opt and its lists), the keyboard's keys (k_kb) and the presets (k_presets), and
scripts/title_patches.json the game patches. The launcher in Rust (launcher/) reads the file made of them, so that a
setting added there is in both.
"""
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "launcher", "options.json")
sys.path.insert(0, os.path.join(ROOT, "scripts"))
from lang import decode, strip_comments  # noqa: E402

TOKEN = re.compile(r'\s*(?:(L|u8)?"((?:[^"\\\n]|\\.)*)"|([A-Za-z_]\w*|-?\d+)|([{}(),]))')
# Patches the launcher does not list: other settings switch them (popt_init).
NOT_LISTED = {"unlock_fps", "mlaa_path_off"}


class Text(str):
    """A string literal, apart from a name of the source."""


def tokens(src):
    out, at = [], 0
    src = src.strip()
    while at < len(src):
        m = TOKEN.match(src, at)
        if not m:
            sys.exit("launcher_options: cannot read %r" % src[at:at + 60])
        at = m.end()
        if m.group(2) is not None:
            t = decode(m.group(2), m.group(1) == "L")
            if out and isinstance(out[-1], Text):
                out[-1] = Text(out[-1] + t)      # adjacent literals are one
            else:
                out.append(Text(t))
        else:
            out.append(m.group(3) or m.group(4))
    return out


def tree(tok):
    """{ a, b, { c } } as lists; NAME(a, b) as (NAME, [a, b])."""
    def group(i, end):
        out = []
        while tok[i] != end or isinstance(tok[i], Text):
            t = tok[i]
            if not isinstance(t, Text) and t == "{":
                v, i = group(i + 1, "}")
                out.append(v)
            elif not isinstance(t, Text) and t == ",":
                i += 1
            elif not isinstance(t, Text) and i + 1 < len(tok) and tok[i + 1] == "(" and not isinstance(tok[i + 1], Text):
                v, i = group(i + 2, ")")
                out.append((t, v))
            else:
                out.append(t)
                i += 1
        return out, i + 1
    return group(1, "}")[0]


def initializer(src, head):
    """The { ... } after head in the source, as lists."""
    at = src.index(head)
    at = src.index("{", at + len(head) - 1 if head.endswith("{") else at + len(head))
    depth, i = 0, at
    while True:
        c = src[i]
        if c == '"':
            i += 1
            while src[i] != '"':
                i += 2 if src[i] == "\\" else 1
        elif c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if not depth:
                return tree(tokens(src[at:i + 1]))
        i += 1


def read():
    with open(os.path.join(ROOT, "port", "launcher.cpp"), encoding="utf-8") as f:
        src = strip_comments(f.read())
    lists = {m.group(1): [str(v) for v in initializer(src, m.group(0))]
             for m in re.finditer(r"static const char\* const (k_\w+)\[\] = (?=\{)", src)}
    tabs = [t[2:].lower() for t in re.search(r"enum \{ (T_PLAY[^}]*)T_N \}", src).group(1).replace(",", " ").split()]

    options = []
    for row in initializer(src, "static Opt s_opt[] = "):
        flat = []
        for v in row:                            # LIST(v, n) and SW as the macros have them
            if isinstance(v, tuple):
                flat += v[1] + ["n"]
            elif v == "SW" and not isinstance(v, Text):
                flat += ["k_onoff", "NULL", "2", "NULL"]
            else:
                flat.append(v)
        tab, section, key, default, label, check, values, names, _, short, desc = flat[:11]
        o = {"tab": tab[2:].lower(), "section": str(section), "key": str(key), "default": str(default), "label": str(label)}
        if check == "1":
            o["kind"], o["values"] = "switch", lists[values]
        elif len(flat) > 11:
            o["kind"], o["max"] = "text", int(flat[11])
        else:
            o["kind"], o["values"], o["names"] = "choice", lists[values], lists[names]
            assert len(o["values"]) == len(o["names"]), key
            if short != "NULL":
                o["short"] = lists[short]
                assert len(o["short"]) == len(o["values"]), key
        if isinstance(desc, Text):
            o["desc"] = str(desc)
        assert o["tab"] in tabs, o
        options.append(o)

    body = src[src.index("static const char* patch_desc"):]
    told = dict((str(a), str(b)) for a, b in initializer(body, "d[][2] = "))
    with open(os.path.join(ROOT, "scripts", "title_patches.json"), encoding="utf-8") as f:
        catalog = json.load(f)["patches"]
    patches = [{"id": p["id"], "name": p["name"], "default": bool(p.get("default")), "desc": told.get(p["id"], "")}
               for p in catalog if p["id"] not in NOT_LISTED]
    keys = [{"key": str(k), "label": str(n), "default": str(d)} for k, n, d in initializer(src, "k_kb[][3] = ")]
    presets = []
    for name, desc, on, sets in initializer(src, "static const Preset k_presets[] = "):
        presets.append({"name": str(name), "desc": str(desc), "patches": [str(i) for i in on if isinstance(i, Text)],
                        "set": [[str(v) for v in s] for s in sets if len(s) == 3]})
    return {"note": "Made by scripts/launcher_options.py from port/launcher.cpp and scripts/title_patches.json.",
            "tabs": tabs, "options": options, "patches": patches, "keyboard": keys, "presets": presets}


def main():
    want = json.dumps(read(), ensure_ascii=False, indent=1) + "\n"
    if "--check" in sys.argv[1:]:
        try:
            with open(OUT, encoding="utf-8", newline="") as f:
                have = f.read()
        except OSError:
            have = ""
        if have != want:
            print("launcher/options.json is not what the sources say: run python scripts/launcher_options.py")
            return 1
        print("launcher/options.json is up to date")
        return 0
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write(want)
    d = json.loads(want)
    print("launcher/options.json: %d settings, %d patches, %d keys, %d presets" %
          (len(d["options"]), len(d["patches"]), len(d["keyboard"]), len(d["presets"])))
    return 0


if __name__ == "__main__":
    sys.exit(main())
