"""The mods' archive\\ and text\\ folders as one more update of the game (port/mods.h).

    modpack.py <input.txt> <out folder>

The game reads its archives, then its updates TPPS.PSARC and TPPS1.PSARC to TPPS<n>.PSARC, n from PATCHES; an
entry of a newer one stands for the older one's. So the files the mods have for entries of the archives, and the
lines of the game's text they change, go into one more update: <out>\\files\\TPPS<n+1>.PSARC and PATCHES, which the
game reads before any mod's own files (docs/notes/2026-11-18-mods-archive-and-text.md).

- An entry the game changes through a .PATCH in an update (its WADs, .TS and .AS files) goes in as a .PATCH of one
  step that takes all of its bytes from the patch's own data: the game puts the newest .PATCH over the base, and a
  whole file in the base's place gets the older update's .PATCH put over it (the EU disc then hangs at its load).
  Any other entry goes in whole, as the game's own updates bring the DCB files. A mod's own .PATCH goes in as it is;
  with a <entry>.PATCH.base beside it (modtools.py patch writes one), only when the game's own file, the one the
  .PATCH is put over, is the one the .base names (its size and SHA-1): a patch made for another copy of the game would
  take its ranges from the wrong places. The .base itself never goes in.
- Text: lines in the form `gowa.py text export` writes (<id>.<k><TAB><text>), in .tsv files named for the language
  (en.tsv, en-gb-story.tsv, or text\\fr\\menus.tsv). English, en, is the game's EN and also its EN-GB (the EU disc's
  English) where the mod has no en-gb file of its own. Each line is checked as `text build` checks it, and one that
  fails is left out. Both of the language's patches get the lines (R_LANG_<lang>.WAD.PATCH and its _MP), made from
  the game's newest ones.
- A language the game does not have: a text file named for another code (id.tsv) with a line "# language: <its name>"
  adds it (docs/notes/2026-12-23-added-language.md). Its text is the game's English with the mod's lines in it, whole
  R_LANG_<code>.WAD and _MP files; a line in each LANGS_<title>.TXT puts it on the game's list, with the English voices.
- The first mod in the list wins: an entry or a line a mod above has is left out.

input.txt, UTF-8, a tab between the fields:
    usrdir  <folder>              the game's folder of its updates: PATCHES, TPPS.PSARC, TPPS1.PSARC...
    disc    <folder>              the disc's USRDIR, its archives (for the files a mod's .PATCH.base names)
    updates <n>                   the updates the game reads before this one (PATCHES, or a mod's own PATCHES)
    mod     <id> <archive folder or -> <text folder or ->   in the list's order

<out>\\result.txt, what each mod gave, a tab between the fields:
    update  <n+1, or 0 for none> <entries>
    archive <id> <entries> <of them as a .PATCH> <left out> <the first one left out, or ->
    text    <id> <lang> <lines> <left out> <why the first one was, or ->
    language <id> <code> <number> <name>    a language added, and its number in the game's list (cellSysutil.h's too)
    error   <id or -> <message>
"""
import os
import re
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gametext as gt  # noqa: E402
import modtools  # noqa: E402

# The game's languages as its R_LANG_<lang>.WAD files name them; a file's name is matched with the longest first.
LANGS = ("EN-GB", "ES-LA", "PT-BR", "EN", "FR", "ES", "DE", "IT", "NL", "PT", "RU", "PL", "TR", "EL", "JA", "KO", "ZH")
PATCH_VERSION = 4
# A language a mod adds: the code its file's name starts with, and the line that names it.
CODE = re.compile(r"([A-Za-z]{2,3}(?:-[A-Za-z]{2,4})?)(?=$|[-_. ])")
NAME_LINE = re.compile(r"#\s*language\s*:\s*(\S.*?)\s*$", re.I)
# The numbers it can take in the game's list, which no release uses. The game keeps 11 out of its Speech row, and there
# is no voice to choose; the others show there as one more English.
FREE_NUMBERS = (11, 12, 13, 14, 15)
# The code the game itself has for each. At a first start it takes the news by it, before it reads its list.
OWN_CODES = {11: "ZH", 12: "FI", 13: "SV", 14: "DA", 15: "NO"}
NAME_ENTRY = 15286   # the entry of the game's text with language 0's name; language n's is n further on
# What Windows and other systems leave in folders, which no mod means as a file of the game's.
LITTER = {"desktop.ini", "thumbs.db", ".ds_store"}


def read_input(path):
    cfg = {"usrdir": None, "disc": None, "updates": 0, "mods": []}
    with open(path, encoding="utf-8-sig") as f:
        for ln in f.read().splitlines():
            c = ln.split("\t")
            if c[0] == "usrdir" and len(c) > 1:
                cfg["usrdir"] = c[1]
            elif c[0] == "disc" and len(c) > 1:
                cfg["disc"] = c[1] or None
            elif c[0] == "updates" and len(c) > 1:
                cfg["updates"] = int(c[1])
            elif c[0] == "mod" and len(c) > 3:
                cfg["mods"].append({"id": c[1], "archive": None if c[2] == "-" else c[2],
                                    "text": None if c[3] == "-" else c[3]})
    return cfg


def official_names(usrdir):
    """The entries the game's updates have: TPPS.PSARC and TPPS1.PSARC to TPPS<PATCHES>.PSARC."""
    names = set()
    n = gt.patch_count(usrdir) if os.path.isfile(os.path.join(usrdir, "PATCHES")) else 0
    for k in [""] + [str(i) for i in range(1, n + 1)]:
        p = os.path.join(usrdir, "TPPS%s.PSARC" % k)
        if os.path.isfile(p):
            names.update(gt.psarc_names(p))
    return names


def files_under(folder):
    """(the entry's name as the archives have it, /A/B.WAD in upper case, and the host path) of each file under it."""
    out = []
    for d, _, fs in os.walk(folder):
        for f in fs:
            if f.lower() in LITTER or f.startswith("."):
                continue
            p = os.path.join(d, f)
            out.append(("/" + os.path.relpath(p, folder).replace(os.sep, "/").upper(), p))
    return sorted(out)


def lang_of(name):
    """The language a text file's name, or its folder's, is for; None when it names none."""
    n = name.upper()
    for code in LANGS:
        if n == code or (n.startswith(code) and n[len(code)] in "-_. "):
            return code
    return None


def text_files(folder):
    """{lang: [paths]} of a mod's text folder; a file for a language the game does not have is under its code."""
    out = {}
    for d, _, fs in os.walk(folder):
        for f in sorted(fs):
            if f.lower().endswith(".tsv"):
                lang = lang_of(os.path.splitext(f)[0]) or lang_of(os.path.basename(d))
                if not lang:
                    m = CODE.match(f[:-4]) or (d != folder and CODE.match(os.path.basename(d)))
                    lang = m.group(1).upper() if m else None
                if lang:
                    out.setdefault(lang, []).append(os.path.join(d, f))
    return out


def language_name(paths):
    """The name a "# language:" line in the files gives, or None."""
    for p in paths:
        with open(p, encoding="utf-8-sig", errors="replace") as f:
            for ln in f:
                m = NAME_LINE.match(ln)
                if m:
                    return m.group(1)
    return None


def newest_entries(disc, usrdir, match):
    """{name: bytes} of the entries match(name) takes in the updates' archives and the game's GAME.PSARC, the newest
    of each."""
    got = {}
    arcs = [os.path.join(usrdir, "TPPS%s.PSARC" % (k or "")) for k in range(gt.patch_count(usrdir), -1, -1)]
    arcs += [os.path.join(d, "GAME.PSARC") for d in (disc, usrdir) if d]
    for arc in arcs:
        if os.path.isfile(arc):
            want = {n for n in gt.psarc_names(arc) if n not in got and match(n)}
            if want:
                got.update(gt.psarc_read(arc, want))
    return got


def one_step(data):
    """A .PATCH that takes all of its bytes from its own data: the whole file, whatever the base."""
    return struct.pack(">HHII", PATCH_VERSION, 1, 0x80000000, len(data)) + data


def pack_archive(mods, official, files, results, usrdir=None, disc=None):
    """The archive\\ folders into files; {entry: the mod that gave it}."""
    owner = {}
    bases = {}   # entry -> the game's own file a .PATCH of it is put over (None: the game has none)
    for m in mods:
        if not m["archive"]:
            continue
        got = patched = 0
        left = []
        listed = files_under(m["archive"])
        sidecars = {name[:-5]: path for name, path in listed if name.endswith(".PATCH.BASE")}
        for name, path in listed:
            if name.endswith(".PATCH.BASE"):
                continue
            entry = name if name.endswith(".PATCH") or name + ".PATCH" not in official else name + ".PATCH"
            if entry in owner:
                left.append(name)
                continue
            if name in sidecars:   # a patch for one copy of the game's file: that one only
                with open(sidecars[name], encoding="utf-8-sig", errors="replace") as f:
                    info = modtools.read_base_text(f.read())
                target = name[:-len(".PATCH")]
                if target not in bases:
                    found = modtools.newest_whole(target, disc, usrdir)
                    bases[target] = found[1] if found else None
                why = ("the game has no %s" % target if bases[target] is None
                       else modtools.base_matches(info, bases[target]))
                if why:
                    results.append(["error", m["id"], "%s: %s" % (name.rsplit("/", 1)[-1], why)])
                    continue
            with open(path, "rb") as f:
                data = f.read()
            if entry != name:
                data = one_step(data)
                patched += 1
            files[entry] = data
            owner[entry] = m["id"]
            got += 1
        results.append(["archive", m["id"], got, patched, len(left), left[0] if left else "-"])
    return owner


def put_lines(tables, here, lang, results):
    """The mods' lines for a language into its tables, the first mod's first."""
    given = set()
    for mid, paths, implicit in here:
        tr, errors = gt.read_translation(paths)
        above = sorted(k for k in tr if k in given)
        tr = {k: v for k, v in tr.items() if k not in given}
        bad, first = set(), errors[0] if errors else None
        for t in tables.values():
            for e in gt.apply(t, dict(tr))[1]:
                key = e.split(":", 1)[0]
                if implicit and e.endswith("no such line in the game's text"):
                    tr.pop(key, None)   # a line EN has and EN-GB has not
                    continue
                bad.add(key)
                first = first or e
        given.update(k for k in tr if k not in bad)
        if above and not first:
            first = "%s: a mod above has it" % above[0]
        results.append(["text", mid, lang, len(tr) - len(bad), len(bad) + len(errors) + len(above), first or "-"])


def pack_text(mods, usrdir, owner, files, results, disc=None):
    by_lang = {}
    for m in mods:
        if not m["text"]:
            continue
        tf = text_files(m["text"])
        for lang, paths in sorted(tf.items()):
            by_lang.setdefault(lang, []).append((m["id"], paths, False))
        if "EN" in tf and "EN-GB" not in tf:
            by_lang.setdefault("EN-GB", []).append((m["id"], tf["EN"], True))
    added = {}
    for lang in sorted(by_lang):
        here = by_lang[lang]
        if lang not in LANGS:
            name = language_name([p for _, paths, _ in here for p in paths])
            if name:
                added[lang] = (name, here)
            else:
                for mid, _, _ in here:
                    results.append(["error", mid, 'the game has no %s text; a line "# language: <its name>" in the file '
                                    "adds it" % lang])
            continue
        names = [gt.WAD_DIR + "R_LANG_%s.WAD" % lang, gt.WAD_DIR + "R_LANG_%s_MP.WAD" % lang]
        brought = next((owner.get(n) or owner.get(n + ".PATCH") for n in names
                        if n in owner or n + ".PATCH" in owner), None)
        if brought:   # a mod's archive\ has the language's whole text: its lines are not put over it
            for mid, paths, _ in here:
                tr, _ = gt.read_translation(paths)
                results.append(["text", mid, lang, 0, len(tr), "%s brings the %s text whole" % (brought, lang)])
            continue
        try:
            found, _ = gt.newest_patches(usrdir, lang)
        except gt.TextError:
            for mid, _, implicit in here:
                if not implicit:   # en for EN-GB, where the release has no EN-GB: nothing to say
                    results.append(["error", mid, "the game has no %s text" % lang])
            continue
        tables = {nm: gt.Table(gt.patch_msgs(p)) for nm, (_, p) in found.items()}
        put_lines(tables, here, lang, results)
        for nm, (_, p) in found.items():
            files[nm] = gt.patch_with_msgs(p, tables[nm].raw())
    if added:
        add_languages(added, usrdir, disc, owner, files, results)


def list_language(raw, number, code):
    """A LANGS_<title>.TXT with one more language, after its others and before its options (-bootSelect...). It has no
    voices of its own, so a first start has the subtitles on, by the game's own option for it."""
    lines = raw.rstrip(b"\0").decode("ascii", "replace").splitlines()
    langs = [ln.split() for ln in lines if ln.strip() and not ln.startswith("-")]
    voice = next((c[2] for c in langs if len(c) > 2 and c[1].lower() in ("en-gb", "en")),
                 langs[0][2] if langs and len(langs[0]) > 2 else "ENGLISH")
    at = next((i for i, ln in enumerate(lines) if ln.startswith("-")), len(lines))
    lines.insert(at, "%d %s %s" % (number, code.lower(), voice))
    if "-subtitlesOn" not in lines:
        lines.append("-subtitlesOn")
    return ("\r\n".join(lines) + "\r\n").encode("ascii", "replace")


def add_languages(added, usrdir, disc, owner, files, results):
    """The languages the game does not have, {code: (name, [(mod, paths, _)])}: each one's text and its place in the
    game's list."""
    def fail(why):
        for _, here in added.values():
            for mid, _, _ in here:
                results.append(["error", mid, why])

    lists = newest_entries(disc, usrdir, lambda n: re.fullmatch(re.escape(gt.WAD_DIR) + r"LANGS_\w+\.TXT", n))
    if not lists:
        return fail("the game's list of languages was not found")
    lists.update((n, files[n]) for n in lists if n in files)   # a mod's own
    used = {int(ln.split()[0]) for raw in lists.values() for ln in raw.decode("ascii", "replace").splitlines()
            if ln[:1].isdigit()}
    free = [n for n in FREE_NUMBERS if n not in used]
    title = os.path.basename(os.path.dirname(os.path.abspath(usrdir))).upper()   # game\<title>\USRDIR
    own = lists.get(gt.WAD_DIR + "LANGS_%s.TXT" % title, b"").decode("ascii", "replace")
    codes = {ln.split()[1].upper() for ln in own.splitlines() if ln[:1].isdigit() and len(ln.split()) > 1}
    found = english = None
    for english in ("EN-GB", "EN"):
        try:
            found, _ = gt.newest_patches(usrdir, english)
            break
        except gt.TextError:
            pass
    if not found:
        return fail("the game's English text was not found")
    bases = {}
    for nm in found:
        whole = modtools.newest_whole(nm[:-len(".PATCH")], disc, usrdir)
        if not whole:
            return fail("the game has no %s" % nm.rsplit("/", 1)[1][:-len(".PATCH")])
        bases[nm] = whole[1]
    news = newest_entries(disc, usrdir, lambda n: n == "/MOTD/MOTD_%s.TXT" % english)
    for code in sorted(added):
        name, here = added[code]
        whole = gt.WAD_DIR + "R_LANG_%s.WAD" % code
        if whole in owner:
            for mid, paths, _ in here:
                results.append(["text", mid, code, 0, len(gt.read_translation(paths)[0]),
                                "%s brings the %s text whole" % (owner[whole], code)])
            continue
        if not free:
            for mid, _, _ in here:
                results.append(["error", mid, "no room for one more language: %s" % name])
            continue
        number = free.pop(0)
        tables = {nm: gt.Table(gt.patch_msgs(p)) for nm, (_, p) in found.items()}
        name = "".join(c for c in name if c in tables[min(tables)].chars()).strip() or code
        put_lines(tables, here, code, results)
        made = {}
        for nm, (_, p) in found.items():
            msgs = gt.with_entry(tables[nm].raw(), NAME_ENTRY + number, name)
            entry = nm[:-len(".PATCH")].replace("R_LANG_" + english, "R_LANG_" + code)
            made[entry] = modtools.apply_patch(bases[nm], gt.patch_with_msgs(p, msgs))
        files.update(made)
        for raw in news.values():   # Latest News; without one the game keeps the language's before
            raw = files.setdefault("/MOTD/MOTD_%s.TXT" % code, raw)
            if OWN_CODES[number] not in codes:
                files.setdefault("/MOTD/MOTD_%s.TXT" % OWN_CODES[number], raw)
        for n in lists:
            lists[n] = list_language(lists[n], number, code)
        results.append(["language", here[0][0], code.lower(), number, name])
        files.update(lists)


def pack(cfg, out_dir, log=print):
    results, files = [], {}
    usrdir = cfg["usrdir"]
    official = official_names(usrdir) if usrdir and os.path.isdir(usrdir) else set()
    owner = pack_archive(cfg["mods"], official, files, results, usrdir, cfg.get("disc"))
    pack_text(cfg["mods"], usrdir, owner, files, results, cfg.get("disc"))
    n = cfg["updates"]
    dst = os.path.join(out_dir, "files")
    os.makedirs(dst, exist_ok=True)
    for f in os.listdir(dst):
        os.remove(os.path.join(dst, f))
    if files:
        t0 = time.time()
        arc = os.path.join(dst, "TPPS%d.PSARC" % (n + 1))
        with open(arc, "wb") as f:
            f.write(gt.psarc_pack(files, level=1))
        with open(os.path.join(dst, "PATCHES"), "wb") as f:
            f.write(b"%d" % (n + 1))
        log("TPPS%d.PSARC: %d entries, %.1f MB, in %.1f s" % (n + 1, len(files), os.path.getsize(arc) / 1048576.0,
                                                              time.time() - t0))
    results.insert(0, ["update", n + 1 if files else 0, len(files)])
    return results


def main(argv):
    if len(argv) != 3:
        print(__doc__)
        return 2
    out_dir = argv[2]
    os.makedirs(out_dir, exist_ok=True)
    try:
        results, code = pack(read_input(argv[1]), out_dir), 0
    except (OSError, ValueError, gt.TextError, modtools.ModError) as e:
        results, code = [["update", 0, 0], ["error", "-", str(e)]], 1
    with open(os.path.join(out_dir, "result.txt"), "w", encoding="utf-8", newline="\n") as f:
        for r in results:
            f.write("\t".join(str(x).replace("\t", " ").replace("\n", " ") for x in r) + "\n")
    return code


if __name__ == "__main__":
    sys.exit(main(sys.argv))
