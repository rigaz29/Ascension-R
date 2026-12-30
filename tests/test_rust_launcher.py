#!/usr/bin/env python3
"""The launcher in Rust (launcher/) against the code it stands beside.

  options   launcher/options.json is what port/launcher.cpp and the patch catalog say
  core      its own tests (cargo test)
  game      the tests of port/game_find.cpp (test_game_find.py) hold for launcher/core, and both say the same
  keys      ps3recomp's cellPad.c has the same names for the keys, and rsx_d3d12_backend.c the header looked for
  settings  ps3recomp's ps3_settings.c and launcher/core do the same to the same settings files, made up here

Without cargo, or without the submodule and a C compiler, those parts are skipped; with CI=1 they fail.
"""
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RUST = os.path.join(ROOT, "launcher")
RUNTIME = os.path.join(ROOT, "ps3recomp")

HARNESS = r'''
#include "ps3emu/ps3_settings.h"
#include <string.h>
int main(void)
{
    static char line[8192];
    FILE* out = fopen("c.out", "wb");
    while (fgets(line, sizeof line, stdin)) {
        char* f[4] = { "", "", "", "" };
        line[strcspn(line, "\r\n")] = 0;
        f[0] = line;
        for (int i = 1; i < 4 && (f[i] = strchr(f[i - 1], '\t')); i++) *f[i]++ = 0;
        if (!strcmp(f[0], "load")) ps3_settings_load(f[1]);
        else if (!strcmp(f[0], "get")) fprintf(out, "%s\n", ps3_settings_str(f[1], f[2], NULL, "(none)"));
        else if (!strcmp(f[0], "set")) ps3_settings_set(f[1], f[2], f[3]);
        else if (!strcmp(f[0], "save")) ps3_settings_save(f[1]);
    }
    return fclose(out);
}
'''


def skip(what):
    print("%s: %s" % ("FAIL" if os.environ.get("CI") else "skipped", what))
    return 1 if os.environ.get("CI") else 0


def made_up(r):
    """A settings file as players leave them: odd spaces, comments, quotes, cases, line ends."""
    sections, keys = ["display", "Graphics", "paths", "x y"], ["mode", "VSync", "elf", "a.b", "k"]
    values = ["on", "", "1.5", "C:\\Games\\GoW [EU]", '"C:\\a;b #1"', '"', '"open', "a;b", "a ;b", "; all of it", "#", "x # y",
              "Jos\u00e9", " two  words ", '"q" ; after', "=", "a=b", "\u7b80"]
    lines = []
    for _ in range(r.randrange(24)):
        k = r.randrange(10)
        if k < 2:
            lines.append(r.choice(["[%s]", " [ %s ] ", "[%s] ; note", "[%s"]) % r.choice(sections))
        elif k < 8:
            lines.append(r.choice(["%s = %s", "%s=%s", "\t%s  =  %s  ", "%s =%s"]) % (r.choice(keys), r.choice(values)))
        else:
            lines.append(r.choice(["", "  ", "; note", "# note", "no equals", "= no key", "\x0b", "]"]))
    end = r.choice(["\n", "\r\n"])
    return (end.join(lines) + r.choice(["", end, end * 3])).encode("utf-8")


def script(r, name):
    sections, keys = ["display", "graphics", "PATHS", "new", "x y"], ["mode", "vsync", "ELF", "a.b", "k", "made"]
    values = ["on", "", "C:\\Users\\Jos\u00e9\\x", "a;b", "a#b", ' "', " lead", "trail ", "\u7b80", 'say "x"', "1"]
    out = ["load\t" + name]
    for _ in range(r.randrange(1, 16)):
        s, k = r.choice(sections), r.choice(keys)
        out.append("set\t%s\t%s\t%s" % (s, k, r.choice(values)) if r.random() < 0.6 else "get\t%s\t%s" % (s, k))
    out += ["get\t%s\t%s" % (s, k) for s in sections for k in keys]
    return out + ["save\t" + name]


def example(cargo, name):
    """An example of launcher/core, built; None when it does not build."""
    if subprocess.run([cargo, "build", "-q", "--locked", "-p", "launcher-core", "--example", name], cwd=RUST).returncode:
        print("FAIL %s does not build" % name)
        return None
    return os.path.join(ROOT, "build-launcher", "debug", "examples", name + ".exe")


def game(cargo):
    twin = example(cargo, "game_twin")
    if not twin:
        return 1
    sys.path.insert(0, os.path.join(ROOT, "tests"))
    import test_game_find
    asked = []

    class Twin(test_game_find.GameFind):
        def run_t(self, *a, **more):
            if a[0] not in ("probe", "locate", "files", "pair", "title", "link", "target"):
                return super().run_t(*a, **more)       # what the launcher in Rust does not do yet
            if a[0] == "pair" and "GOWA_ON_WINE" in more:
                self.skipTest("Windows only")
            cpp, lists = self.exe, ";".join(os.path.join(self.tmp, f) for f in ("test_files.inc", "test_disc_files.inc"))
            want = super().run_t(*a, **more) if a[0] != "link" else None
            try:
                type(self).exe = twin
                got = super().run_t(*a, GAME_TWIN_LISTS=lists, **more)
            finally:
                type(self).exe = cpp
            if want:
                self.assertEqual(got, want, a)
            asked.append(a)
            return got

    done = unittest.TextTestRunner(stream=sys.stdout, verbosity=0).run(unittest.defaultTestLoader.loadTestsFromTestCase(Twin))
    print("game: %d questions, the same answers" % len(asked) if done.wasSuccessful() else "FAIL game")
    return 0 if done.wasSuccessful() else 1


def keys():
    pad, d3d = (os.path.join(RUNTIME, *p.split("/")) for p in ("libs/input/cellPad.c", "libs/video/rsx_d3d12_backend.c"))
    if not os.path.isfile(pad):
        return skip("keys: no ps3recomp")
    codes = dict(RETURN=0x0D, TAB=9, SPACE=0x20, BACK=8, ESCAPE=0x1B, SHIFT=0x10, CONTROL=0x11, LSHIFT=0xA0, RSHIFT=0xA1,
                 LCONTROL=0xA2, RCONTROL=0xA3, PRIOR=0x21, NEXT=0x22, END=0x23, HOME=0x24, LEFT=0x25, UP=0x26, RIGHT=0x27,
                 DOWN=0x28, INSERT=0x2D, DELETE=0x2E, MULTIPLY=0x6A, ADD=0x6B, SUBTRACT=0x6D, DECIMAL=0x6E, DIVIDE=0x6F,
                 LBUTTON=1, RBUTTON=2, MBUTTON=4, XBUTTON1=5, XBUTTON2=6, OEM_1=0xBA, OEM_PLUS=0xBB, OEM_COMMA=0xBC,
                 OEM_MINUS=0xBD, OEM_PERIOD=0xBE, OEM_2=0xBF, OEM_3=0xC0, OEM_4=0xDB, OEM_5=0xDC, OEM_6=0xDD, OEM_7=0xDE)
    codes.update({"F%d" % i: 0x6F + i for i in range(1, 13)}, **{"NUMPAD%d" % i: 0x60 + i for i in range(10)})
    with open(pad, encoding="utf-8") as f:
        table = f.read().split("s_kb_names[] = {", 1)[1].split("};", 1)[0]
    want = {n: codes[v] for n, v in re.findall(r'\{ "(\w+)", VK_(\w+) \}', table)}
    with open(os.path.join(RUST, "core", "src", "keys.rs"), encoding="utf-8") as f:
        got = {n: int(v, 16) for n, v in re.findall(r'\("(\w+)", 0x(\w+)\)', f.read())}
    with open(d3d, encoding="utf-8") as f:
        text = f.read()
    form = re.search(r"#define FP_DYN_FORM (\d+)u", text).group(1), re.search(r"#define FPB_HDR\s+(\d+)u", text).group(1)
    ok = want == got and form == ("2", "32") and "{ 'G', 'W', 'F', 'P', 'B', 'L', 'D', '2' }" in text
    print("keys: %d names, the same" % len(want) if ok else "FAIL keys: %s, header %s" % (set(want.items()) ^ set(got.items()), form))
    return 0 if ok else 1


def settings(cargo):
    source = os.path.join(RUNTIME, "runtime", "settings", "ps3_settings.c")
    env = {}
    if os.path.isfile(source):
        sys.path.insert(0, os.path.join(ROOT, "scripts"))
        import gowa
        env = gowa.toolchain_env()
    cc = shutil.which("clang-cl", path=env.get("PATH")) or shutil.which("cl", path=env.get("PATH"))
    if not cc or not os.path.isfile(source):
        return skip("settings: no C compiler or no ps3recomp")
    twin = example(cargo, "settings_twin")
    if not twin:
        return 1
    with tempfile.TemporaryDirectory() as tmp:
        with open(os.path.join(tmp, "h.c"), "w") as f:
            f.write(HARNESS)
        p = subprocess.run([cc, "/nologo", "/W0", "/I" + os.path.join(RUNTIME, "include"), "h.c", source, "/Fe:h.exe"],
                           cwd=tmp, env=env, capture_output=True, text=True)
        if p.returncode:
            print("FAIL settings: ps3_settings.c does not build\n" + p.stdout + p.stderr)
            return 1
        r = random.Random(16)
        work, names = [], []
        for d in ("c", "rust"):
            os.mkdir(os.path.join(tmp, d))
        for i in range(1000):
            names.append("%d.ini" % i)
            if r.random() < 0.97:                 # else there is no file yet
                data = made_up(r)
                for d in ("c", "rust"):
                    with open(os.path.join(tmp, d, names[-1]), "wb") as f:
                        f.write(data)
            work += script(r, names[-1])
        feed = ("\n".join(work) + "\n").encode("utf-8")
        subprocess.run([os.path.join(tmp, "h.exe")], cwd=os.path.join(tmp, "c"), input=feed, stdout=subprocess.DEVNULL, check=True)
        got = subprocess.run([twin], cwd=os.path.join(tmp, "rust"), input=feed, stdout=subprocess.PIPE, check=True).stdout
        with open(os.path.join(tmp, "c", "c.out"), "rb") as f:
            want = f.read()
        if want != got:
            a, b = want.split(b"\n"), got.split(b"\n")
            n = next(i for i, (x, y) in enumerate(zip(a + [b""], b + [b""])) if x != y)
            print("FAIL settings: read %d: C %r, Rust %r" % (n, a[n], b[n]))
            return 1
        bad = 0
        for n in names:
            with open(os.path.join(tmp, "c", n), "rb") as f, open(os.path.join(tmp, "rust", n), "rb") as g:
                a, b = f.read(), g.read()
            if a != b:
                bad += 1
                if bad == 1:
                    print("FAIL settings: %s\n  C    %r\n  Rust %r" % (n, a, b))
        print("settings: %d files, %d reads, %d differ" % (len(names), want.count(b"\n"), bad))
        return 1 if bad else 0


def main():
    bad = subprocess.run([sys.executable, os.path.join(ROOT, "scripts", "launcher_options.py"), "--check"]).returncode
    bad += keys()
    home = os.path.join(os.path.expanduser("~"), ".cargo", "bin", "cargo.exe")
    cargo = shutil.which("cargo") or (home if os.path.isfile(home) else None)
    if not cargo:
        bad += skip("no cargo")
    else:
        bad += subprocess.run([cargo, "test", "-q", "--locked", "-p", "launcher-core"], cwd=RUST).returncode != 0
        bad += settings(cargo)
        bad += game(cargo)
    print("ok" if not bad else "%d failed" % bad)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
