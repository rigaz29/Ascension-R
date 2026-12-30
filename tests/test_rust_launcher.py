#!/usr/bin/env python3
"""The launcher in Rust (launcher/) against the code it stands beside.

  options   launcher/options.json is what port/launcher.cpp and the patch catalog say
  core      its own tests (cargo test)
  settings  ps3recomp's ps3_settings.c and launcher/core do the same to the same settings files, made up here

Without cargo, or without the submodule and a C compiler, those parts are skipped; with CI=1 they fail.
"""
import os
import random
import shutil
import subprocess
import sys
import tempfile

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
    target = os.path.join(ROOT, "build-launcher")
    if subprocess.run([cargo, "build", "-q", "--locked", "-p", "launcher-core", "--example", "settings_twin"], cwd=RUST).returncode:
        print("FAIL settings: the Rust side does not build")
        return 1
    twin = os.path.join(target, "debug", "examples", "settings_twin.exe")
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
    home = os.path.join(os.path.expanduser("~"), ".cargo", "bin", "cargo.exe")
    cargo = shutil.which("cargo") or (home if os.path.isfile(home) else None)
    if not cargo:
        bad += skip("no cargo")
    else:
        bad += subprocess.run([cargo, "test", "-q", "--locked", "-p", "launcher-core"], cwd=RUST).returncode != 0
        bad += settings(cargo)
    print("ok" if not bad else "%d failed" % bad)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
