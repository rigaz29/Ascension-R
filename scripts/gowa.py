#!/usr/bin/env python3
"""gowa.py - one entry point for the God of War: Ascension port pipeline (NPUA80918, and the releases in TITLES).

    python scripts/gowa.py doctor                  check tools, submodule and game files
    python scripts/gowa.py setup --game-dir DIR    link your installed game into vfs/ and gamedata/
    python scripts/gowa.py analyze                 loader, SPU images, HLE coverage -> analysis/
    python scripts/gowa.py lift                    PPU -> C++ -> recompiled/
    python scripts/gowa.py missed                  what the sessions ran without a lift of it
    python scripts/gowa.py build                   configure + build with clang-cl -> build/
    python scripts/gowa.py ffmpeg                  build the small FFmpeg a release carries
    python scripts/gowa.py package prebuilt|kit    build and zip a release -> dist/<version>/<release>/
    python scripts/gowa.py module                  the game's DLL with clang-cl and lld-link alone, as the Kit builds it
    python scripts/gowa.py kit-tree --out DIR      the Kit's folder: Python, clang, lld and what of this tree they run
    python scripts/gowa.py kit-build --out DIR     the Kit's build on a player's PC (the launcher runs it)
    python scripts/gowa.py run                     start the port, log to logs/
    python scripts/gowa.py run --trace             the same, with an ftrace of the session (stutter)
    python scripts/gowa.py text export|build       the game's text for a translator; a translation -> build/mods/

The program that is ported is USRDIR/GOWA.SELF. The title's EBOOT.BIN is a
launcher of a few KB that starts GOWA.SELF; the port starts GOWA.SELF itself.

Every file made from the game (vfs/, gamedata/, analysis/, recompiled/, spu/,
build/, logs/) is git-ignored and must stay on your machine.

Needs Python 3.10+ with ps3recomp/requirements.txt installed (the ps3recomp
tools use 3.10 syntax).
"""
import argparse
import bisect
import datetime
import glob
import hashlib
import json
import os
import platform
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import threading
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bench  # noqa: E402  (scripts/bench.py)
import frames  # noqa: E402  (scripts/frames.py)
import gametext  # noqa: E402  (scripts/gametext.py)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PS3RECOMP = os.path.join(ROOT, "ps3recomp")
TOOLS = os.path.join(PS3RECOMP, "tools")
LOCAL = os.path.join(ROOT, "local.json")
# GOWA_WORK: where what is made from the game goes (analysis/, recompiled/, spu/), and GOWA_ELF: the decrypted
# GOWA.elf. The Kit's setup sets both to the player's data folder; by default they are this tree's.
WORK = os.path.abspath(os.environ.get("GOWA_WORK") or ROOT)
ANALYSIS = os.path.join(WORK, "analysis")
RECOMPILED = os.path.join(WORK, "recompiled")
# GOWA_BUILD_DIR: another build tree (relative to the repo, or absolute), e.g. a --jobcap one
# beside the normal build, so the two need not rebuild everything each time one is switched.
BUILD = os.path.join(ROOT, os.environ.get("GOWA_BUILD_DIR") or "build")
VFS_GAME = os.path.join(ROOT, "vfs", "PS3_GAME")
HDD0 = os.path.join(ROOT, "gamedata", "dev_hdd0")

# The release this port is written against. A different GOWA.SELF lifts to
# different addresses, so every curated function bound, hook and patch would
# be wrong for it.
TITLE_ID = "NPUA80918"
APP_VER = "01.12"
# The releases the port knows (port/game_title.h has the same table): each runs this same GOWA.elf at 1.12 and differs
# in where its files are. "hdd": the whole game in /dev_hdd0/game/<id>; "disc": the disc's PS3_GAME, and the update
# to 1.12 in /dev_hdd0/game/<id>. "enabled": the launcher finds, decrypts and plays it
# (docs/notes/2026-11-17-eu-support-plan.md).
TITLES = {
    "NPUA80918": {"name": "US digital", "kind": "hdd", "enabled": True},
    "BCES01741": {"name": "EU disc", "kind": "disc", "enabled": True},
    "BCUS98232": {"name": "US disc", "kind": "disc", "enabled": True},   # the EU disc's game code (issue #4)
    "BCAS25016": {"name": "Asian disc", "kind": "disc", "enabled": True},   # the same (issue #4)
}


def title_of(folder):
    """The title id PARAM.SFO in a folder names when TITLES has it, else TITLE_ID (game_title_of_folder)."""
    sfo = os.path.join(folder or "", "PARAM.SFO")
    if folder and os.path.isfile(sfo):
        t = parse_sfo(sfo).get("TITLE_ID")
        if t in TITLES:
            return t
    return TITLE_ID
GAME_ELF = "GOWA.elf"
GAME_ELF_SHA256 = "4bf75c897b82d1beb25514cbadaff3d03e1b0c7bf849fa5d289be4f9183462b5"
# The game's files the launcher checks before it decrypts or builds anything (`game-files`: port/game_files.inc for
# NPUA80918, game_files_<id>.inc for a disc, its disc's files and its update's): USRDIR's archives and the lists that
# name them, each by its size and the SHA-256 of its first and last 64 KiB.
GAME_FILES_INC = os.path.join(ROOT, "port", "game_files.inc")
GAME_FILES_ENDS = 64 * 1024


# ---------------------------------------------------------------------------
# helpers
# ---------------------------------------------------------------------------

def say(msg):
    print(msg, flush=True)


LAST_ERROR = []   # what die() said last, for kit-build's report


def die(msg):
    say("error: " + msg)
    LAST_ERROR[:] = [msg]
    sys.exit(1)


def shown(path, start=None):
    """path relative to start (the tree's root), for a message, or as it is when the two are on different drives,
    where os.path.relpath raises. On a player's PC the Kit is beside the exe and GOWA_WORK in the data folder: the Kit
    on E: and the data on C: stopped the Kit's build on its first message (issue #1)."""
    try:
        return os.path.relpath(path, start or ROOT)
    except ValueError:
        return path


class NoProgress:
    """Where the steps say how far they are: nowhere, unless kit-build listens (KitProgress)."""
    listens = False

    def phase(self, name, text):
        pass

    def part(self, done, total, text=None):
        pass

    def tool_line(self, line):
        pass

    def no_training(self):
        pass


PROGRESS = NoProgress()


def same_python(cmd):
    """A command that starts this Python, in UTF-8 mode when this one is. The Kit runs gowa.py with -X utf8, and its tools
    write text files that hold paths (generated_spu\\sources.cmake) which gowa.py reads back as UTF-8: a tool left in
    the locale's code page wrote a player's folder with an accented letter in it as cp1252, and the build stopped there
    (issue #32)."""
    cmd = [str(c) for c in cmd]
    if cmd and cmd[0] == sys.executable and sys.flags.utf8_mode and \
            not any(a == "-X" and b in ("utf8", "utf8=1") for a, b in zip(cmd, cmd[1:])):
        cmd = cmd[:1] + ["-X", "utf8"] + cmd[1:]
    return cmd


def run(cmd, **kw):
    say("> " + " ".join(str(c) for c in cmd))
    cmd = same_python(cmd)
    if not PROGRESS.listens or "stdout" in kw:
        return subprocess.run(cmd, **kw).returncode
    # kit-build reads how far a tool is from what it prints: unbuffered, line by line, into the log as it comes.
    if cmd[0] == sys.executable:
        cmd = cmd[:1] + ["-u"] + cmd[1:]
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace", **kw)
    for line in p.stdout:
        sys.stdout.write(line)
        sys.stdout.flush()   # a build stopped or killed keeps its log to the last line
        PROGRESS.tool_line(line)
    return p.wait()


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def parse_sfo(path):
    d = open(path, "rb").read()
    _, _, key_tab, data_tab, count = struct.unpack("<4sIIII", d[:20])
    out = {}
    for i in range(count):
        ko, fmt, ln, _, do = struct.unpack("<HHIII", d[20 + i * 16:36 + i * 16])
        key = d[key_tab + ko:d.index(b"\0", key_tab + ko)].decode()
        raw = d[data_tab + do:data_tab + do + ln]
        out[key] = (struct.unpack("<I", raw)[0] if fmt == 0x0404
                    else raw.rstrip(b"\0").decode("utf-8", "replace"))
    return out


def ends_sha256(path, size=None):
    """The SHA-256 of a file's first and last 64 KiB, one after the other: the whole file twice when it is smaller.
    game_find.cpp works it out the same way."""
    if size is None:
        size = os.path.getsize(path)
    part = min(size, GAME_FILES_ENDS)
    with open(path, "rb") as f:
        head = f.read(part)
        f.seek(size - part)
        tail = f.read(part)
    if len(head) != part or len(tail) != part:
        raise OSError("%s is shorter than %d bytes" % (path, size))
    return hashlib.sha256(head + tail).hexdigest()


def archive_list(path):
    """The archives ARCHIVES or LOCALIZED_ARCHIVES names: a count on the first line, then a name a line."""
    with open(path, encoding="ascii", errors="replace") as f:
        lines = [line.strip() for line in f.read().splitlines()]
    return [line for line in lines[1:] if line]


def patch_count(path):
    """What PATCHES holds: a count alone. The game then opens TPPS1.PSARC to TPPS<count>.PSARC."""
    with open(path, encoding="ascii", errors="replace") as f:
        first = (f.read().splitlines() or [""])[0].strip()
    return int(first) if first.isdigit() else 0


def game_file_update(rel):
    """Whether a file of the list comes with one of the game's updates, 1.04 to 1.12 (the TPPS archives and PATCHES),
    as game_find.cpp tells. Each update brings its own files; 1.12's is the EBOOT alone."""
    rel = rel.replace("\\", "/").upper()
    return rel.startswith("USRDIR/TPPS") or rel == "USRDIR/PATCHES"


def game_file_names(game, update=None):
    """The files the launcher checks, in the order the game opens them: the archives ARCHIVES names, those
    LOCALIZED_ARCHIVES names, the other archives at USRDIR's top (the update's TPPS ones), then the three lists.
    A disc's update (update): its TPPS archives are taken from there, the rest from the disc (game_file_update)."""
    usr = os.path.join(game, "USRDIR")
    on_disk = sorted(n for n in os.listdir(usr)
                     if n.upper().endswith(".PSARC") and os.path.isfile(os.path.join(usr, n)))
    if update and os.path.normcase(os.path.abspath(update)) != os.path.normcase(os.path.abspath(game)):
        uusr = os.path.join(update, "USRDIR")
        on_disk = sorted([n for n in on_disk if not game_file_update("USRDIR/" + n)] +
                         [n for n in os.listdir(uusr) if game_file_update("USRDIR/" + n) and n.upper().endswith(".PSARC")
                          and os.path.isfile(os.path.join(uusr, n))])
    order = []
    for lst in ("ARCHIVES", "LOCALIZED_ARCHIVES"):
        order += [n for n in archive_list(os.path.join(usr, lst)) if n in on_disk and n not in order]
    order += [n for n in on_disk if n not in order]
    return ["USRDIR/" + n for n in order] + ["USRDIR/ARCHIVES", "USRDIR/LOCALIZED_ARCHIVES", "USRDIR/PATCHES"]


def read_game_files_inc(path=GAME_FILES_INC):
    """port/game_files.inc as (path, size, hash) tuples."""
    rx = re.compile(r'\{\s*"([^"]+)",\s*(\d+)ull,\s*"([0-9a-f]{64})"\s*\}')
    with open(path, encoding="utf-8") as f:
        return [(m.group(1), int(m.group(2)), m.group(3)) for m in rx.finditer(f.read())]


def title_files_inc(title):
    """The list of a title's files the launcher checks: port/game_files.inc for NPUA80918, game_files_<id>.inc else."""
    return GAME_FILES_INC if title == TITLE_ID else os.path.join(ROOT, "port", "game_files_%s.inc" % title.lower())


def game_files_check(game, files=None, update=None):
    """What of the listed files is not in a game's folder, and what is there but not as 1.12 has it: two lists.
    A disc's update (update) holds its TPPS archives and PATCHES (game_file_update)."""
    missing, wrong = [], []
    for rel, size, want in (files if files is not None else read_game_files_inc()):
        p = os.path.join(update if update and game_file_update(rel) else game, *rel.split("/"))
        if not os.path.isfile(p):
            missing.append(rel)
        elif os.path.getsize(p) != size or ends_sha256(p, size) != want:
            wrong.append(rel)
    return missing, wrong


def code_end(elf):
    """End of the last executable section (SHF_EXECINSTR), or None.

    The R-X segment also holds .rodata and the embedded SPU images. Without a
    bound the lifter treats the whole segment as code, and branch-looking words
    in the data become bogus functions. Section flags give the bound even where
    section names are stripped."""
    with open(elf, "rb") as f:
        hdr = f.read(64)
        shoff, = struct.unpack(">Q", hdr[0x28:0x30])
        shentsize, shnum = struct.unpack(">HH", hdr[0x3A:0x3E])
        if not shoff or not shnum:
            return None
        f.seek(shoff)
        table = f.read(shentsize * shnum)
    end = 0
    for i in range(shnum):
        sh = table[i * shentsize:(i + 1) * shentsize]
        flags, addr = struct.unpack(">QQ", sh[8:24])
        size, = struct.unpack(">Q", sh[32:40])
        if flags & 0x4:
            end = max(end, addr + size)
    return end or None


def load_local():
    if os.path.exists(LOCAL):
        return json.load(open(LOCAL))
    return {}


def game_elf():
    return os.environ.get("GOWA_ELF") or os.path.join(VFS_GAME, "USRDIR", GAME_ELF)


def need_elf():
    elf = game_elf()
    if not os.path.exists(elf):
        die("%s not found. Run `setup --game-dir ...` first, and decrypt "
            "USRDIR/GOWA.SELF to GOWA.elf with RPCS3 (Utilities > Decrypt PS3 "
            "Binaries)." % shown(elf))
    return elf


def link_dir(link, target):
    """Directory junction on Windows (no admin needed), symlink elsewhere."""
    if os.path.lexists(link):
        if os.path.realpath(link) == os.path.realpath(target):
            return
        die("%s already exists and points somewhere else; remove it first" % link)
    os.makedirs(os.path.dirname(link), exist_ok=True)
    if os.name == "nt":
        rc = subprocess.run(["cmd", "/c", "mklink", "/J", link, target],
                            capture_output=True, text=True)
        if rc.returncode:
            die("mklink /J failed: " + (rc.stderr or rc.stdout).strip())
    else:
        os.symlink(target, link, target_is_directory=True)
    say("linked %s -> %s" % (os.path.relpath(link, ROOT), target))


DXC_DLLS = ("dxcompiler.dll", "dxil.dll")
VC_DLLS = ("msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll")
FSR_DLLS = ("amd_fidelityfx_loader_dx12.dll", "amd_fidelityfx_framegeneration_dx12.dll",
            "amd_fidelityfx_upscaler_dx12.dll")
# NVIDIA Streamline, for NVIDIA Reflex and DLSS frame generation (graphics.reflex, graphics.frame_generation = dlss,
# ps3recomp's libs/video/rsx_sl.cpp): the NVIDIA-signed DLLs of NVIDIA-RTX/Streamline's streamline-sdk-<version>.zip,
# bin/x64, unpacked under ../streamline-sdk/v<version> (or local.json's "streamline_dir", the folder with the DLLs),
# each checked by its SHA-256. MIT License, with the notices of the code in them (ps3recomp's
# third_party/streamline/3rd-party-licenses.md). DLSS-G's model, nvngx_dlssg.dll, is not among them: the launcher
# fetches it (port/dlss_get.cpp).
STREAMLINE_VERSION = "2.14.16"
STREAMLINE_ZIP_SHA256 = "32041e51db0cab709a271b72a352281b690c2abbd669a827809401a5dd23956b"
STREAMLINE_DLLS = {
    "sl.interposer.dll": "b1d7395aebd7b9722841d64dcf7433680020b6a8e421f851c16d5ba0c2182edf",
    "sl.common.dll": "38eea3b4209afc455636ea372b5933d65fcc13becec6c84d101dcfc4d8648f75",
    "sl.reflex.dll": "443577e869352436ff7ec8f4d9c90418d3e95368436ce219261e0f4f07a38122",
    "sl.pcl.dll": "5698c38e722318681f215c9fe68e45b9bedd51378acc699d8eee26e961e57770",
    "sl.dlss_g.dll": "3ed9538df724993bea8a050195a6a78b9c8c8a566d5b05ade477aab3c390e90f",
}
# SDL3, for the controllers XInput does not read (cellPad): libsdl-org/SDL's SDL3-devel-<version>-VC.zip, unpacked
# (local.json's "sdl3_dir", or ../sdl3/<version>/SDL3-<version>). The build takes its headers only; SDL3.dll goes
# beside the exe, which loads it at run time.
SDL3_VERSION = "3.4.22"
SDL3_ZIP_SHA256 = "8e2abf2c6a0d91593b1cc9af6da5368f916da7fc8defae1bb1921247ba30954b"   # SDL3-devel-3.4.22-VC.zip

# A release carries FFmpeg with only the two decoders the runtime asks for (libs/codec/vdec_ffmpeg.c) and no other library.
FFMPEG_VERSION = "8.1.3"
FFMPEG_TARBALL = "ffmpeg-%s.tar.xz" % FFMPEG_VERSION
FFMPEG_URL = "https://ffmpeg.org/releases/" + FFMPEG_TARBALL
FFMPEG_SHA256 = "7138d28c96d9d3e3af4ee3d8cad72741f8ffb40da90c1112235dea3ecd3178a3"
FFMPEG_DLLS = (("libavcodec", "avcodec-62.dll"), ("libavutil", "avutil-60.dll"))
FFMPEG_CONFIGURE = ("--arch=x86_64", "--target-os=mingw32", "--prefix=/ffmpeg", "--cc=gcc",
                    "--disable-everything", "--disable-autodetect", "--disable-programs", "--disable-doc", "--disable-debug",
                    "--disable-network", "--disable-static", "--enable-shared", "--disable-avdevice", "--disable-avformat",
                    "--disable-avfilter", "--disable-swresample", "--disable-swscale",
                    "--enable-decoder=h264", "--enable-decoder=mpeg2video", "--extra-ldflags=-static")
FFMPEG_HOME = os.path.join(os.path.dirname(ROOT), "ffmpeg-release")

DIST = os.path.join(ROOT, "dist")
# The two ways to make a release, both from this tree (`package prebuilt`, `package kit`):
#   Prebuilt  the exe as `build` makes it, with the game's code translated into it. The player unpacks it and plays.
#   Kit       the program without that code, and the tools that build it once on the player's PC from their own copy.
RELEASES = {
    "prebuilt": {"name": "Prebuilt", "license":
                 "The code written for this port is under the MIT License: Ascension-R.txt in this folder. Ascension-R.exe also holds\n"
                 "code translated from the game: that license does not cover it, and it remains its owners'. The other parts of this\n"
                 "download keep their own licenses."},
    "kit": {"name": "Kit", "license":
            "The code written for this port is under the MIT License: Ascension-R.txt in this folder. No code in this download was\n"
            "translated from the game by a tool. The launcher builds that part on your PC from your copy of the game: that license\n"
            "does not cover what it builds, which remains its owners' and stays on your PC. The other parts of this download keep\n"
            "their own licenses."},
}
# What the Kit's README.txt and THIRD-PARTY.txt say besides the Prebuilt's. Each key is a line of the template, which
# the Prebuilt leaves out; @KIT_PYTHON@ and @KIT_LLVM@ are the versions in the Kit's folder.
KIT_TEXT = {
    "@KIT_CPU@\n":
        "  CPUs with AVX alone (Intel's 2nd and 3rd generation Core, AMD FX) are experimental: the launcher builds the\n"
        "  game's code for them by itself. Expect about 30 frames a second at best.\n",
    "@KIT_NEEDS@\n":
        "- About 1.5 GB of free disk space and ten minutes or more, once (3 GB and about 25 minutes with Optimise for\n"
        "  this PC): see THE GAME'S CODE.\n",
    "@KIT@\n":
        "THE GAME'S CODE\n"
        "\n"
        "This Kit holds no code of the game. The launcher builds it on your PC from your copy, once, after the decrypting:\n"
        "ten minutes or more, with how far it is and the time left on the Play tab. Stop ends it, and Build goes on where it\n"
        "stopped. It runs at a low priority and needs about 1.5 GB of free disk space while it works. What it leaves is\n"
        "game-code\\ascension_game.dll, about 80 MB, beside your settings (see WHERE YOUR FILES GO). It is made from your\n"
        "copy of the game: keep it to yourself.\n"
        "\n"
        "With Optimise for this PC (System tab, off at first) the build makes a training copy first, which plays the\n"
        "game's opening by itself for about seven minutes in a window of its own, muted, on a profile of its own that\n"
        "leaves your saves alone: leave that window open. The build then uses what it counted, and the game runs 2-3%\n"
        "faster on the test laptop (Sparta's fight). It needs about 3 GB of free disk space and adds about 15 minutes\n"
        "to each build. If anything goes wrong there, the build goes on without it; game-code\\ascension_game.ini says\n"
        "which way it went. Turned on after a build, Play builds the game's code again with it.\n"
        "\n"
        "The kit folder beside Ascension-R.exe holds what builds it: Python @KIT_PYTHON@, clang and lld @KIT_LLVM@, and the\n"
        "scripts and sources of this port and of ps3recomp. Keep it there.\n"
        "\n"
        "modtools.bat, beside Ascension-R.exe, runs the port's mod tools with that Python: in a command prompt in this\n"
        "folder, modtools extract textures-all writes every texture of your game into textures-all, for a pack of your\n"
        "own, and modtools hd makes your game's textures twice as big on your graphics card, a mod for you alone: it says\n"
        "first what it has to download for that (docs/MODDING.md in the port's repository says what each tool does).\n"
        "\n"
        "community-node.bat, there too, runs a node that helps other players of the multiplayer meet, for a PC that the\n"
        "internet reaches at UDP port 36102 (docs/COMMUNITY_NODE.md in the port's repository). Playing does not need it.\n"
        "\n"
        "\n",
    "@KIT_UPDATE@\n":
        "The launcher then builds the game's code again, once, for the new version. A Kit unpacked over an older one\n"
        "builds from its own files only (kit\\kit-files.txt), whatever the older one left there.\n",
    "@KIT_THIRD@\n":
        "\n"
        "\n"
        "IN THE KIT FOLDER\n"
        "\n"
        "kit\\python\n"
        "    Python @KIT_PYTHON@, python.org's embeddable package, under the PSF License Agreement; the libraries of its\n"
        "    Windows build are under their own licenses, in the same file: Python.txt.\n"
        "\n"
        "kit\\llvm\n"
        "    clang-cl.exe, lld-link.exe, llvm-profdata.exe, clang's headers and compiler-rt's profile runtime of LLVM\n"
        "    @KIT_LLVM@, under the Apache License 2.0 with LLVM Exceptions: LLVM.txt, LLVM-clang.txt, LLVM-lld.txt,\n"
        "    LLVM-compiler-rt.txt.\n"
        "\n"
        "kit\\scripts, kit\\port, kit\\native\n"
        "    This port's scripts and sources that build the game's code: Ascension-R.txt.\n"
        "\n"
        "kit\\ps3recomp\n"
        "    ps3recomp's lifters and headers: ps3recomp.txt.\n",
}
# The Kit's exe is built here, with PORT_GAME_MODULE: the game's code out of it.
KIT_BUILD_DIR = "build-kit"
# What a release is built with: `build` keeps a bench's -D in its cache.
RELEASE_CMAKE = {"CMAKE_BUILD_TYPE": "Release", "PS3RECOMP_NO_DECRYPT": "ON", "PS3RECOMP_FFMPEG_RUNTIME": "ON",
                 "PORT_SPU_JOBCAP": "OFF", "PORT_SPU_LINES": "OFF", "PORT_SPU_LS_DIAG": "OFF", "PORT_SPU_FLOAT_APPROX": "OFF",
                 "PORT_PPU_PGO": "", "PORT_SPU_PGO": "", "PORT_AVX2": "ON"}
# In this PC's System32 perhaps, but not on every PC.
NOT_SYSTEM = re.compile(r"(msvcp|vcruntime|vcomp|concrt|mfc|libgcc|libstdc|libwinpthread|d3dx|dxcompiler|dxil|avcodec|avutil)", re.I)


def find_ffmpeg():
    """A shared FFmpeg build (headers + DLLs) for the runtime's video and audio
    decoding: local.json's "ffmpeg_dir", or the one folder under ../ffmpeg.
    The runtime loads the DLLs at run time, so the headers only have to match
    the DLLs found on PATH then. Returns the build's root, or None."""
    cands = [load_local().get("ffmpeg_dir")]
    base = os.path.join(os.path.dirname(ROOT), "ffmpeg")
    if os.path.isdir(base):
        cands += [os.path.join(base, d) for d in sorted(os.listdir(base))]
    for c in cands:
        if c and os.path.isfile(os.path.join(c, "include", "libavcodec", "avcodec.h")):
            return c
    return None


def find_dxc():
    """The folder with dxcompiler.dll and dxil.dll, for guest shaders: local.json's
    "dxc_dir", or the newest Windows SDK that has them. Returns it, or None."""
    cands = [load_local().get("dxc_dir")]
    kits = os.path.join(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"), "Windows Kits", "10", "bin")
    if os.path.isdir(kits):
        cands += [os.path.join(kits, d, "x64") for d in sorted(os.listdir(kits), reverse=True)]
    for c in cands:
        if c and all(os.path.isfile(os.path.join(c, f)) for f in DXC_DLLS):
            return c
    return None


def find_sdl3():
    """SDL3's unpacked development package (headers, lib/x64/SDL3.dll, LICENSE.txt), or None."""
    d = load_local().get("sdl3_dir") or os.path.join(os.path.dirname(ROOT), "sdl3", SDL3_VERSION, "SDL3-" + SDL3_VERSION)
    need = (os.path.join("include", "SDL3", "SDL_gamepad.h"), os.path.join("lib", "x64", "SDL3.dll"), "LICENSE.txt")
    return d if all(os.path.isfile(os.path.join(d, n)) for n in need) else None


def find_fsr():
    """The folder with the FSR API's DLLs: local.json's "fsr_dir", or signedbin in an SDK
    unpacked under ../fsr-sdk. Returns it, or None."""
    cands = [load_local().get("fsr_dir")]
    base = os.path.join(os.path.dirname(ROOT), "fsr-sdk")
    if os.path.isdir(base):
        cands += [os.path.join(base, d, "Kits", "FidelityFX", "signedbin") for d in sorted(os.listdir(base), reverse=True)]
    for c in cands:
        if c and all(os.path.isfile(os.path.join(c, f)) for f in FSR_DLLS):
            return c
    return None


def find_streamline():
    """The folder with Streamline's signed DLLs, each the one STREAMLINE_DLLS names by its SHA-256, or None."""
    for c in (load_local().get("streamline_dir"),
              os.path.join(os.path.dirname(ROOT), "streamline-sdk", "v" + STREAMLINE_VERSION, "bin", "x64")):
        if c and all(os.path.isfile(os.path.join(c, f)) and sha256(os.path.join(c, f)) == h
                     for f, h in STREAMLINE_DLLS.items()):
            return c
    return None


def toolchain_env():
    """MSVC environment (vcvars) plus a clang-cl that may live outside it.

    Besides the copy Visual Studio installs, a portable LLVM is picked up from
    local.json's "llvm_bin", $GOWA_LLVM_BIN, or ../llvm/bin next to the repo,
    so no admin install is needed."""
    sys.path.insert(0, TOOLS)
    from msvc_env import environ
    # One name each, as Windows has them: started from PowerShell, cmd spells PATH "Path", and environ() then holds
    # both, the parent's and vcvars'. The later one is vcvars'.
    env = {}
    for k, v in environ().items():
        env[k.upper()] = v
    for cand in (load_local().get("llvm_bin"), os.environ.get("GOWA_LLVM_BIN"),
                 os.path.join(os.path.dirname(ROOT), "llvm", "bin")):
        if cand and os.path.isfile(os.path.join(cand, "clang-cl.exe" if os.name == "nt" else "clang")):
            env["PATH"] = cand + os.pathsep + env.get("PATH", "")
            break
    return env


# ---------------------------------------------------------------------------
# commands
# ---------------------------------------------------------------------------

def cmd_doctor(args):
    ok = True

    def check(label, good, detail=""):
        nonlocal ok
        ok &= bool(good)
        say("  [%s] %-22s %s" % ("ok" if good else "!!", label, detail))

    say("tools")
    check("python >= 3.10", sys.version_info >= (3, 10), sys.version.split()[0])
    try:
        import capstone  # noqa: F401
        check("ps3recomp requirements", True, "capstone " + capstone.__version__)
    except ImportError:
        check("ps3recomp requirements", False,
              "pip install -r ps3recomp/requirements.txt")
    for exe in ("git", "cmake", "ninja"):
        path = shutil.which(exe)
        check(exe, path, path or "not on PATH")
    env = toolchain_env()
    clang = shutil.which("clang-cl", path=env.get("PATH")) if os.name == "nt" else shutil.which("clang")
    check("clang-cl" if os.name == "nt" else "clang", clang,
          clang or "install 'C++ Clang Compiler for Windows' in the VS Installer, "
                   "or extract a portable LLVM to ../llvm (see PLAN.md)")
    if os.name == "nt":
        check("MSVC environment", env.get("INCLUDE"), "vcvars64.bat found"
              if env.get("INCLUDE") else "install VS Build Tools with C++ workload")

    say("repository")
    check("ps3recomp submodule", os.path.exists(os.path.join(TOOLS, "ppu_lifter.py")),
          "git submodule update --init" if not os.path.exists(TOOLS) else
          subprocess.run(["git", "-C", PS3RECOMP, "rev-parse", "--abbrev-ref", "HEAD"],
                         capture_output=True, text=True).stdout.strip())
    if os.name == "nt":
        dxc = find_dxc()
        say("  [%s] %-22s %s" % ("ok" if dxc else "--", "DXC", dxc or
                                 "no Windows SDK with dxcompiler.dll: shaders stay on D3DCompile, ~2.4x slower"))
        fsr = find_fsr()
        say("  [%s] %-22s %s" % ("ok" if fsr else "--", "FSR SDK", fsr or "none in ../fsr-sdk: no FSR 3"))

    say("game")
    sfo = os.path.join(VFS_GAME, "PARAM.SFO")
    if os.path.exists(sfo):
        s = parse_sfo(sfo)
        check("title", s.get("TITLE_ID") in TITLES, "%s %s" % (s.get("TITLE_ID"), s.get("TITLE")))
        # A disc: its version is its update's, in gamedata's dev_hdd0\game\<id>, which also holds its TPPS archives.
        title = s.get("TITLE_ID")
        upd = os.path.join(HDD0, "game", title) if TITLES.get(title, {}).get("kind") == "disc" else None
        ver = s.get("APP_VER")
        if upd:
            ver = (parse_sfo(os.path.join(upd, "PARAM.SFO")) if os.path.isfile(os.path.join(upd, "PARAM.SFO"))
                   else {}).get("APP_VER")
        check("version", ver == APP_VER, "APP_VER %s (port targets %s)%s" % (ver, APP_VER, ", its update's" if upd else ""))
        if ver == APP_VER:
            inc = title_files_inc(title)
            files = read_game_files_inc(inc) if os.path.isfile(inc) else []
            missing, wrong = game_files_check(VFS_GAME, files, upd)
            fix = ("install the updates 1.04 to 1.12 in RPCS3, in that order"
                   if all(map(game_file_update, missing + wrong)) else
                   "copy all of the disc again" if upd else "install the game again")
            check("game files", not missing and not wrong,
                  "all %d as %s has them" % (len(files), APP_VER) if not missing and not wrong else
                  "%d not there, %d not as %s has them, %s first: %s" % (len(missing), len(wrong), APP_VER,
                                                                         (missing + wrong)[0], fix))
    else:
        check("vfs/PS3_GAME", False, "run `setup --game-dir ...`")
    elf = game_elf()
    if os.path.exists(elf):
        h = sha256(elf)
        check(GAME_ELF, h == GAME_ELF_SHA256,
              "sha256 matches" if h == GAME_ELF_SHA256 else "sha256 %s differs" % h[:16])
    else:
        check(GAME_ELF, False, "decrypt USRDIR/GOWA.SELF with RPCS3")

    say("machine")
    say("  %s, %d logical CPUs" % (platform.processor() or platform.machine(), os.cpu_count()))
    free = shutil.disk_usage(ROOT).free / 2**30
    check("free disk", free > 20, "%.0f GB free on the repo drive (lift + build want ~20 GB)" % free)
    say("\n" + ("all good" if ok else "fix the [!!] lines above"))
    return 0 if ok else 1


def cmd_game_files(args):
    """A title's list of the files the launcher checks (title_files_inc), from a whole copy at 1.12: a digital release's
    folder, or a disc's PS3_GAME with --update-dir its update's folder. Names, sizes and hashes only; a disc's TPPS
    archives and PATCHES are its update's, the rest the disc's (game_file_update)."""
    game = os.path.abspath(args.game_dir or VFS_GAME)
    sfo = os.path.join(game, "PARAM.SFO")
    if not os.path.isfile(sfo):
        die("no PARAM.SFO in %s" % game)
    s = parse_sfo(sfo)
    title = s.get("TITLE_ID")
    kind = TITLES.get(title, {}).get("kind")
    if kind == "disc":
        upd = os.path.abspath(args.update_dir or os.path.join(HDD0, "game", title))
        us = parse_sfo(os.path.join(upd, "PARAM.SFO")) if os.path.isfile(os.path.join(upd, "PARAM.SFO")) else {}
        if us.get("TITLE_ID") != title or us.get("CATEGORY") != "GD" or us.get("APP_VER") != APP_VER:
            die("%s is not the update to %s of %s: pass it as --update-dir" % (upd, APP_VER, title))
    elif kind == "hdd":
        upd = game
        if s.get("APP_VER") != APP_VER:
            die("%s is %s %s; the list is made from %s" % (game, title, s.get("APP_VER"), APP_VER))
    else:
        die("%s is %s, not one of %s" % (game, title, ", ".join(TITLES)))
    usr, uusr = os.path.join(game, "USRDIR"), os.path.join(upd, "USRDIR")
    if not os.path.isfile(os.path.join(uusr, "PATCHES")):
        die("no PATCHES in %s: the list is made from a whole copy, with update %s" % (uusr, APP_VER))
    named = {lst: (usr, archive_list(os.path.join(usr, lst))) for lst in ("ARCHIVES", "LOCALIZED_ARCHIVES")}
    named["PATCHES"] = (uusr, ["TPPS%d.PSARC" % i for i in range(1, patch_count(os.path.join(uusr, "PATCHES")) + 1)])
    for lst, (where, names) in named.items():
        gone = [n for n in names if not os.path.isfile(os.path.join(where, n))]
        if gone:
            die("%s names %s, which %s not in %s: the list is made from a whole copy"
                % (lst, ", ".join(gone), "is" if len(gone) == 1 else "are", where))
    rows, total = [], 0
    for rel in game_file_names(game, upd):
        p = os.path.join(upd if game_file_update(rel) else game, *rel.split("/"))
        size = os.path.getsize(p)
        rows.append('{ "%s", %dull, "%s" },' % (rel, size, ends_sha256(p, size)))
        total += size
    what = ("USRDIR's archives and the three lists that name them" if kind == "hdd" else
            "the disc's archives and the two lists that name them, and its update's TPPS archives and PATCHES")
    text = ("/* %s %s: %s, in the order the game opens them, each\n"
            " * with its size and the SHA-256 of its first and last 64 KiB (game_find.cpp). Made by `gowa.py game-files`\n"
            " * from a whole copy; names, sizes and hashes only. */\n" % (title, APP_VER, what)) + "\n".join(rows) + "\n"
    out = args.out or title_files_inc(title)
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    say("%s: %d files, %.1f GB" % (os.path.relpath(out, ROOT), len(rows), total / 1e9))
    return 0


def cmd_setup(args):
    game = os.path.abspath(args.game_dir or load_local().get("game_dir", ""))
    if not os.path.isfile(os.path.join(game, "PARAM.SFO")):
        die("no PARAM.SFO in %r; pass the installed game folder, e.g. "
            "<RPCS3>/dev_hdd0/game/%s" % (game, TITLE_ID))
    s = parse_sfo(os.path.join(game, "PARAM.SFO"))
    title = s.get("TITLE_ID")
    if title not in TITLES:
        die("that folder is %s, not one of %s" % (title, ", ".join(TITLES)))
    if TITLES[title]["kind"] != "hdd":
        die("%s is a disc (%s): setup links a digital release's folder; a disc and its update are phase 3 of "
            "docs/notes/2026-11-17-eu-support-plan.md" % (title, TITLES[title]["name"]))
    local = load_local()
    local["game_dir"] = game
    json.dump(local, open(LOCAL, "w"), indent=1)
    link_dir(VFS_GAME, game)
    link_dir(os.path.join(HDD0, "game", title), game)
    os.makedirs(os.path.join(HDD0, "home", "00000001", "savedata"), exist_ok=True)
    if not os.path.exists(game_elf()):
        say("note: USRDIR/GOWA.elf is missing; decrypt GOWA.SELF with RPCS3 next")
    say("setup done: saves go to gamedata/, the game folder is only read")
    return 0


def cmd_analyze(args):
    elf = need_elf()
    PROGRESS.phase("analyze", "Reading the game's code")
    py = sys.executable
    os.makedirs(ANALYSIS, exist_ok=True)
    if run([py, os.path.join(TOOLS, "ppu_loader.py"), elf, "-o", ANALYSIS]):
        die("ppu_loader failed")
    spu = os.path.join(ANALYSIS, "spu")
    shutil.rmtree(spu, ignore_errors=True)
    if run([py, os.path.join(TOOLS, "extract_spu_images.py"), elf, "--output", spu]):
        die("extract_spu_images failed")
    if WORK != ROOT:   # the Kit's setup: the coverage report is for developers
        return 0
    with open(os.path.join(ANALYSIS, "hle_coverage.txt"), "w") as out:
        rc = run([py, os.path.join(ROOT, "tools", "hle_coverage.py")],
                 stdout=out, stderr=subprocess.STDOUT)
    say(open(os.path.join(ANALYSIS, "hle_coverage.txt")).read())
    return rc


# The Wws_Job SPURS workload's policy module: a raw SPU image (no ELF header)
# in the game ELF's read-only data, which the title hands to
# cellSpursAddWorkloadWithAttribute for each of its job workloads (collision,
# rendering, mesh processing and more; 13 at boot). The runtime finds a
# workload's lifted PM by an FNV-1a-64 of exactly these bytes, so it is
# registered under that fingerprint rather than the wrapped ELF's. A newer
# build than the God of War HD one (12288 bytes there 11520).
WWS_PM_VADDR = 0x7A7B00
WWS_PM_SIZE = 12288
WWS_PM_FNV = 0xC8D774963A96DCF2
WWS_PM_BASE = 0xA00          # policy modules load and enter at LS 0xA00
WWS_PM_IMAGE_ID = 0x57575350
WWS_PM_DIR = os.path.join(WORK, "spu", "wwspm")
# spu_lifter.py --float-spec for every SPU image: a function with no store, channel op, call
# or internal branch and at least this many single-precision float ops gets a speculative body
# (registers in locals, native float ops checked once at each exit, the exact body as the
# fallback). General6's hot leaf (jobmod a67e549fa0ab, 0x4F00, ~1,200 calls a job) is one: its
# jobs -12% on the replay, -10% in the game. Needs SPU_FLOAT_RZ_ONLY, which the port builds with.
SPU_FLOAT_SPEC = 4
# Entries the function finder doesn't reach: indirect branch targets that
# missed the lifted set in the first boots. 0xA2C is the interrupt vector.
WWS_PM_EXTRA_FUNCS = [0xA2C, 0x2D98, 0x3368]


def fnv1a64(data):
    h = 1469598103934665603
    for b in data:
        h = ((h ^ b) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def lift_wws_pm(elf):
    pm = open(elf, "rb").read()[WWS_PM_VADDR - 0x10000:WWS_PM_VADDR - 0x10000 + WWS_PM_SIZE]
    fp = fnv1a64(pm)
    if fp != WWS_PM_FNV:
        die("the Wws_Job policy module at 0x%X doesn't match (fnv 0x%016X)" % (WWS_PM_VADDR, fp))
    raw = os.path.join(ANALYSIS, "spu", "wwsjob_pm.bin")
    wrapped = os.path.join(ANALYSIS, "spu", "wwsjob_pm.elf")
    os.makedirs(os.path.dirname(raw), exist_ok=True)
    open(raw, "wb").write(pm)
    if run([sys.executable, os.path.join(TOOLS, "wrap_spu_elf.py"), raw, "--out", wrapped,
            "--base", "0x%X" % WWS_PM_BASE, "--entry", "0x%X" % WWS_PM_BASE]):
        die("wrap_spu_elf failed")
    shutil.rmtree(WWS_PM_DIR, ignore_errors=True)
    os.makedirs(WWS_PM_DIR)
    if run([sys.executable, os.path.join(TOOLS, "spu_lifter.py"), wrapped,
            "--auto-functions", wrapped, "--symbol-prefix", "wwspm_", "-o", WWS_PM_DIR,
            *(["--merge-chunks"] if os.environ.get("GOWA_PM_MERGE", "1") != "0" else []),
            "--extra-funcs", ",".join("0x%X" % a for a in WWS_PM_EXTRA_FUNCS),
            "--float-spec", str(SPU_FLOAT_SPEC)]):
        die("spu_lifter failed on the Wws_Job policy module")
    sys.path.insert(0, TOOLS)
    from build_spu_workloads import debase_includes
    for f in ("spu_recomp.h", "spu_recomp.c"):
        debase_includes(os.path.join(WWS_PM_DIR, f))
    native_hooks(os.path.dirname(WWS_PM_DIR), only="wwspm")
    entry = "wwspm_spu_func_%08X" % WWS_PM_BASE
    jobs = wws_job_modules(elf)
    regions = "".join("    spu_overlay_register_region(0x%08XU, 0x%X, %d);  /* %s */\n"
                      % (j["ea"], j["span"], j["image_id"], j["name"]) for j in jobs)
    with open(os.path.join(WWS_PM_DIR, "wwspm_register.c"), "w", newline="\n") as f:
        f.write("/* Generated by scripts/gowa.py lift. Registers the lifted Wws_Job policy\n"
                " * module under the fingerprint of its raw bytes, which is what\n"
                " * cellSpursAddWorkload looks it up by.\n"
                " *\n"
                " * The module streams job code into LS 0x%X with plain GETs from the\n"
                " * game ELF's copy of each job module's code segment. Those modules are lifted\n"
                " * by the runtime's SPU pipeline under their own image ids; registering\n"
                " * each segment as a code region makes whichever one is resident dispatch\n"
                " * to its lifted code instead of the SPU interpreter. */\n"
                "#include \"spu_workload.h\"\n\n"
                "extern void spu_begin_image(int image_id);\n"
                "extern void spu_overlay_register_region(uint32_t content_ea, uint32_t span, int image_id);\n"
                "extern void %s(spu_context*);\n"
                "extern void wwspm_spu_recomp_register(void);\n\n"
                "__attribute__((constructor)) static void gowa_register_wws_pm(void)\n"
                "{\n"
                "    spu_begin_image(%d);\n"
                "    wwspm_spu_recomp_register();\n"
                "    spu_workload_register_img(0x%016XULL, %s, %d, \"wwsjob_pm\");\n"
                "    spu_begin_image(0);\n"
                "%s"
                "}\n" % (WWS_JOB_CODE_LS, entry, WWS_PM_IMAGE_ID, WWS_PM_FNV, entry,
                         WWS_PM_IMAGE_ID, regions))
    say("Wws_Job policy module lifted to %s (%d job modules registered as code regions)"
        % (shown(WWS_PM_DIR), len(jobs)))


# Where the Wws_Job policy module streams job code. Job modules embedded in the
# game ELF are linked there (none in this title's four embedded SPU ELFs, which
# are linked at 0x3000, so the list below may well be empty).
WWS_JOB_CODE_LS = 0x4000


def wws_job_modules(elf):
    """The embedded SPU ELFs linked at the Wws_Job code buffer, with the guest
    address of their code segment and the image id the runtime's SPU pipeline
    lifts them under (same derivation as tools/spu_program_pipeline.py)."""
    sys.path.insert(0, TOOLS)
    from spu_elf import scan_spu_candidates
    buf = open(elf, "rb").read()
    phoff, = struct.unpack_from(">Q", buf, 0x20)
    phentsize, phnum = struct.unpack_from(">HH", buf, 0x36)
    loads = []
    for i in range(phnum):
        p_type, _, p_off, p_vaddr, _, p_filesz, _, _ = struct.unpack_from(">IIQQQQQQ", buf, phoff + i * phentsize)
        if p_type == 1:
            loads.append((p_off, p_vaddr, p_filesz))

    def ea_of(off):
        for p_off, p_vaddr, p_filesz in loads:
            if p_off <= off < p_off + p_filesz:
                return p_vaddr + off - p_off
        return None

    jobs = []
    for off, info, err in scan_spu_candidates(buf):
        if err or len(info["executable"]) != 1:
            continue
        seg = info["executable"][0]
        if seg["addr"] != WWS_JOB_CODE_LS:
            continue
        # Span the code sections only: the job DMAs its own data into the
        # tail of the segment, and a GET there from another address would
        # mark the code as overwritten.
        code_end = max(s["addr"] + s["size"] for s in info["sections"] if s["flags"] & 4)
        digest = hashlib.sha256(buf[off:off + info["size"]]).hexdigest()
        ea = ea_of(off + seg["off"])
        if ea is None:
            die("SPU job module at 0x%X is outside the game ELF's load segments" % off)
        jobs.append(dict(name="spu_" + digest[:16], ea=ea, span=code_end - seg["addr"],
                         image_id=0x10000000 | int(digest[:7], 16)))
    return jobs


# The WWS job modules linked into the game ELF (header magic 0xC0DEC0DE, link
# base 0x4000). The Wws_Job policy module streams each from its address into
# local store; lifted and registered as verified regions, they run as native
# code instead of in the SPU interpreter.
JOBMODS_DIR = os.path.join(WORK, "spu", "jobmods")
# Job entries the function finder doesn't reach, per module: indirect branch
# targets that missed the lifted set in the first boots (callbacks the job API
# calls through a register, the return points of indirect calls). Modules
# overlap in local store, so each list goes to its own module only. Kept in
# scripts/jobmods_extra.json; `jobmods-entries` adds what a run's
# SPU_INTERP_ENTRIES log shows. A missing one is not only slow: the
# interpreter that runs it goes on into the lifted caller's frame and can end
# the policy module's run there.
JOBMOD_EXTRA_FILE = os.path.join(ROOT, "scripts", "jobmods_extra.json")


def jobmod_extra_funcs():
    """{module name: [LS address, ...]} from scripts/jobmods_extra.json."""
    if not os.path.exists(JOBMOD_EXTRA_FILE):
        return {}
    return {k: [int(a, 16) for a in v] for k, v in json.load(open(JOBMOD_EXTRA_FILE)).items()}


# Modules left in the interpreter because their lift misbehaves, by header EA.
JOBMOD_SKIP = {}
# Job modules are lifted with --merge-chunks (GOWA_JOBMOD_MERGE=0: without): a
# run of chunks is one C function with gotos, not chunks that tail-call each
# other. In replay that was 1-8% faster for every workload but General6, whose
# modules are left out here: their time is in --float-spec bodies, which only a
# function without internal branches gets, so merged they were 12% slower
# (2026-11-01).
JOBMOD_MERGE_SKIP = {"jobmod_a67e549fa0ab_e41E8", "jobmod_1bdd67b54c3b_e7F60"}


def loop_locals_args():
    """The job modules and pieces lifted with --loop-locals (GOWA_LOOP_LOCALS=0: without), but
    not the loops a native routine takes (spu_native_hooks.json): their lifted copy runs one
    iteration. GOWA_LOOP_LOCALS_MAX=N: only loops that name at most N registers."""
    if os.environ.get("GOWA_LOOP_LOCALS", "1") != "1":
        return []
    args = ["--loop-locals"]
    if os.path.exists(NATIVE_HOOKS_FILE):
        heads = sorted({f[-8:] for funcs in json.load(open(NATIVE_HOOKS_FILE)).values() for f in funcs})
        if heads:
            args += ["--loop-locals-skip", ",".join(heads)]
    if os.environ.get("GOWA_LOOP_LOCALS_MAX"):
        args += ["--loop-locals-max", os.environ["GOWA_LOOP_LOCALS_MAX"]]
    return args


def lift_jobmods(elf):
    shutil.rmtree(JOBMODS_DIR, ignore_errors=True)
    extra = ["--skip-ea", ",".join("%X" % ea for ea in sorted(JOBMOD_SKIP))] if JOBMOD_SKIP else []
    for name, addrs in sorted(jobmod_extra_funcs().items()):
        extra += ["--extra-funcs", name + "=" + ",".join("0x%X" % a for a in addrs)]
    spu_patches = title_patches_spu_file(title_patches(elf))
    if spu_patches:
        extra += ["--insn-patches", spu_patches]
        say("title patches: their SPU instruction edits lifted both ways (off unless switched on)")
    if os.environ.get("GOWA_JOBMOD_MERGE") != "0":
        extra += ["--merge-chunks", "--merge-skip", ",".join(sorted(JOBMOD_MERGE_SKIP))]
        say("job modules: --merge-chunks, but not %s" % ", ".join(sorted(JOBMOD_MERGE_SKIP)))
    # --ijmp-local: a computed jump to an entry of its own C function -- the branch-free
    # loops' `selb $rX, $head, $exit, $cond; bi $rX` -- can be a goto, not a pass through
    # the dispatcher (~18% of the audio worker's time). main.cpp turns it on;
    # SPU_IJMP_LOCAL=0 turns it off (plan 2.17, 2.18). --loop-locals: loop_locals_args.
    if run([sys.executable, os.path.join(TOOLS, "lift_jobmods.py"), "--engine-elf", elf,
            "--out", JOBMODS_DIR, "--register", os.path.join(JOBMODS_DIR, "jobmods_register.c"),
            "--float-spec", str(SPU_FLOAT_SPEC), "--ijmp-local", "--jobs", str(free_jobs("auto", SPU_LIFT_MB))]
           + extra + loop_locals_args()):
        die("lift_jobmods failed")
    n = len(json.load(open(os.path.join(JOBMODS_DIR, "jobmods_manifest.json"))))
    say("%d WWS job modules lifted to %s" % (n, shown(JOBMODS_DIR)))
    native_hooks(JOBMODS_DIR)


# Native code for chosen lifted SPU functions (native/, built with the lifted SPU
# code's options): scripts/spu_native_hooks.json names, per lifted module, the
# function and the native routine called at its entry. A routine does what work
# it can and leaves the registers as the lifted code expects them, which then
# goes on (native/spu_edge_skin.c). A module is a job module (spu/jobmods), or,
# named pic_<EA>, a position-independent piece (spu/picfrags), or wwspm, the job
# manager (spu/wwspm).
# A routine named "?name" may take the whole function instead: it returns int, and
# nonzero makes the function return to its link (native/spu_edge_cull.c).
NATIVE_HOOKS_FILE = os.path.join(ROOT, "scripts", "spu_native_hooks.json")


def native_hooks(lift_dir, pic=False, only=None):
    if not os.path.exists(NATIVE_HOOKS_FILE):
        return
    for module, funcs in sorted(json.load(open(NATIVE_HOOKS_FILE)).items()):
        if module.startswith("pic_") != pic or (module == "wwspm") != (only == "wwspm"):
            continue
        path = os.path.join(lift_dir, module, "spu_recomp.c")
        if not os.path.exists(path):
            die("native hook: no lifted module %s" % module)
        src = open(path, encoding="utf-8").read()
        for func, native in sorted(funcs.items()):
            takes = native.startswith("?")
            native = native.lstrip("?")
            call = ("    if (%s(ctx)) SPU_RET(ctx);\n" if takes else "    %s(ctx);\n") % native
            head = "void %s(spu_context* SPU_RESTRICT ctx) {\n" % func
            if src.count(head) != 1:
                head = "void %s(spu_context* ctx) {\n" % func   # lifted before SPU_RESTRICT
            if src.count(head) != 1:
                die("native hook: %s not found once in %s" % (func, module))
            # --ijmp-local: a computed jump back to the function's start goes to its
            # ijmp_ label, so the call goes right after that label, which the way in
            # through the head passes too.
            at = src.find(head)
            own = src.find("ijmp_%s: ;\n" % func[-8:], at, src.find("\n}\n", at))
            if own >= 0:
                own += len("ijmp_%s: ;\n" % func[-8:])
                src = src[:own] + call + src[own:]
            else:
                src = src.replace(head, head + call)
            say("native hook: %s -> %s" % (func, native))
            # --merge-chunks: the loop is also inside the merged run of chunks
            # that leads to it, entered there by a goto rather than through the
            # function above. There the call goes right after the loop's label,
            # so it runs on every way in; a routine takes the loop wherever it
            # finds it and returns at once with one iteration or none left.
            label = "\nloc_%s:\n" % func[-8:]
            pos, extra = 0, 0
            while True:
                pos = src.find(label, pos)
                if pos < 0:
                    break
                fn_start = src.rfind("\nvoid ", 0, pos)
                ins = 0
                if src.find(head, fn_start) != fn_start + 1:     # not the function above
                    at = pos + len(label)
                    # --loop-locals: the loop's registers are loaded into locals on the
                    # line before its label; the routine reads and writes ctx->gpr, so
                    # it runs ahead of that load (once on the way in, as it takes the
                    # loop from there).
                    prev = src.rfind("\n", 0, pos) + 1
                    if src[prev:pos].lstrip().startswith("spu_l") and "= ctx->gpr[" in src[prev:pos]:
                        at = prev
                    src = src[:at] + call + src[at:]
                    ins = len(call)
                    extra += 1
                pos += len(label) + ins
            if extra:
                say("native hook: %s also in %d merged function(s)" % (native, extra))
            # Between a loop's local loads and its label the routine would work on
            # registers the loop no longer reads.
            if re.search(r"\n[ \t]*spu_l\d+ = ctx->gpr\[\d+\];[^\n]*\nloc_%s:\n[ \t]*(?:if \()?%s\(ctx\)"
                         % (func[-8:], native), src):
                die("native hook: %s lands after the loop-locals loads of loc_%s" % (native, func[-8:]))
        # the routines' declarations ahead of every function that calls them
        first = min(i for i in (src.find("\nvoid "), src.find("\nstatic void ")) if i >= 0)
        decls = "".join(("int %s(spu_context* ctx);\n" if n.startswith("?") else "void %s(spu_context* ctx);\n")
                        % n.lstrip("?") for n in sorted(set(funcs.values())))
        src = src[:first + 1] + decls + src[first + 1:]
        open(path, "w", encoding="utf-8", newline="\n").write(src)


# The position-independent code pieces the EDGE geometry jobs stream out of the
# executable to wherever they have room (LS 0x11000-0x12400): lifted once each
# and dispatched wherever they land, instead of interpreted. The list -- EA,
# size, entry offset -- is in scripts/spu_pic_pieces.json, found by running the
# title (docs/notes/2026-10-27-l2-analysis.md).
PIC_DIR = os.path.join(WORK, "spu", "picfrags")
PIC_LIST = os.path.join(ROOT, "scripts", "spu_pic_pieces.json")


def lift_pic(elf):
    shutil.rmtree(PIC_DIR, ignore_errors=True)
    if run([sys.executable, os.path.join(TOOLS, "lift_spu_pic.py"), "--elf", elf,
            "--list", PIC_LIST, "--out", PIC_DIR, "--float-spec", str(SPU_FLOAT_SPEC),
            "--jobs", str(free_jobs("auto", SPU_LIFT_MB))] + loop_locals_args()):
        die("lift_spu_pic failed")
    n = len(json.load(open(os.path.join(PIC_DIR, "pic_manifest.json"))))
    say("%d position-independent SPU pieces lifted to %s" % (n, shown(PIC_DIR)))
    native_hooks(PIC_DIR, pic=True)


# What the runs missed: SPU code that ran in the interpreter and PPU calls that found no lifted
# function (ps3_missed_code_to, runtime/diag/missed_code.c). Every launcher session adds to this
# file; `lift` takes it into the lists above before it lifts, and `missed` shows it.
MISSED_PROFILE = os.path.join(BUILD, "logs", "missed_code.txt")
PPU_EXTRA_FILE = os.path.join(ROOT, "scripts", "ppu_extra_functions.json")


def missed_code(elf, profile, apply):
    cmd = [sys.executable, os.path.join(TOOLS, "missed_code.py"), "--profile", profile, "--elf", elf,
           "--pic-list", PIC_LIST, "--jobmods-manifest", os.path.join(JOBMODS_DIR, "jobmods_manifest.json"),
           "--jobmods-extra", JOBMOD_EXTRA_FILE, "--functions", os.path.join(ANALYSIS, "GOWA.functions.json"),
           "--ppu-extra", PPU_EXTRA_FILE]
    if apply:
        cmd.append("--apply")
    if run(cmd):
        die("missed_code failed")


def cmd_missed(args):
    """What the runs missed, and with --apply into the lists the next lift reads."""
    if not os.path.exists(args.profile):
        say("nothing missed so far: no %s" % os.path.relpath(args.profile, ROOT))
        return 0
    missed_code(need_elf(), args.profile, args.apply)
    return 0


def ppu_functions_with_extras(funcs):
    """The function list for the PPU lift: the analysis's, or a copy with the PPU functions the
    runs missed (scripts/ppu_extra_functions.json) in it."""
    if not os.path.exists(PPU_EXTRA_FILE):
        return funcs
    sys.path.insert(0, TOOLS)
    from missed_code import merge_ppu_functions
    addrs = [int(e["addr"], 16) for e in json.load(open(PPU_EXTRA_FILE))]
    merged = os.path.join(ANALYSIS, "GOWA.functions.extra.json")
    with open(merged, "w", encoding="utf-8", newline="\n") as f:
        json.dump(merge_ppu_functions(json.load(open(funcs)), addrs), f, indent=1)
    say("PPU functions: %d the runs missed, on top of the analysis's" % len(addrs))
    return merged


def cmd_jobmods_entries(args):
    """Merge the [interp-entry] lines of runs made with
    SPU_INTERP_ENTRIES=4000-40000 into scripts/jobmods_extra.json: each entry
    inside a lifted job module (image id 200 + its place in the manifest)
    becomes an extra function of that module. Lift and build again after."""
    man = json.load(open(os.path.join(JOBMODS_DIR, "jobmods_manifest.json")))
    by_img = {200 + i: m["name"] for i, m in enumerate(man)}
    extra = jobmod_extra_funcs()
    added = {}
    pat = re.compile(r"\[interp-entry\] pc=0x([0-9A-F]+) owner=(\d+)")
    for log in args.logs:
        for line in open(log, encoding="utf-8", errors="replace"):
            mm = pat.search(line)
            if not mm:
                continue
            pc, img = int(mm.group(1), 16), int(mm.group(2))
            name = by_img.get(img)
            if not name:
                continue
            code_end = next(m["code_end"] for m in man if m["name"] == name)
            if pc < 0x4030 or pc >= code_end or pc in extra.get(name, []):
                continue
            extra.setdefault(name, []).append(pc)
            added.setdefault(name, []).append(pc)
    data = {k: ["0x%X" % a for a in sorted(set(v))] for k, v in sorted(extra.items())}
    open(JOBMOD_EXTRA_FILE, "w", encoding="utf-8", newline="\n").write(json.dumps(data, indent=1) + "\n")
    for name, pcs in sorted(added.items()):
        say("%s: +%d (%s)" % (name, len(pcs), " ".join("0x%X" % a for a in sorted(pcs))))
    say("%d new entries in %d modules -> %s" % (sum(map(len, added.values())), len(added),
                                                os.path.relpath(JOBMOD_EXTRA_FILE, ROOT)))
    return 0


# Switchable patches of the title (scripts/title_patches.json). `lift` lifts each
# patch's instruction edits in both forms behind the patch's guard (ppu_lifter
# --insn-patches) and writes recompiled/gowa_title_patches.h, the guards and the
# data edits patches.cpp applies at boot to the patches switched on in ascension-r.ini
# [patches]. Every patch is off unless switched on.
TITLE_PATCHES_FILE = os.path.join(ROOT, "scripts", "title_patches.json")
TITLE_PATCHES_HEADER = "gowa_title_patches.h"


def elf_bytes(elf, ea, n):
    """n bytes of the ELF's file image at guest address ea, or None where no
    PT_LOAD segment has file bytes for all of them."""
    with open(elf, "rb") as f:
        hdr = f.read(64)
        phoff, = struct.unpack(">Q", hdr[0x20:0x28])
        phentsize, phnum = struct.unpack(">HH", hdr[0x36:0x3A])
        f.seek(phoff)
        table = f.read(phentsize * phnum)
        for i in range(phnum):
            ph = table[i * phentsize:(i + 1) * phentsize]
            p_type, = struct.unpack(">I", ph[0:4])
            p_offset, p_vaddr, _, p_filesz = struct.unpack(">QQQQ", ph[8:40])
            if p_type == 1 and p_vaddr <= ea and ea + n <= p_vaddr + p_filesz:
                f.seek(p_offset + ea - p_vaddr)
                return f.read(n)
    return None


def title_patches(elf):
    """scripts/title_patches.json, checked against the ELF: each orig must be what
    the ELF holds there, or the set is for another build of the title."""
    if not os.path.exists(TITLE_PATCHES_FILE):
        return []
    rel = os.path.relpath(TITLE_PATCHES_FILE, ROOT)
    patches = json.load(open(TITLE_PATCHES_FILE, encoding="utf-8")).get("patches", [])
    ids, guards = set(), set()

    def bad(p, why):
        die("%s: %s: %s" % (rel, p.get("id", "?"), why))
    for p in patches:
        for k in ("id", "name", "guard"):
            if not isinstance(p.get(k), str) or not p[k]:
                bad(p, "no %s" % k)
        if not re.fullmatch(r"[a-z][a-z0-9_]*", p["id"]) or p["id"] in ids:
            bad(p, "the id must be lower case, digits and _, and unique")
        if not re.fullmatch(r"[A-Za-z_]\w*", p["guard"]) or p["guard"] in guards:
            bad(p, "the guard must be a C identifier, and unique")
        if re.search(r'["\\]', p["name"]):
            bad(p, "the name may not hold quotes or backslashes")
        ids.add(p["id"])
        guards.add(p["guard"])
        if not p.get("ppu") and not p.get("data") and not p.get("spu"):
            bad(p, "no ppu, spu or data edit")
        for e in p.get("spu", []):
            mod, ls = e.get("module", ""), int(str(e["ls"]), 0)
            orig, new = int(str(e["orig"]), 0), int(str(e["new"]), 0)
            if ls & 3 or not 0 <= ls < 0x40000 or orig >> 32 or new >> 32:
                bad(p, "spu edit: bad local-store address or word at 0x%X" % ls)
            if "image" in e:   # an SPU program embedded in the ELF, by its sha256 (build_spu_workloads.py)
                img = spu_program(elf, e["image"])
                if not img:
                    bad(p, "spu edit: the ELF has no embedded SPU program %s (another build?)" % e["image"])
                held = img[1](ls)
                if held != orig:
                    bad(p, "SPU program %s holds %s at LS 0x%X, the patch expects 0x%08X (another build?)"
                        % (e["image"][:12], "0x%08X" % held if held is not None else "nothing", ls, orig))
                continue
            if not re.fullmatch(r"jobmod_[0-9a-f]{12}_e[0-9A-F]+", mod):
                bad(p, "spu edit: %r is not a job module's name" % mod)
            # Where a lift has placed the module, its bytes in the ELF must be the
            # original; spu_lifter.py checks them again at the lift either way.
            for m in jobmods_manifest():
                if m["name"] != mod:
                    continue
                for ea in m.get("eas", [m.get("ea")]):
                    held = elf_bytes(elf, ea + ls - m["base"], 4) if ea else None
                    if held is None or struct.unpack(">I", held)[0] != orig:
                        bad(p, "%s holds %s at LS 0x%X, the patch expects 0x%08X (another build?)"
                            % (mod, "0x%08X" % struct.unpack(">I", held)[0] if held else "nothing", ls, orig))
        for e in p.get("ppu", []):
            addr, orig, new = (int(str(e[k]), 0) for k in ("addr", "orig", "new"))
            if addr & 3:
                bad(p, "0x%08X is not an instruction address" % addr)
            held = elf_bytes(elf, addr, 4)
            if held is None or struct.unpack(">I", held)[0] != orig:
                bad(p, "the ELF has %s at 0x%08X, the patch expects 0x%08X (another build?)"
                    % ("0x%08X" % struct.unpack(">I", held)[0] if held else "nothing", addr, orig))
            if (new >> 26) in (16, 17, 18, 19):
                bad(p, "0x%08X: a branch, sc or CR op cannot be lifted as a replacement" % addr)
        for e in p.get("data", []):
            addr = int(str(e["addr"]), 0)
            orig, new = bytes.fromhex(e["orig"]), bytes.fromhex(e["new"])
            if not 0 < len(orig) <= 16 or len(new) != len(orig):
                bad(p, "0x%08X: orig and new must be 1-16 bytes, as many of each" % addr)
            if elf_bytes(elf, addr, len(orig)) != orig:
                bad(p, "the ELF does not hold %s at 0x%08X (another build?)" % (e["orig"], addr))
    return patches


def jobmods_manifest():
    """The last lift's job modules (name, base, ea/eas), or [] before one."""
    path = os.path.join(JOBMODS_DIR, "jobmods_manifest.json")
    return json.load(open(path)) if os.path.exists(path) else []


def spu_program(elf, image):
    """The SPU program embedded in the ELF whose sha256 is or starts with `image` (as build_spu_workloads.py finds
    them): (sha256, word at a local-store address or None), or None."""
    sys.path.insert(0, TOOLS)
    from spu_elf import scan_spu_candidates
    buf = open(elf, "rb").read()
    for offset, info, error in scan_spu_candidates(buf):
        if error:
            continue
        blob = buf[offset:offset + info["size"]]
        digest = hashlib.sha256(blob).hexdigest()
        if not digest.startswith(image):
            continue
        phoff, = struct.unpack_from(">I", blob, 0x1C)
        phentsize, phnum = struct.unpack_from(">HH", blob, 0x2A)
        segs = []
        for i in range(phnum):
            p_type, p_off, p_vaddr, _, p_filesz = struct.unpack_from(">IIIII", blob, phoff + i * phentsize)
            if p_type == 1:
                segs.append((p_off, p_vaddr, p_filesz))

        def word(ls, segs=segs, blob=blob):
            for p_off, p_vaddr, p_filesz in segs:
                if p_vaddr <= ls and ls + 4 <= p_vaddr + p_filesz:
                    return struct.unpack_from(">I", blob, p_off + ls - p_vaddr)[0]
            return None
        return digest, word
    return None


def title_patches_spu_file(patches):
    """lift_jobmods.py --insn-patches from the catalog's spu edits of job modules, or None."""
    edits = [{"module": e["module"], "addr": e["ls"], "orig": e["orig"], "new": e["new"],
              "guard": p["guard"], "optional": bool(e.get("optional")),
              "note": "%s: %s" % (p["id"], e.get("note", ""))}
             for p in patches for e in p.get("spu", []) if "image" not in e]
    if not edits:
        return None
    path = os.path.join(ANALYSIS, "GOWA.spu_insn_patches.json")
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump({"patches": edits}, f, indent=1)
    return path


def title_patches_spu_image_file(patches):
    """build_spu_workloads.py --insn-patches from the catalog's edits of the ELF's embedded SPU programs (their
    "image"), or "" when there are none."""
    edits = [{"image": e["image"], "addr": e["ls"], "orig": e["orig"], "new": e["new"],
              "guard": p["guard"], "optional": bool(e.get("optional")),
              "note": "%s: %s" % (p["id"], e.get("note", ""))}
             for p in patches for e in p.get("spu", []) if "image" in e]
    if not edits:
        return ""
    os.makedirs(ANALYSIS, exist_ok=True)
    path = os.path.join(ANALYSIS, "GOWA.spu_image_insn_patches.json")
    text = json.dumps({"patches": edits}, indent=1) + "\n"
    if not os.path.exists(path) or open(path, encoding="utf-8").read() != text:   # unchanged: CMake does not generate again
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    return path


def update_title_patches_header(patches):
    """recompiled/'s header, rewritten only when it changes (a lift of the job
    modules alone still adds their patches' guards)."""
    os.makedirs(RECOMPILED, exist_ok=True)
    old = os.path.join(RECOMPILED, TITLE_PATCHES_HEADER)
    before = open(old, encoding="utf-8").read() if os.path.exists(old) else None
    stage = RECOMPILED + ".hdr"
    os.makedirs(stage, exist_ok=True)
    write_title_patches_header(stage, patches)
    new = os.path.join(stage, TITLE_PATCHES_HEADER)
    if open(new, encoding="utf-8").read() != before:
        os.replace(new, old)
    shutil.rmtree(stage, ignore_errors=True)


def write_title_patches_header(out_dir, patches):
    """The guards and data edits for patches.cpp, from the checked catalog."""
    L = ["/* Generated by scripts/gowa.py lift from scripts/title_patches.json: do not edit. */"]
    L += ["GOWA_TITLE_GUARD(%s)" % p["guard"] for p in patches]
    L.append("static const gowa_title_data k_title_data[] = {")
    for i, p in enumerate(patches):
        for e in p.get("data", []):
            o, n = bytes.fromhex(e["orig"]), bytes.fromhex(e["new"])
            L.append("    { %d, 0x%08Xu, %d, { %s }, { %s } },   /* %s */" % (
                i, int(str(e["addr"]), 0), len(o), ", ".join("0x%02X" % b for b in o),
                ", ".join("0x%02X" % b for b in n), p["id"]))
    L += ["    { -1, 0, 0, { 0 }, { 0 } }", "};", "static const gowa_title_patch k_title_patches[] = {"]
    L += ['    { "%s", "%s", &%s, %d, %d, %d },' % (p["id"], p["name"], p["guard"], len(p.get("ppu", [])),
                                               len(p.get("spu", [])), 1 if p.get("default") else 0)
          for p in patches]
    L += ["    { NULL, NULL, NULL, 0, 0, 0 }", "};", ""]
    open(os.path.join(out_dir, TITLE_PATCHES_HEADER), "w", encoding="utf-8", newline="\n").write("\n".join(L))


def sync_dir(src, dst):
    """Move src's files over dst's where they differ, drop dst's files src lacks,
    then remove src. A file whose bytes are the same keeps its time, so a lift
    that changes three functions rebuilds three files, not all of them. Returns
    (files written, files in dst)."""
    import filecmp
    os.makedirs(dst, exist_ok=True)
    names = set(os.listdir(src))
    written = 0
    for n in names:
        a, b = os.path.join(src, n), os.path.join(dst, n)
        if os.path.isfile(b) and filecmp.cmp(a, b, shallow=False):
            os.remove(a)
        else:
            os.replace(a, b)
            written += 1
    for n in set(os.listdir(dst)) - names:
        if os.path.isfile(os.path.join(dst, n)):
            os.remove(os.path.join(dst, n))
    shutil.rmtree(src, ignore_errors=True)
    return written, len(names)


def cmd_patches(args):
    """List the switchable patches and check each against the ELF."""
    patches = title_patches(need_elf())
    if not patches:
        say("no %s" % os.path.relpath(TITLE_PATCHES_FILE, ROOT))
        return 0
    for p in patches:
        say("%-24s %-24s %d PPU, %d SPU instruction edit(s), %d data edit(s): matches the ELF"
            % (p["id"], p["name"], len(p.get("ppu", [])), len(p.get("spu", [])), len(p.get("data", []))))
    say("switch one on with [patches] <id> = on in ascension-r.ini, --set patches.<id>=on or "
        "GOWA_PATCH_<ID>=1; `lift` and `build` after a change to the file")
    return 0


def cmd_lift(args):
    elf = need_elf()
    if os.path.exists(MISSED_PROFILE) and not args.no_missed:
        missed_code(elf, MISSED_PROFILE, True)
    if args.jobmods_only:
        update_title_patches_header(title_patches(elf))
        lift_wws_pm(elf)
        lift_jobmods(elf)
        lift_pic(elf)
        say("re-run `build` so CMake picks up the new file list")
        return 0
    funcs = os.path.join(ANALYSIS, "GOWA.functions.json")
    imports = os.path.join(ANALYSIS, "GOWA.imports.json")
    if not (os.path.exists(funcs) and os.path.exists(imports)):
        die("run `analyze` first")
    funcs = ppu_functions_with_extras(funcs)
    # Lifted into a staging folder, then only the files that changed replace
    # recompiled/'s (sync_dir), so the build after it is incremental.
    stage = RECOMPILED + ".new"
    shutil.rmtree(stage, ignore_errors=True)
    cmd = [sys.executable, os.path.join(TOOLS, "ppu_lifter.py"), elf,
           "--functions", funcs, "--hle-stubs", imports,
           "--output", stage, "--jobs", str(free_jobs(args.jobs, PPU_LIFT_MB)), "--chunks", args.chunks,
           "--lazy-flags", args.lazy_flags, "--dead-saves", args.dead_saves,
           "--cache-regs", getattr(args, "cache_regs", "off")]
    end = code_end(elf)
    if end:
        say("code ends at 0x%X (last executable section)" % end)
        cmd += ["--code-end", "0x%X" % end]
    # The main thread's polling loops call gowa_poll_wait (poll_wait.cpp).
    hooks = os.path.join(ROOT, "scripts", "ppu_hooks.json")
    if os.path.exists(hooks):
        cmd += ["--insn-hooks", hooks]
    # The switchable title patches: their instruction edits in both forms.
    patches = title_patches(elf)
    edits = [{"addr": e["addr"], "orig": e["orig"], "new": e["new"], "guard": p["guard"],
              "note": "%s: %s" % (p["id"], e.get("note", ""))} for p in patches for e in p.get("ppu", [])]
    if edits:
        insn_patches = os.path.join(ANALYSIS, "GOWA.insn_patches.json")
        with open(insn_patches, "w", encoding="utf-8", newline="\n") as f:
            json.dump({"patches": edits}, f, indent=1)
        cmd += ["--insn-patches", insn_patches]
        say("title patches: %d, %d instruction edit(s) lifted both ways (off unless switched on)"
            % (len(patches), len(edits)))
    PROGRESS.phase("lift_ppu", "Translating the game's code")
    rc = run(cmd)
    if rc:
        shutil.rmtree(stage, ignore_errors=True)
        die("ppu_lifter failed")
    write_title_patches_header(stage, patches)
    written, total = sync_dir(stage, RECOMPILED)
    files = [f for f in os.listdir(RECOMPILED) if f.endswith((".c", ".cpp"))]
    size = sum(os.path.getsize(os.path.join(RECOMPILED, f)) for f in files) / 2**20
    say("lifted: %d source files, %.0f MB in recompiled/ (%d of %d files changed)"
        % (len(files), size, written, total))
    PROGRESS.phase("lift_spu", "Translating the SPU programs")
    lift_wws_pm(elf)
    PROGRESS.part(1, 90)   # the job modules take most of the SPU lift: 80 s of 90 here, lifted one at a time
    lift_jobmods(elf)
    PROGRESS.part(81, 90)
    lift_pic(elf)
    say("re-run `build` so CMake picks up the new file list")
    return 0


def cmd_build(args):
    if not os.path.exists(os.path.join(RECOMPILED, "ppu_recomp.h")):
        die("no lifted code; run `lift` first")
    env = toolchain_env()
    compiler = "clang-cl" if os.name == "nt" else "clang"
    if not shutil.which(compiler, path=env.get("PATH")):
        die("%s not found; see `doctor`" % compiler)
    if args.fresh:
        shutil.rmtree(BUILD, ignore_errors=True)
    cxx = compiler if os.name == "nt" else "clang++"
    # Configure every time: it's quick once cached, and it keeps the SPU
    # setting in step with the command line. PORT_SPU_INPUTS makes the
    # template scan the game ELF for embedded SPU ELFs, lift them into
    # build/generated_spu/ and register them.
    spu_inputs = need_elf() if not args.no_spu else ""
    ffmpeg = find_ffmpeg()
    if ffmpeg:
        ff_opts = ["-DPS3RECOMP_FFMPEG_RUNTIME=ON",
                   "-DPS3RECOMP_FFMPEG_INCLUDE_DIR=" + os.path.join(ffmpeg, "include")]
    else:
        say("note: no FFmpeg build in ../ffmpeg; movies and compressed audio won't decode")
        ff_opts = ["-DPS3RECOMP_FFMPEG_RUNTIME=OFF"]
    sdl3 = find_sdl3()
    if not sdl3:
        say("note: no SDL3 %s in ../sdl3; the controllers are XInput's alone" % SDL3_VERSION)
    ff_opts.append("-DPS3RECOMP_SDL3_INCLUDE_DIR=" + (os.path.join(sdl3, "include") if sdl3 else ""))
    rc = run(["cmake", "-S", ROOT, "-B", BUILD, "-G", "Ninja",
              "-DCMAKE_BUILD_TYPE=" + args.config,
              "-DCMAKE_C_COMPILER=" + compiler, "-DCMAKE_CXX_COMPILER=" + cxx,
              "-DPS3RECOMP_DIR=" + PS3RECOMP, "-DRECOMP_DIR=" + RECOMPILED,
              "-DPORT_SPU_INPUTS=" + spu_inputs,
              "-DPORT_SPU_INSN_PATCHES=" + (title_patches_spu_image_file(title_patches(spu_inputs)) if spu_inputs else ""),
              "-DPORT_SPU_LINES=" + ("ON" if args.spu_lines else "OFF"),
              "-DPORT_SPU_JOBCAP=" + ("ON" if args.jobcap else "OFF"),
              "-DPORT_SPU_FLOAT_APPROX=" + ("ON" if args.spu_approx else "OFF"),
              "-DPython3_EXECUTABLE=" + sys.executable] + ff_opts
             + ["-D" + d for d in args.define], env=env)
    if rc:
        die("cmake configure failed")
    # The lifted TUs are huge: each clang-cl job can take several GB, so the
    # default stays well under the CPU count on a 16 GB machine.
    rc = run(["cmake", "--build", BUILD, "-j", args.jobs], env=env)
    if not rc:
        write_settings(ffmpeg)
        copy_dxc()
        copy_fsr()
        copy_streamline()
        copy_sdl3(sdl3)
        copy_vc_runtime(env)
        # beside the exe as in a release, for RecompLauncher's "Add a build" (its Developer tools)
        shutil.copy2(os.path.join(ROOT, "recomplauncher.json"), BUILD)
    return rc


def copy_dxc():
    """The runtime takes the two DLLs from the exe's folder only; without them guest
    shaders are compiled by D3DCompile, ~2.4 times slower."""
    src = find_dxc()
    if not src:
        say("note: no dxcompiler.dll in a Windows SDK; guest shaders stay on D3DCompile")
        return
    for f in DXC_DLLS:
        to = os.path.join(BUILD, f)
        if not os.path.isfile(to) or os.path.getmtime(to) != os.path.getmtime(os.path.join(src, f)):
            shutil.copy2(os.path.join(src, f), to)


def copy_sdl3(sdl3):
    """SDL3.dll beside the exe, which loads it from there alone for the controllers XInput does not read."""
    if not sdl3:
        return
    src, to = os.path.join(sdl3, "lib", "x64", "SDL3.dll"), os.path.join(BUILD, "SDL3.dll")
    if not os.path.isfile(to) or os.path.getmtime(to) != os.path.getmtime(src):
        shutil.copy2(src, to)


def copy_fsr():
    """The FSR API's DLLs beside the exe: frame generation needs them, the rest of the port does not."""
    src = find_fsr()
    if not src:
        say("note: no FSR SDK in ../fsr-sdk; no FSR 3")
        return
    for f in FSR_DLLS:
        to = os.path.join(BUILD, f)
        if not os.path.isfile(to) or os.path.getmtime(to) != os.path.getmtime(os.path.join(src, f)):
            shutil.copy2(os.path.join(src, f), to)


def copy_streamline():
    """Streamline's DLLs beside the exe: NVIDIA Reflex needs them, the rest of the port does not."""
    src = find_streamline()
    if not src:
        say("note: no Streamline %s in ../streamline-sdk; no NVIDIA Reflex" % STREAMLINE_VERSION)
        return
    for f in STREAMLINE_DLLS:
        to = os.path.join(BUILD, f)
        if not os.path.isfile(to) or os.path.getmtime(to) != os.path.getmtime(os.path.join(src, f)):
            shutil.copy2(os.path.join(src, f), to)


def copy_vc_runtime(env):
    """The C++ runtime beside the exe, for a PC without the Visual C++ Redistributable. The FSR DLLs need it too."""
    # toolchain_env() keeps the names upper case, as Windows matches them
    redist = os.path.join(env.get("VCTOOLSREDISTDIR") or env.get("VCToolsRedistDir", ""), "x64")
    crt = [d for d in (os.listdir(redist) if os.path.isdir(redist) else []) if re.match(r"Microsoft\.VC\d+\.CRT$", d)]
    if not crt:
        say("note: no Visual C++ redistributable files; the exe needs the runtime installed")
        return
    src = os.path.join(redist, crt[0])
    for f in VC_DLLS:
        to = os.path.join(BUILD, f)
        if not os.path.isfile(to) or os.path.getmtime(to) != os.path.getmtime(os.path.join(src, f)):
            shutil.copy2(os.path.join(src, f), to)


def git_shell():
    """Git for Windows' bash, for FFmpeg's configure. The bash in System32 is WSL's."""
    d = os.path.dirname(shutil.which("git") or "")
    while d != os.path.dirname(d):
        sh = os.path.join(d, "bin", "bash.exe")
        if os.path.isfile(sh):
            return sh
        d = os.path.dirname(d)
    return None


def cmd_ffmpeg(args):
    """avcodec and avutil for a release, from FFmpeg's source tarball. Needs a MinGW-w64 gcc and nasm on PATH."""
    tarball = os.path.join(FFMPEG_HOME, FFMPEG_TARBALL)
    if not os.path.isfile(tarball):
        die("no %s: download it from %s into %s" % (FFMPEG_TARBALL, FFMPEG_URL, FFMPEG_HOME))
    if sha256(tarball) != FFMPEG_SHA256:
        die("%s is not the expected file" % tarball)
    sh = git_shell()
    if not sh:
        die("no bash from Git for Windows")
    missing = [t for t in ("gcc", "nasm", "mingw32-make") if not shutil.which(t)]
    if missing:
        die("not on PATH: %s" % ", ".join(missing))
    base = os.path.join(FFMPEG_HOME, "src")
    src = os.path.join(base, "ffmpeg-" + FFMPEG_VERSION)
    if not os.path.isfile(os.path.join(src, "configure")):
        with tarfile.open(tarball, "r:xz") as t:
            t.extractall(base, filter="data")
    tmp = os.path.join(FFMPEG_HOME, "tmp")
    os.makedirs(tmp, exist_ok=True)
    # configure takes TMPDIR as a POSIX path: the backslashes of a Windows one are lost.
    env = dict(os.environ, TMPDIR="/%s%s" % (tmp[0].lower(), tmp[2:].replace("\\", "/")))
    if run([sh, "-c", "./configure " + " ".join(FFMPEG_CONFIGURE)], cwd=src, env=env):
        die("configure failed; see %s" % os.path.join(src, "ffbuild", "config.log"))
    if run([sh, "-c", "mingw32-make -j" + args.jobs], cwd=src, env=env):
        die("make failed")
    out = os.path.join(FFMPEG_HOME, FFMPEG_VERSION)
    os.makedirs(out, exist_ok=True)
    for lib, dll in FFMPEG_DLLS:
        shutil.copy2(os.path.join(src, lib, dll), out)
    shutil.copy2(os.path.join(src, "COPYING.LGPLv2.1"), out)
    gcc = subprocess.run(["gcc", "--version"], stdout=subprocess.PIPE, text=True).stdout.splitlines()[0]
    with open(os.path.join(out, "FFmpeg-build.txt"), "w", encoding="utf-8") as f:
        f.write("FFmpeg %s, unchanged, from %s\nSHA-256 of that file: %s\n\nBuilt with %s:\n\n./configure %s\nmake\n"
                % (FFMPEG_VERSION, FFMPEG_URL, FFMPEG_SHA256, gcc, " ".join(FFMPEG_CONFIGURE)))
    say("FFmpeg %s -> %s" % (FFMPEG_VERSION, out))
    return 0


def find_dxc_redist():
    """The Windows SDK's folder of the files that may be passed on. Returns it, or None."""
    d = os.path.join(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"), "Windows Kits", "10", "Redist", "D3D", "x64")
    return d if all(os.path.isfile(os.path.join(d, f)) for f in DXC_DLLS) else None


def git_text(cwd, *a):
    return subprocess.run(["git", "-C", cwd] + list(a), stdout=subprocess.PIPE, text=True, check=True).stdout.strip()


def release_tree_problems():
    """A release is built from what is committed and pushed. scratch/ in the submodule is not built."""
    out = git_text(ROOT, "status", "--porcelain", "--ignore-submodules=dirty").splitlines()
    out += [l for l in git_text(PS3RECOMP, "status", "--porcelain").splitlines() if not l.split(None, 1)[-1].startswith("scratch/")]
    for repo in (ROOT, PS3RECOMP):
        if not git_text(repo, "branch", "-r", "--contains", "HEAD"):
            out.append("%s: HEAD is not pushed" % os.path.basename(repo))
    return out


def check_release_build(kit=False):
    """The build's cache can hold a bench's -D; the Kit's exe is built without the game's code and the Prebuilt's with
    it; and the exe must have seen the headers of the FFmpeg that goes with it."""
    cache = {}
    with open(os.path.join(BUILD, "CMakeCache.txt"), encoding="utf-8", errors="replace") as f:
        for line in f:
            m = re.match(r"(\w+):\w+=(.*)$", line.rstrip("\r\n"))
            if m:
                cache[m.group(1)] = m.group(2)
    want = dict(RELEASE_CMAKE, PORT_GAME_MODULE="ON" if kit else "OFF")
    wrong = ["%s=%s, a release needs %s" % (k, cache.get(k), v) for k, v in want.items() if cache.get(k) != v]
    inc = os.path.join(find_ffmpeg() or "", "include")
    for (lib, dll), rel, name in zip(FFMPEG_DLLS, ("libavcodec/version_major.h", "libavutil/version.h"),
                                     ("LIBAVCODEC_VERSION_MAJOR", "LIBAVUTIL_VERSION_MAJOR")):
        with open(os.path.join(inc, rel), encoding="utf-8", errors="replace") as f:
            major = re.search(r"#define\s+%s\s+(\d+)" % name, f.read()).group(1)
        if "-%s.dll" % major not in dll:
            wrong.append("the exe saw the headers of %s %s, the release carries %s" % (lib, major, dll))
    if wrong:
        die("not a release build:\n  " + "\n  ".join(wrong))


def release_problems(stage, env):
    """A DLL a player may lack, this machine's paths or the author's name in a file. Every program and library must find
    what it imports beside it or in System32; only the licenses may name the author."""
    dumpbin = shutil.which("dumpbin", path=env.get("PATH"))
    if not dumpbin:
        die("no dumpbin in the toolchain")
    system32 = os.path.join(os.environ.get("SystemRoot", r"C:\Windows"), "System32")
    names = [ROOT, os.path.expanduser("~"), os.environ.get("USERNAME", ""),
             git_text(ROOT, "config", "user.email"), git_text(ROOT, "config", "user.name")]
    needles = {}
    for n in filter(None, names):
        for v in (n, n.replace("\\", "/")):
            needles[v.lower().encode()] = n
            needles[v.lower().encode("utf-16-le")] = n
    bad = []
    for folder, _, files in os.walk(stage):
        for name in sorted(files):
            path = os.path.join(folder, name)
            rel = os.path.relpath(path, stage)
            if name.lower().endswith((".exe", ".dll", ".pyd")):
                text = subprocess.run([dumpbin, "/nologo", "/dependents", path], stdout=subprocess.PIPE, text=True,
                                      check=True).stdout
                for dep in sorted(set(re.findall(r"^\s+(\S+\.dll)\s*$", text, re.M | re.I))):
                    if os.path.isfile(os.path.join(folder, dep)) or dep.lower().startswith(("api-ms-win-", "ext-ms-")):
                        continue
                    # Streamline's Reflex for Vulkan, delay-loaded: a D3D12 program never loads it.
                    if name.lower() == "sl.common.dll" and dep.lower() == "nvlowlatencyvk.dll":
                        continue
                    if NOT_SYSTEM.match(dep) or not os.path.isfile(os.path.join(system32, dep)):
                        bad.append("%s needs %s, which is not beside it" % (rel, dep))
            if rel.split(os.sep)[0] == "licenses":
                continue
            with open(path, "rb") as f:
                low = f.read().lower()
            # the project's public address, on GitHub, in GitHub's API (the launcher's update notice) and as
            # RecompLauncher's repo id (recomplauncher.json)
            for own in ("github.com/rigaz29", "repos/rigaz29", "rigaz29/ascension-r"):
                for enc in ("ascii", "utf-16-le"):
                    low = low.replace(own.encode(enc), b"")
            bad += ["%s holds %r" % (rel, n) for n in sorted(set(n for k, n in needles.items() if k in low))]
    return bad


# What no file of the Kit's zip may be, by name, type, folder (under kit\, the folder below it) or first bytes, and how
# much of the game's ELF one may hold. A file this port makes: a run of 256 bytes, or 1 KB in all (the Kit's exe shares
# 65 bytes with it, a table of the C runtime; the Prebuilt's exe 1.1 MB). The makers' binaries (the Python, LLVM, the
# DLLs beside the exe) hold the tables of the libraries the game uses too, zlib's CRC-32 table among them: 16 KB, 64 KB.
GAME_NAMES = {"eboot.bin", "param.sfo", "local.json", "ascension_game.dll", "ascension_game.ini", "lifted.txt"}
GAME_TYPES = {".elf", ".self", ".sprx", ".prx", ".pkg", ".rap", ".rif", ".edat", ".sdat", ".psarc", ".iso", ".pup", ".bik",
              ".pam", ".at3", ".dds", ".gtf", ".pad", ".map", ".obj", ".lib", ".pdb", ".exp", ".stamp"}
GAME_FOLDERS = {"analysis", "build-module", "game-code", "gamedata", "generated_spu", "logs", "recompiled", "spu", "vfs", "work"}
ELF_RUN_MAX, ELF_FILE_MAX = 256, 1024
THEIR_RUN_MAX, THEIR_FILE_MAX = 16384, 65536


def elf_runs(paths, elf):
    """Runs of the game's ELF in files: [(path, offset, length)]. The ELF's windows of 64 bytes at every 32nd offset, those
    with more than 8 different bytes (no padding), are looked for at every offset of a file, and one found is grown both
    ways. A run of 96 bytes or more cannot be missed."""
    with open(elf, "rb") as f:
        data = f.read()
    w, step = 64, 32
    index = {}
    for i in range(0, len(data) - w, step):
        win = data[i:i + w]
        if len(set(win)) > 8:
            index.setdefault(win, i)
    runs = []
    for p in paths:
        with open(p, "rb") as f:
            b = f.read()
        i, n = 0, len(b)
        while i <= n - w:
            j = index.get(b[i:i + w])
            if j is None:
                i += 1
                continue
            s, t = i, j
            while s > 0 and t > 0 and b[s - 1] == data[t - 1]:
                s, t = s - 1, t - 1
            e, u = i + w, j + w
            while e < n and u < len(data) and b[e] == data[u]:
                e, u = e + 1, u + 1
            runs.append((p, s, e - s))
            i = e
    return runs


def package_audit(stage):
    """Every file of the Kit's zip, looked at for the game: a file of it or made from it, its bytes, lifted code, a PS3
    key. Returns (what was found, for audit.txt; problems)."""
    import check_repo  # noqa: E402  (scripts/check_repo.py)
    files = sorted(os.path.join(d, f) for d, _, fs in os.walk(stage) for f in fs)
    folders = (os.path.join(stage, "kit", "python") + os.sep, os.path.join(stage, "kit", "llvm") + os.sep)

    def theirs(p):   # the makers' own binaries: the Python, LLVM, the DLLs beside the exe, as they ship them
        return p.startswith(folders) or (os.path.dirname(p) == stage and p.lower().endswith(".dll"))
    bad, marks, keyed = [], 0, 0
    say("looking at every file of the package for the game")
    for p in files:
        rel = os.path.relpath(p, stage)
        parts = rel.split(os.sep)
        top = parts[1] if parts[0] == "kit" and len(parts) > 2 else parts[0] if len(parts) > 1 else ""
        name = parts[-1].lower()
        ext = os.path.splitext(name)[1]
        # LLVM's own runtime in its folder: clang's profile runtime, for Optimise for this PC (kit-build --pgo)
        llvm_lib = ext == ".lib" and p.startswith(folders[1])
        if top.lower() in GAME_FOLDERS or name in GAME_NAMES or (ext in GAME_TYPES and not llvm_lib):
            bad.append("%s: by its name, a file of the game or made from it" % rel)
        with open(p, "rb") as f:
            data = f.read()
        for magic, what in check_repo.MAGIC:
            if data.startswith(magic):
                bad.append("%s: %s, by its first bytes" % (rel, what))
        n = data.count(check_repo.LIFTED_MARK)
        marks = max(marks, n)
        if n > check_repo.LIFTED_MAX:
            bad.append("%s: looks like lifted code" % rel)
        if not theirs(p):
            keyed += 1
            if check_repo.has_key(data):
                bad.append("%s: holds a PS3 key" % rel)
    elf = need_elf()
    say("looking for runs of GOWA.elf in every file")
    runs = elf_runs(files, elf)
    per = {}
    for p, s, ln in runs:
        per[p] = per.get(p, 0) + ln
        if ln >= (THEIR_RUN_MAX if theirs(p) else ELF_RUN_MAX):
            bad.append("%s: %d bytes of GOWA.elf in a row at 0x%X" % (os.path.relpath(p, stage), ln, s))
    bad += ["%s: %d bytes of GOWA.elf in all" % (os.path.relpath(p, stage), n) for p, n in per.items()
            if n >= (THEIR_FILE_MAX if theirs(p) else ELF_FILE_MAX)]
    # zlib's CRC-32 table as a big-endian machine has it: the game's, and LLVM's, which links zlib.
    tab = []
    for i in range(256):
        c = i
        for _ in range(8):
            c = (c >> 1) ^ 0xEDB88320 if c & 1 else c >> 1
        tab.append(struct.pack(">I", c))
    crc = b"".join(tab)

    def summary(group):
        if not group:
            return (0, 0, None)
        p, s, ln = max(group, key=lambda r: r[2])
        with open(p, "rb") as f:
            f.seek(s)
            what = "zlib's CRC-32 table" if crc in f.read(ln) else ""
        return (sum(r[2] for r in group), len(group), (os.path.relpath(p, stage), ln, what))
    return {"files": len(files), "bytes": sum(os.path.getsize(p) for p in files), "marks": marks, "keyed": keyed,
            "elf_sha": sha256(elf), "ours": summary([r for r in runs if not theirs(r[0])]),
            "theirs": summary([r for r in runs if theirs(r[0])])}, bad


def audit_text(version, test, found, kit_id, secs, dll_sha):
    """audit.txt: what package_audit and kit_build_check looked for and found, in lines of at most 116 characters."""
    import textwrap
    import check_repo  # noqa: E402  (scripts/check_repo.py)

    def runs(s):
        n, k, lon = s
        if not lon:
            return "none"
        return "%d bytes in %d run%s, the longest %d bytes in %s%s" % (n, k, "" if k == 1 else "s", lon[1], lon[0],
                                                                      " (%s)" % lon[2] if lon[2] else "")
    points = [
        "No file is the game's or made from it, by its name, type or folder (an ELF, SELF, PKG, PSARC, EDAT, RAP, "
        "EBOOT.BIN, PARAM.SFO, ascension_game.dll, a map, an object; game-code, recompiled, spu, analysis, work), or by "
        "its first bytes.",
        "GOWA.elf, SHA-256 %s: its windows of 64 bytes at every 32nd offset, those with more than 8 different bytes, "
        "were looked for at every offset of every file. In the files this port made (the exe, the Kit's own files, "
        "README, licenses): %s; a run of %d bytes, or %d bytes in one file, would have stopped the package. In the "
        "makers' binaries (the Python, LLVM, the DLLs beside the exe): %s. Those are tables and strings of libraries the "
        "game uses too; their limits are a run of %d bytes or %d bytes in one file."
        % (found["elf_sha"], runs(found["ours"]), ELF_RUN_MAX, ELF_FILE_MAX, runs(found["theirs"]), THEIR_RUN_MAX,
           THEIR_FILE_MAX),
        "Lifted code: at most %d lines with \"ctx->gpr[\" in a file. Lifted code has thousands; the limit is %d."
        % (found["marks"], check_repo.LIFTED_MAX),
        "PS3 keys: none in the %d files this port made. The Python, LLVM and the DLLs beside the exe are their makers' "
        "files as they ship them." % found["keyed"],
        "This PC: no path of it, Windows user name, git name or e-mail in any file but the licenses.",
        "Imports: every program and library finds what it imports beside it or in System32.",
        "kit\\ is the Kit its kit-id.txt names, %s, before and after the build below." % kit_id,
        "The Kit builds: its own Python ran kit-build on this tree's GOWA.elf, into a folder named with accented "
        "letters, in %.0f s. ascension_game.dll has SHA-256 "
        "%s; no path or time goes into it, so a player's build of it should be this same file." % (secs, dll_sha)]
    lines = ["Ascension-R %s Kit: what was looked at before it was zipped (gowa.py package kit)%s"
             % (version, ", a TEST PACKAGE" if test else ""), "",
             "%d files, %.1f MB unpacked." % (found["files"], found["bytes"] / 1048576.0), ""]
    for p in points:
        lines += textwrap.wrap(p, 116, initial_indent="- ", subsequent_indent="  ", break_long_words=False,
                               break_on_hyphens=False)
    return "\n".join(lines) + "\n"


def kit_build_check(kit):
    """The Kit as it is packaged, run as the launcher runs it: its own Python, kit-build, this tree's GOWA.elf, into
    logs/kit-check. Returns (seconds, the DLL, its map); the map, the same on every PC, reads the Kit's crash reports.

    The build goes into a folder named with accented letters, as a player's does when their Windows user name has
    them (it is in their AppData\\Local): two releases' Kits stopped there (issues #32 and #41) after this check had
    passed in plain letters. It shows where the code page is not UTF-8, as on this PC (cp1252): the Kit's Python
    writes text in the code page unless it is told otherwise.

    The Kit itself runs from a folder with [ and ] in its name, a junction to it: a player's "God of War
    [BCES01741]" made glob find none of the Kit's native sources and the DLL did not link (issue #82)."""
    import time
    root = os.path.join(ROOT, "logs", "kit-check")
    link = os.path.join(root, "Ascension-R [kit]")

    def unlink_kit():
        if os.path.isjunction(link):
            os.rmdir(link)   # the junction itself, not the Kit it points to

    unlink_kit()
    shutil.rmtree(root, ignore_errors=True)
    os.makedirs(root)
    subprocess.run(["cmd", "/c", "mklink", "/J", link, kit], check=True, stdout=subprocess.DEVNULL)
    kit = link
    out = os.path.join(root, "Usuário é [x]", "game-code")
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith(("GOWA_", "PYTHON"))}
    env.update(GOWA_WORK=os.path.join(out, "work"), GOWA_ELF=need_elf())
    cmd = [os.path.join(kit, "python", "python.exe"), "-E", "-s", "-B", "-X", "utf8", os.path.join(kit, "scripts", "gowa.py"),
           "kit-build", "--out", out, "--keep-work"]
    say("the Kit as packaged builds the game's DLL, as the launcher has it do (about ten minutes)")
    t0 = time.monotonic()
    try:
        p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8",
                             errors="replace", env=env, cwd=kit,
                             creationflags=getattr(subprocess, "BELOW_NORMAL_PRIORITY_CLASS", 0))
        err, done, shown, last = "", False, -1, ""
        for line in p.stdout:
            if line.startswith("@progress"):
                f = line.split(None, 3)
                if int(f[1]) // 100 > shown:
                    shown = int(f[1]) // 100
                    say("  %3d%%  %s" % (int(f[1]) // 10, f[3].strip() if len(f) > 3 else ""))
            elif line.startswith("@error "):
                err = line[7:].strip()
            elif line.startswith("@done"):
                done = True
            elif line.strip():
                last = line.strip()
        p.wait()
    finally:
        unlink_kit()
    if not done:
        die("the Kit does not build the game's DLL: %s (%s)" % (err or "it stopped (%d): %s" % (p.returncode, last),
                                                                  os.path.join(out, "build.log")))
    mapf = os.path.join(out, "ascension_game.map")
    shutil.copyfile(os.path.join(out, "work", "build-module", "ascension_game.map"), mapf)
    shutil.rmtree(os.path.join(out, "work"), ignore_errors=True)
    return time.monotonic() - t0, os.path.join(out, MODULE_DLL), mapf


def fsr1_license():
    with open(os.path.join(PS3RECOMP, "third_party", "fidelityfx_fsr1", "ffx_a.h"), encoding="utf-8", errors="replace") as f:
        lines = f.read().splitlines()
    a = next(i for i, l in enumerate(lines) if "Copyright (c) 2021 Advanced Micro Devices" in l)
    b = next(i for i in range(a, len(lines)) if lines[i].rstrip().endswith("THE SOFTWARE."))
    return "\n".join(l.lstrip("/ ").rstrip() for l in lines[a:b + 1]) + "\n"


def release_text(src, release, version, llvm=""):
    """A file of packaging/ with what depends on the release and the version filled in. The Kit's own lines (KIT_TEXT)
    go in for the Kit and out for the Prebuilt; llvm is the Kit's LLVM version."""
    with open(os.path.join(ROOT, "packaging", src), encoding="utf-8") as f:
        text = f.read()
    for key, value in KIT_TEXT.items():
        text = text.replace(key, value if release == "kit" else "")
    for key, value in (("@VERSION@", version), ("@FFMPEG_VERSION@", FFMPEG_VERSION), ("@SDL3_VERSION@", SDL3_VERSION),
                       ("@STREAMLINE_VERSION@", STREAMLINE_VERSION),
                       ("@RELEASE@", RELEASES[release]["name"]),
                       ("@LICENSE@", RELEASES[release]["license"]), ("@KIT_PYTHON@", KIT_PYTHON), ("@KIT_LLVM@", llvm)):
        text = text.replace(key, value)
    return text


LINUX_SCRIPT = "Ascension-R-linux.sh"


def cmd_package(args):
    """One zip for players, and beside it what reading their crash reports will take. Nothing is uploaded.

    The Kit's exe is build-kit's (PORT_GAME_MODULE: the game's code out of it), with kit\\ beside it (kit-tree). Every
    file of it is looked at for the game (package_audit), and the Kit as packaged builds the game's DLL from this tree's
    GOWA.elf (kit_build_check) before it is zipped; audit.txt beside the zip says what was looked for and found."""
    import check_repo  # noqa: E402  (scripts/check_repo.py)
    import community_node  # noqa: E402  (scripts/community_node.py)
    global BUILD
    kit = args.release == "kit"
    if kit:
        BUILD = os.path.join(ROOT, KIT_BUILD_DIR)
    with open(os.path.join(ROOT, "port", "version.h"), encoding="utf-8") as f:
        version = re.search(r'#define\s+AR_VERSION\s+"([^"]+)"', f.read()).group(1)
    version_dir = os.path.join(DIST, version)
    out = os.path.join(DIST, "test", args.release) if args.test else os.path.join(version_dir, args.release)
    if args.test:
        shutil.rmtree(out, ignore_errors=True)
        if os.path.exists(out):   # a file in it open, or a shell in it: what is left would go into the zip
            die("%s could not be emptied: is something in it open?" % out)
    else:
        # Before the releases had names, a version's zip sat right in its folder.
        if os.path.exists(out) or (os.path.isdir(version_dir) and any(f.endswith("-win64.zip") for f in os.listdir(version_dir))):
            die("%s exists: a version is packaged once, so change version.h" % out)
        problems = release_tree_problems()
        if problems:
            die("not a release tree:\n  " + "\n  ".join(problems))
    ff = os.path.join(FFMPEG_HOME, FFMPEG_VERSION)
    dxc, fsr = find_dxc_redist(), find_fsr()
    if not all(os.path.isfile(os.path.join(ff, d)) for _, d in FFMPEG_DLLS):
        die("no release FFmpeg; run `gowa.py ffmpeg`")
    if not dxc or not fsr:
        die("this takes the Windows SDK's Redist\\D3D\\x64 and an FSR SDK in ../fsr-sdk")
    sl = find_streamline()
    if not sl:
        die("this takes Streamline %s's signed DLLs in ../streamline-sdk/v%s/bin/x64 (NVIDIA-RTX/Streamline's "
            "streamline-sdk-v%s.zip, unpacked)" % (STREAMLINE_VERSION, STREAMLINE_VERSION, STREAMLINE_VERSION))
    sdl3 = find_sdl3()
    if not sdl3:
        die("this takes SDL3 %s in ../sdl3 (libsdl-org/SDL's SDL3-devel-%s-VC.zip, unpacked)" % (SDL3_VERSION, SDL3_VERSION))
    if cmd_build(argparse.Namespace(fresh=False, config="Release", no_spu=False, spu_lines=False, jobcap=False,
                                    spu_approx=False, define=["PORT_GAME_MODULE=ON"] if kit else [], jobs=args.jobs)):
        die("the build failed")
    check_release_build(kit)

    name = "Ascension-R-%s-%s" % (version, args.release)
    stage = os.path.join(out, name)
    lic = os.path.join(stage, "licenses")
    os.makedirs(lic)
    files = [(BUILD, f) for f in ("Ascension-R.exe",) + VC_DLLS] + [(fsr, f) for f in FSR_DLLS]
    files += [(dxc, f) for f in DXC_DLLS] + [(ff, d) for _, d in FFMPEG_DLLS] + [(os.path.join(sdl3, "lib", "x64"), "SDL3.dll")]
    files += [(sl, f) for f in STREAMLINE_DLLS]
    for folder, f in files:
        shutil.copy2(os.path.join(folder, f), stage)
    # RecompLauncher sets the game up and shows its settings from this file, beside the program (recomplauncher.com/sdk)
    shutil.copy2(os.path.join(ROOT, "recomplauncher.json"), stage)
    # Linux: the script that sets this up with Proton, and the menu entry's icon (packaging/linux)
    linux = os.path.join(stage, "linux")
    os.makedirs(linux)
    with open(os.path.join(ROOT, "packaging", "linux", LINUX_SCRIPT), "rb") as f:
        script = f.read().replace(b"\r\n", b"\n")   # bash takes no CRLF, whatever git checked out
    for to in (linux, out):   # beside the zip too: the release has it as a file of its own
        with open(os.path.join(to, LINUX_SCRIPT), "wb") as f:
            f.write(script)
    shutil.copyfile(os.path.join(ROOT, "docs", "images", "icon.png"), os.path.join(linux, "icon.png"))
    sdk = os.path.dirname(os.path.dirname(os.path.dirname(fsr)))
    third = os.path.join(PS3RECOMP, "third_party")
    for src, to in ((os.path.join(ROOT, "LICENSE"), "Ascension-R.txt"),
                    (os.path.join(PS3RECOMP, "LICENSE"), "ps3recomp.txt"),
                    (os.path.join(sdk, "docs", "license.md"), "AMD-FidelityFX-SDK.txt"),
                    (os.path.join(third, "smaa", "LICENSE.txt"), "SMAA.txt"),
                    (os.path.join(third, "zstd", "LICENSE"), "Zstandard.txt"),
                    (os.path.join(third, "streamline", "license.txt"), "NVIDIA-Streamline.txt"),
                    (os.path.join(third, "streamline", "3rd-party-licenses.md"), "NVIDIA-Streamline-third-party.txt"),
                    (os.path.join(third, "antilag2", "LICENSE.txt"), "AMD-Anti-Lag-2.txt"),
                    (os.path.join(ROOT, "third_party", "zlib", "LICENSE"), "zlib.txt"),
                    (os.path.join(ROOT, "third_party", "silkscreen", "OFL.txt"), "Silkscreen.txt"),
                    (os.path.join(ff, "COPYING.LGPLv2.1"), "FFmpeg-LGPL-2.1.txt"),
                    (os.path.join(sdl3, "LICENSE.txt"), "SDL3.txt"),
                    (os.path.join(ff, "FFmpeg-build.txt"), "FFmpeg-build.txt"),
                    (os.path.join(ROOT, "packaging", "NVIDIA-DLSS.txt"), "NVIDIA-DLSS.txt")):
        shutil.copyfile(src, os.path.join(lic, to))
    with open(os.path.join(lic, "AMD-FSR1.txt"), "w", encoding="utf-8") as f:
        f.write(fsr1_license())
    llvm = ("", "")
    if kit:
        kit_dir = os.path.join(stage, "kit")
        cmd_kit_tree(argparse.Namespace(out=kit_dir, replace=False))
        # the mod tools with the Kit's Python (scripts/modtools.py; docs/MODDING.md)
        shutil.copy2(os.path.join(ROOT, "packaging", "modtools.bat"), stage)
        # a community node of the multiplayer: with the Kit's Python here, and as one file beside the zip
        shutil.copy2(os.path.join(ROOT, "packaging", "community-node.bat"), stage)
        community_node.write(os.path.join(out, community_node.NAME))
        shutil.copyfile(os.path.join(kit_dir, "python", "LICENSE.txt"), os.path.join(lic, "Python.txt"))
        for part in KIT_LLVM_LICENSES:
            src = os.path.join(kit_dir, "llvm", "LICENSE-%s.TXT" % part)
            if not os.path.isfile(src):
                die("the Kit has no license text of %s: kit-tree says where it goes" % part)
            shutil.copyfile(src, os.path.join(lic, "LLVM.txt" if part == "llvm" else "LLVM-%s.txt" % part))
        llvm = llvm_version(os.path.join(kit_dir, "llvm", "bin"))
    for src, to in (("README.txt", stage), ("THIRD-PARTY.txt", lic)):
        with open(os.path.join(to, src), "w", encoding="utf-8") as f:
            f.write(release_text(src, args.release, version, llvm[0]))

    env = toolchain_env()
    say("looking at what the programs import and for this PC in the files")
    problems = release_problems(stage, env)
    if kit:
        found, more = package_audit(stage)
        problems += more
    else:
        say("looking for PS3 keys in the exe")
        with open(os.path.join(stage, "Ascension-R.exe"), "rb") as f:
            if check_repo.has_key(f.read()):
                problems.append("Ascension-R.exe holds a PS3 key")
    if problems:
        die("not packaged:\n  " + "\n  ".join(problems))
    if kit:
        kit_id = open(os.path.join(kit_dir, KIT_ID), encoding="ascii").read().strip()
        secs, dll, dll_map = kit_build_check(kit_dir)
        for folder, dirs, _ in os.walk(kit_dir):   # what the check's tools wrote; a player's are written on the first build
            if "__pycache__" in dirs:
                shutil.rmtree(os.path.join(folder, "__pycache__"))
                dirs.remove("__pycache__")
        if kit_digest(kit_dir) != kit_id:
            die("kit\\ changed while it built the game's DLL")
        theirs = [os.path.join(kit_dir, "llvm", "bin", t) for t in ("clang-cl.exe", "lld-link.exe")]

    zip_path = os.path.join(out, name + "-win64.zip")
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for folder, _, names in os.walk(stage):
            for f in sorted(names):
                p = os.path.join(folder, f)
                z.write(p, os.path.relpath(p, out).replace("\\", "/"))
    shutil.copy2(os.path.join(BUILD, "Ascension-R.map"), out)
    if kit:
        shutil.copy2(dll_map, out)
    shutil.copy2(os.path.join(FFMPEG_HOME, FFMPEG_TARBALL), out)
    clang = subprocess.run([shutil.which("clang-cl", path=env.get("PATH")), "--version"], stdout=subprocess.PIPE, text=True).stdout
    info = ["Ascension-R %s %s" % (version, RELEASES[args.release]["name"]) + ("  TEST PACKAGE, not for release" if args.test else ""),
            "port      " + git_text(ROOT, "rev-parse", "HEAD"),
            "ps3recomp " + git_text(PS3RECOMP, "rev-parse", "HEAD"),
            "exe SHA-256 " + sha256(os.path.join(stage, "Ascension-R.exe")),
            "zip SHA-256 " + sha256(zip_path),
            "compiler  " + clang.splitlines()[0],
            "FSR SDK   " + os.path.basename(sdk),
            "DXC       " + dxc,
            "FFmpeg    " + FFMPEG_VERSION,
            "SDL3      %s, SDL3-devel-%s-VC.zip SHA-256 %s" % (SDL3_VERSION, SDL3_VERSION, SDL3_ZIP_SHA256),
            "Streamline %s, streamline-sdk-v%s.zip SHA-256 %s" % (STREAMLINE_VERSION, STREAMLINE_VERSION,
                                                                 STREAMLINE_ZIP_SHA256)]
    if kit:
        info += ["kit       " + kit_id,
                 "Python    %s, python.org's embeddable package, zip SHA-256 %s" % (KIT_PYTHON, KIT_PYTHON_SHA256),
                 "LLVM      %s (llvm-project %s)" % llvm,
                 "          clang-cl.exe SHA-256 %s, lld-link.exe SHA-256 %s" % tuple(sha256(t) for t in theirs),
                 "kit-build %.0f s here; ascension_game.dll SHA-256 %s, ascension_game.map beside this file" % (secs, sha256(dll))]
    with open(os.path.join(out, "build-info.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(info) + "\n")
    if kit:
        with open(os.path.join(out, "audit.txt"), "w", encoding="utf-8") as f:
            f.write(audit_text(version, args.test, found, kit_id, secs, sha256(dll)))
    unpacked = sum(os.path.getsize(os.path.join(d, f)) for d, _, ns in os.walk(stage) for f in ns)
    shutil.rmtree(stage)
    say("%s: %.1f MB, %.1f MB unpacked" % (zip_path, os.path.getsize(zip_path) / 1048576.0, unpacked / 1048576.0))
    return 0


# ---------------------------------------------------------------------------
# The game's DLL the way the Kit builds it on a player's PC
# ---------------------------------------------------------------------------

KIT_DIR = os.path.join(ROOT, "port", "kit")
# The Visual C++ the code is compiled as. clang-cl takes the installed one's version when it finds one, 19.33 when it
# does not; one fixed version gives the same objects on every PC, and the same as CMake's here.
KIT_MSVC = "19.51.36247"
MODULE_DLL = "ascension_game.dll"
MODULE_DEFINES_SPU = ("SPU_USE_DISPATCH_MT", "SPU_INLINE_MFC_PARAMS", "PS3_GAME_MODULE", "SPU_LS_NO_DIAG", "SPU_FLOAT_RZ_ONLY")


def kit_llvm():
    """The folder with clang-cl.exe and lld-link.exe: the Kit's own (llvm/bin in it), $GOWA_KIT_LLVM, local.json's
    "llvm_bin", $GOWA_LLVM_BIN or ../llvm/bin."""
    for c in (os.path.join(ROOT, "llvm", "bin"), os.environ.get("GOWA_KIT_LLVM"), load_local().get("llvm_bin"),
              os.environ.get("GOWA_LLVM_BIN"), os.path.join(os.path.dirname(ROOT), "llvm", "bin")):
        if c and all(os.path.isfile(os.path.join(c, t)) for t in ("clang-cl.exe", "lld-link.exe")):
            return c
    die("no clang-cl.exe and lld-link.exe: set llvm_bin in local.json")


def glob_in(base, *parts, recursive=False):
    """glob for parts under the folder base taken as it is: a player's folder can have [ and ] in its name ("God of
    War [BCES01741]"), which glob reads as a set of letters and then finds nothing there (issue #82)."""
    return glob.glob(os.path.join(glob.escape(base), *parts), recursive=recursive)


def module_sources(out):
    """(kind, path) of every translation unit of the DLL, in the order CMake has them (PORT_GAME_MODULE)."""
    def listed(*pats):
        names = []
        for p in pats:
            names += glob_in(*p)
        return sorted(os.path.normpath(n) for n in names)

    gen = os.path.join(out, "generated_spu")
    with open(os.path.join(gen, "sources.cmake"), encoding="utf-8") as f:
        generated = [os.path.normpath(p) for p in re.findall(r"\[==\[(.+?)\]==\]", f.read())]
    spu_dir = os.path.join(WORK, "spu")
    # General6's routines are written into the build folder (spu_to_native.py), in the place native/'s copy sorts
    # into; the Kit has no copy.
    names = set(kit_native_sources()) | {"spu_g6_routines.c"}
    native = [os.path.join(out, "native", n) if n == "spu_g6_routines.c" else os.path.normpath(os.path.join(ROOT, "native", n))
              for n in sorted(names)]
    spu = (generated + listed((spu_dir, "wwspm", "*.c"))
           + listed((spu_dir, "jobmods", "*", "spu_recomp.c"), (spu_dir, "jobmods", "jobmods_register.c"))
           + listed((spu_dir, "picfrags", "*", "spu_recomp.c"), (spu_dir, "picfrags", "pic_register.c"))
           + native)
    return ([("c", os.path.join(ROOT, "port", "game_module.c"))]
            + [("ppu", p) for p in listed((RECOMPILED, "*.c"), (RECOMPILED, "*.cpp"))]
            + [("spu", p) for p in spu])


def pgo_flags(pgo):
    """The lifted code's options for profile-guided optimization: "gen" instruments it (the training build of
    "Optimise for this PC"), a .profdata path optimizes it with what the training counted."""
    if not pgo:
        return []
    if pgo == "gen":
        return ["-fprofile-instr-generate"]
    return ["-fprofile-instr-use=" + pgo, "-Wno-profile-instr-unprofiled", "-Wno-profile-instr-out-of-date",
            "-Wno-profile-instr-missing"]


# What the lifted code is built for: "avx2" is AVX2 with FMA3, "avx" a CPU without them (port/kit/avx_only.h).
CPUS = ("avx2", "avx")


def module_flags(kind, src, pgo=None, cpu="avx2"):
    """clang-cl's options for one translation unit: CMake's for the DLL, and no header but the Kit's and clang's own.
    pgo: pgo_flags' for the lifted PPU and SPU code; "gen" also gives game_module.c the profile writer. cpu: one of
    CPUS, for the same code."""
    cxx = src.endswith(".cpp")
    rt = os.path.join(PS3RECOMP, "runtime")
    inc = [RECOMPILED, os.path.join(PS3RECOMP, "include"), os.path.join(rt, "ppu"), os.path.join(rt, "spu"),
           os.path.join(rt, "memory"), os.path.join(rt, "syscalls"), os.path.join(rt, "platform"),
           os.path.join(PS3RECOMP, "libs", "video"), ROOT]
    # No source line under a diagnostic: build.log goes into a player's problem report, and the lifted lines stay out.
    f = ["/nologo", "/X", "-fms-compatibility-version=" + KIT_MSVC, "/clang:-fno-caret-diagnostics", "/TP" if cxx else "/TC",
         "/DWIN32", "/D_WINDOWS"]
    f += (["/EHsc"] if cxx else []) + ["/O2", "/Ob2", "/DNDEBUG", "-std:c++20" if cxx else "/std:c17", "-MD", "-Wall", "-Wextra",
                                       "-Wno-unused-parameter", "-fno-strict-aliasing", "-fwrapv"]
    f += (["/Zc:tlsGuards-"] if cxx else []) + ["/GS-"]
    if kind == "ppu":
        f += ["/w", "/bigobj", "/clang:-ffp-contract=off", "/clang:-mfma" if cpu == "avx2" else "/clang:-mavx", "-DPPU_MM_LEAN",
              "/FI" + os.path.join(KIT_DIR, "prelude.h")]
    elif kind == "spu":
        f += ["-O2", "-msse4.1"] + (["-mavx2", "-mfma"] if cpu == "avx2" else ["-mavx", "-DAVX_ONLY_TOWARD_ZERO"])
        f += ["-ffp-contract=off", "/GS-"] + ["-D" + d for d in MODULE_DEFINES_SPU]
        inc = [os.path.join(rt, "spu")] + inc
        if os.path.basename(src) == "spu_g6_routines.c":   # written into the build folder, away from the headers it shares
            inc.append(os.path.join(ROOT, "native"))
    if kind in ("ppu", "spu"):
        if cpu != "avx2":
            f += ["/FI" + os.path.join(KIT_DIR, "avx_only.h")]
        f += pgo_flags(pgo)
    elif pgo == "gen":
        f += ["/DGOWA_PGO_GEN"]
    return f + ["-I" + d for d in inc] + ["/imsvc" + os.path.join(KIT_DIR, "include")]


def profile_runtime(llvm):
    """clang's profile runtime beside the Kit's clang (lib\\clang\\<version>\\lib\\windows), for the training build."""
    libs = glob_in(os.path.dirname(llvm), "lib", "clang", "*", "lib", "windows", "clang_rt.profile-x86_64.lib")
    if len(libs) != 1:
        die("not one clang_rt.profile-x86_64.lib beside %s: %s" % (llvm, libs))
    return libs[0]


def module_headers_digest(out):
    """One digest of every header a translation unit can see, so an object is made again when one changes."""
    h = hashlib.sha256()
    pats = [(KIT_DIR, "**", "*.h"), (ROOT, "port", "*.h"), (ROOT, "native", "*.h"),
            (RECOMPILED, "*.h"), (WORK, "spu", "**", "*.h"), (out, "generated_spu", "**", "*.h"),
            (PS3RECOMP, "include", "**", "*.h"), (PS3RECOMP, "runtime", "**", "*.h"),
            (PS3RECOMP, "libs", "video", "*.h")]
    for p in sorted(set(n for pat in pats for n in glob_in(*pat, recursive=True))):
        h.update(p.encode())
        with open(p, "rb") as f:
            h.update(hashlib.sha256(f.read()).digest())
    return h.hexdigest()


def peak_mb(proc):
    """A finished process's peak working set and peak commit, in MB."""
    import ctypes
    from ctypes import wintypes

    class PMC(ctypes.Structure):
        _fields_ = [("cb", wintypes.DWORD), ("faults", wintypes.DWORD), ("peak_ws", ctypes.c_size_t), ("ws", ctypes.c_size_t),
                    ("a", ctypes.c_size_t), ("b", ctypes.c_size_t), ("c", ctypes.c_size_t), ("d", ctypes.c_size_t),
                    ("pagefile", ctypes.c_size_t), ("peak_pagefile", ctypes.c_size_t)]
    pmc = PMC()
    pmc.cb = ctypes.sizeof(pmc)
    k = ctypes.windll.kernel32
    k.K32GetProcessMemoryInfo.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD]
    if not k.K32GetProcessMemoryInfo(int(proc._handle), ctypes.byref(pmc), pmc.cb):
        return 0, 0
    return pmc.peak_ws // (1 << 20), pmc.peak_pagefile // (1 << 20)


# The memory one lifter process is given, for free_jobs. At most, a worker of ppu_lifter.py's pool took 101 MB (its
# main process 1.5 GB, whatever the workers) and a spu_lifter.py run 244 MB.
PPU_LIFT_MB = 128
SPU_LIFT_MB = 256


def free_jobs(arg, each_mb):
    """--jobs, or for "auto" as many as the cores and `each_mb` of free memory each allow, with 2 GB left over."""
    if arg != "auto":
        return max(1, int(arg))
    return max(1, min(os.cpu_count() or 1, (bench.free_ram_mb() - 2048) // each_mb))


def module_jobs(arg):
    """--jobs, or as many compiles as the cores and 384 MB of free memory each allow (the most one took was 325 MB)."""
    return free_jobs(arg, 384)


def cmd_module(args):
    """The game's DLL with clang-cl and lld-link alone: port/kit's headers in place of a C runtime's, nothing from Visual
    Studio or the Windows SDK, and the lift's output (`lift`) as it is. Objects made before with the same command,
    source and headers are kept, so a stopped build goes on where it was."""
    import concurrent.futures
    import time
    elf = need_elf()
    if not os.path.isfile(os.path.join(RECOMPILED, "ppu_recomp.h")):
        die("no lifted code in %s; run `lift` first" % RECOMPILED)
    llvm = kit_llvm()
    out = os.path.abspath(args.out or os.path.join(WORK, "build-module"))
    os.makedirs(out, exist_ok=True)
    log = open(os.path.join(out, "module.log"), "a", encoding="utf-8")
    t0 = time.monotonic()
    py = same_python([sys.executable, "-E", "-s"])   # not -I: a tool imports its neighbours from its own folder

    def step(what, cmd, env=None):
        log.write("> %s\n" % " ".join(cmd))
        log.flush()
        r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace", env=env)
        log.write(r.stdout)
        if r.returncode:
            say(r.stdout[-3000:])
            die("%s failed (%s)" % (what, os.path.join(out, "module.log")))

    # --pgo gen: the training build of "Optimise for this PC"; --pgo <.profdata>: optimized with its profile. Phases
    # under a prefix of their own (kit-build: "train_") keep the launcher's bar in order.
    pgo = getattr(args, "pgo", None)
    if pgo and pgo != "gen":
        pgo = os.path.abspath(pgo)   # the compiles run in other folders
        if not os.path.isfile(pgo):
            die("no profile at %s" % pgo)
    pre = getattr(args, "phases", "") or ""
    cpu = getattr(args, "cpu", None) or "avx2"
    pgo_tag = "" if not pgo else ("gen" if pgo == "gen" else "use " + sha256(pgo))
    gen = os.path.join(out, "generated_spu")
    os.makedirs(gen, exist_ok=True)
    if cpu != "avx2":
        say("[module] for a CPU with AVX, without AVX2 and FMA3 (port/kit/avx_only.h)")
    say("[module] the SPU programs inside the game's ELF%s" % (", PGO " + pgo_tag[:16] if pgo else ""))
    PROGRESS.phase(pre + "spu_programs", "Translating the SPU programs" if not pre else "Optimising for this PC: the training copy")
    spu_patches = title_patches_spu_image_file(title_patches(elf))   # the title patches' edits of these programs
    step("build_spu_workloads", py + [os.path.join(TOOLS, "build_spu_workloads.py"), "--lifted", gen,
                                      "--out", os.path.join(gen, "spu_workloads.c"), "--constructor", "--merge-chunks", "--input", elf]
         + (["--insn-patches", spu_patches] if spu_patches else []))
    PROGRESS.part(1, 2)
    os.makedirs(os.path.join(out, "native"), exist_ok=True)
    env = dict(os.environ, GOWA_WORK=WORK, GOWA_ELF=elf)
    step("spu_to_native", py + [os.path.join(ROOT, "scripts", "spu_to_native.py"), os.path.join(ROOT, "scripts", "spu_g6_routines.json"),
                                os.path.join(out, "native", "spu_g6_routines.c")], env)

    srcs = module_sources(out)
    headers = module_headers_digest(out)
    clean = {"SystemRoot": os.environ.get("SystemRoot", r"C:\Windows"), "windir": os.environ.get("windir", r"C:\Windows"),
             "TEMP": os.environ.get("TEMP", out), "TMP": os.environ.get("TMP", out),
             "PATH": llvm + os.pathsep + os.path.join(os.environ.get("SystemRoot", r"C:\Windows"), "System32")}
    clang = os.path.join(llvm, "clang-cl.exe")
    work = []
    for kind, src in srcs:
        rel = os.path.relpath(src, out if src.startswith(out) else (WORK if src.startswith(WORK) else ROOT))
        obj = os.path.join(out, "obj", rel.replace(os.sep, "_") + ".obj")
        cmd = [clang] + module_flags(kind, src, pgo, cpu) + ["/c", src, "/Fo" + obj]
        # A new profile at the same path: compiled again. Without one the stamp is what it was before PGO.
        h = hashlib.sha256((" ".join(cmd) + "\n" + headers + "\n" + (pgo_tag + "\n" if pgo_tag else "")).encode())
        with open(src, "rb") as f:
            h.update(f.read())
        work.append((kind, src, obj, cmd, h.hexdigest()))
    os.makedirs(os.path.join(out, "obj"), exist_ok=True)
    todo = []
    for w in work:
        stamp = w[2] + ".stamp"
        if os.path.isfile(w[2]) and os.path.isfile(stamp) and open(stamp).read() == w[4]:
            continue
        todo.append(w)
    jobs = module_jobs(args.jobs)
    say("[module] %d translation units, %d to compile, %d at a time" % (len(work), len(todo), jobs))
    stats, failed, done = [], [], [0]
    lock = threading.Lock()
    # How far, by the bytes of source compiled: the time a file takes goes more with its size than with the count.
    all_bytes = sum(os.path.getsize(w[1]) for w in work) or 1
    done_bytes = [all_bytes - sum(os.path.getsize(w[1]) for w in todo)]
    what = "Compiling" if not pre else "Optimising for this PC: compiling the training copy"
    PROGRESS.phase(pre + "compile", what)
    PROGRESS.part(done_bytes[0], all_bytes, "%s: %d of %d files" % (what, len(work) - len(todo), len(work)))

    def compile_one(w):
        kind, src, obj, cmd, digest = w
        if failed:
            return
        start = time.monotonic()
        p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=clean, cwd=out)
        text = p.communicate()[0].decode("utf-8", "replace")
        ws, commit = peak_mb(p)
        secs = time.monotonic() - start
        with lock:
            done[0] += 1
            log.write("> %s\n%s" % (" ".join(cmd), text))
            if p.returncode:
                failed.append((src, text))
                return
            open(obj + ".stamp", "w").write(digest)
            stats.append((kind, src, secs, ws, commit))
            done_bytes[0] += os.path.getsize(src)
            PROGRESS.part(done_bytes[0], all_bytes, "%s: %d of %d files" % (what, len(work) - len(todo) + done[0], len(work)))
            if done[0] % 10 == 0 or done[0] == len(todo):
                el = time.monotonic() - t0
                say("[module] %d/%d compiled, %d:%02d" % (done[0], len(todo), el // 60, el % 60))

    # The big ones first, so the last minutes are not one long compile alone.
    todo.sort(key=lambda w: -os.path.getsize(w[1]))
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
        list(ex.map(compile_one, todo))
    if failed:
        src, text = failed[0]
        say(text[-4000:])
        die("%d of %d files did not compile, %s first (%s)" % (len(failed), len(todo), os.path.basename(src), os.path.join(out, "module.log")))

    PROGRESS.phase(pre + "link", "Linking")
    # lld-link /lib is llvm-lib: the same library, one program fewer in the Kit. The training build links clang's
    # profile runtime, which takes the rest of what it needs from ucrtbase.dll and kernel32.dll (port/game_module.c).
    libs = []
    for d in (("kernel32_pgo", "ucrtbase_pgo") if pgo == "gen" else ("kernel32",)):
        lib = os.path.join(out, d + ".lib")   # made each time: a few ms, and an older .def's never stays
        step("lld-link /lib", [os.path.join(llvm, "lld-link.exe"), "/lib", "/nologo", "/machine:x64",
                               "/def:" + os.path.join(KIT_DIR, d + ".def"), "/out:" + lib], clean)
        libs.append(lib)
    if pgo == "gen":
        libs.append(profile_runtime(llvm))
    rsp = os.path.join(out, "objects.rsp")
    with open(rsp, "w", encoding="utf-8") as f:
        f.write("\n".join('"%s"' % w[2] for w in work) + "\n")
    dll = os.path.join(out, MODULE_DLL)
    say("[module] linking")
    # /Brepro: the time stamps are a hash of the DLL, so the same sources give the same file on every PC.
    step("lld-link", [os.path.join(llvm, "lld-link.exe"), "/nologo", "/dll", "/NODEFAULTLIB", "/NOENTRY", "/MANIFEST:NO", "/machine:x64",
                      "/INCREMENTAL:NO", "/Brepro", "/MAP:" + os.path.join(out, "ascension_game.map"), "/OUT:" + dll, "@" + rsp] + libs,
         clean)
    el = time.monotonic() - t0
    if stats:
        cpu = sum(s[2] for s in stats)
        top = max(stats, key=lambda s: s[4])
        say("[module] compile: %.0f s of compiler time; the most memory one took: %d MB (%s)"
            % (cpu, top[4], os.path.basename(top[1])))
        with open(os.path.join(out, "module-stats.tsv"), "w", encoding="utf-8") as f:
            f.write("kind\tsource\tseconds\tpeak_ws_mb\tpeak_commit_mb\n")
            for s in stats:
                f.write("%s\t%s\t%.1f\t%d\t%d\n" % (s[0], os.path.relpath(s[1], ROOT) if s[1].startswith(ROOT) else s[1], s[2], s[3], s[4]))
    say("[module] %s: %.1f MB, %d:%02d" % (dll, os.path.getsize(dll) / 1048576.0, el // 60, el % 60))
    return 0


# ---------------------------------------------------------------------------
# The Kit: its folder (kit-tree) and its build on a player's PC (kit-build)
# ---------------------------------------------------------------------------

# The Kit's Python: python.org's embeddable package of this version, unpacked (local.json's "kit_python", or
# ../python-embed/<version>). Its ._pth makes it ignore any other Python and the environment.
KIT_PYTHON = "3.14.9"
KIT_PYTHON_SHA256 = "3c01d7cfc666f746a6f064f60fb2156ab0ec464d3d738ab796371a46a9bb24a2"   # python-3.14.9-embed-amd64.zip
KIT_PYTHON_PTH = "python314._pth"
# The ps3recomp tools the Kit's build starts. With what they import and start, they are the tools in the Kit.
KIT_TOOLS = ("ppu_loader.py", "extract_spu_images.py", "wrap_spu_elf.py", "spu_lifter.py", "lift_jobmods.py",
             "lift_spu_pic.py", "ppu_lifter.py", "build_spu_workloads.py")
# What of scripts/ the build reads: this script, its three modules, the routines' writer and the lists of the lift;
# and the mods' packer, which the game runs with the Kit's Python (port/mods.h).
KIT_SCRIPTS = ("gowa.py", "bench.py", "frames.py", "gametext.py", "modpack.py", "modtools.py", "hdtextures.py",
               "spu_to_native.py", "jobmods_extra.json",
               "ppu_hooks.json", "spu_g6_routines.json", "spu_native_hooks.json", "spu_pic_pieces.json",
               "title_patches.json")
# What the game itself runs with the Kit's Python while it plays, beside the build: the multiplayer's node
# (port/multiplayer.cpp) with what it imports, and our TSS blocks. Not in the Kit's id (kit_digest): none of it goes
# into the DLL, so a new node is no reason to build that again.
KIT_PLAY = ("scripts/mp_node.py", "scripts/mp_play.py", "scripts/mp_tss.py", "scripts/mp_sam.py", "scripts/mp_p2p.py",
            "scripts/mp_chat.py", "scripts/mp_crypt.py", "scripts/mp_dht.py", "scripts/mp_reach.py", "scripts/mp_upnp.py",
            "ps3recomp/tools/np_signaling_server.py")
KIT_PLAY_FOLDERS = ("online/tss",)
# The mods' packer and tools (port/mods.cpp, packaging/modtools.bat; `gowa.py text` is gametext.py's): not in the
# Kit's id either. The launcher packs the mods again by itself when one of them changes.
KIT_MODS = ("scripts/gametext.py", "scripts/modpack.py", "scripts/modtools.py", "scripts/hdtextures.py")
# Never in the Kit, whatever names them: what decrypts.
KIT_NEVER = {"sdata_decrypt.h", "edat.c", "edat.h", "pkg_extract.py", "extract_jobmods.py", "check_repo.py"}
KIT_ID = "kit-id.txt"
# Every file the Kit ships, one path a line with /: a Kit unpacked over an older one keeps the older one's files that
# it no longer has, and the build takes from it only what the list names (kit_native_sources).
KIT_FILES = "kit-files.txt"
# LLVM's license texts, from llvm-project at the tag of the clang the Kit takes: local.json's "llvm_license", or
# ../llvm-license/llvmorg-<version>, each as <part>/LICENSE.TXT. The Kit ships clang and lld, which are built on llvm.
KIT_LLVM_LICENSES = ("llvm", "clang", "lld", "compiler-rt")   # compiler-rt: the profile runtime of kit-build --pgo
# The lifted PPU code in this many files whatever the PC, so that every PC compiles the same sources.
KIT_CHUNKS = 96
# Where kit-build leaves the DLL: <the settings' folder>\game-code (port/game_module_host.c).
KIT_INI = "ascension_game.ini"
# What kit-build makes in GOWA_WORK, and so what it removes when the DLL is in place.
KIT_WORK_MADE = ("analysis", "recompiled", "recompiled.new", "spu", "build-module", "build-train", "train", "lifted.txt")


def module_abi():
    with open(os.path.join(ROOT, "port", "game_module.h"), encoding="utf-8") as f:
        return int(re.search(r"#define\s+GAME_MODULE_ABI\s+(\d+)", f.read()).group(1))


def kit_files(root=None):
    """The files a Kit shipped (its kit-files.txt, written by kit-tree), as paths under its folder with /; None in a
    source tree, which has no list."""
    p = os.path.join(root or ROOT, KIT_FILES)
    if not os.path.isfile(p):
        return None
    with open(p, encoding="utf-8") as f:
        return set(line.strip() for line in f if line.strip())


def kit_native_sources(root=None):
    """The names of native/spu_*.c the DLL compiles: in a Kit only those it shipped, not an older Kit's left beside
    them by unpacking over it; in a source tree, all."""
    root = root or ROOT
    have = kit_files(root)
    return sorted(os.path.basename(p) for p in glob_in(root, "native", "spu_*.c")
                  if have is None or "native/" + os.path.basename(p) in have)


def kit_extras(root=None):
    """The files in a Kit's folder that it did not ship (an older Kit's, unpacked over it), but for its id, its list
    and the caches Python writes; none in a source tree."""
    root = root or ROOT
    have = kit_files(root)
    if have is None:
        return []
    extra = []
    for d, dirs, names in os.walk(root):
        dirs[:] = [x for x in dirs if x != "__pycache__"]
        for n in names:
            r = os.path.relpath(os.path.join(d, n), root).replace(os.sep, "/")
            if r not in have and r not in (KIT_ID, KIT_FILES):
                extra.append(r)
    return sorted(extra)


def kit_id():
    """The Kit this is: its kit-id.txt (kit-tree), or "dev" in a source tree."""
    p = os.path.join(ROOT, KIT_ID)
    return open(p, encoding="ascii").read().strip() if os.path.isfile(p) else "dev"


class KitProgress(NoProgress):
    """kit-build's progress for the launcher: "@progress <per mille> <seconds left, or -1> <what>" on its own
    stdout, at least once a second. Each phase's share is its time on a Ryzen 5 4600H, 12 threads (the lifts 12 and 7
    at a time), the compiling's scaled by the compiles at a time. The PPU lift and the compiling say how far they are;
    through the phases whose tools say nothing, the bar moves by the time the phase is expected to take on this PC (the
    phases before it tell how fast it is), up to 90% of it. The time left comes from how fast the last minute and a half
    went."""
    ORDER = ("check", "analyze", "lift_ppu", "lift_spu", "spu_programs", "compile", "link")
    SECONDS = {"check": 1.0, "analyze": 2.0, "lift_ppu": 72.0, "lift_spu": 31.0, "spu_programs": 14.0, "compile": 1600.0,
               "link": 2.0}
    QUIET = ("check", "analyze", "lift_spu", "spu_programs", "link", "train_spu_programs", "train_link", "merge")
    # "Optimise for this PC": the training copy built, played and its profile merged, between the lift and the build.
    # The instrumented compile takes ~1.2 times the other's; the training run says how far it is itself.
    PGO_ORDER = ("check", "analyze", "lift_ppu", "lift_spu", "train_spu_programs", "train_compile", "train_link", "train",
                 "merge", "spu_programs", "compile", "link")
    PGO_SECONDS = {"train_spu_programs": 14.0, "train_compile": 1900.0, "train_link": 3.0, "train": 440.0, "merge": 6.0}
    LIFTED = re.compile(r"lifted (\d+)/(\d+) functions")
    WROTE = re.compile(r"wrote ppu_recomp_(\d+)\.c")
    listens = True

    def __init__(self, report, jobs, chunks, pgo=False):
        import collections
        import threading
        import time
        self.report, self.chunks = report, chunks
        self.ORDER = self.PGO_ORDER if pgo else KitProgress.ORDER   # an instance's own, for phase()
        self.w = dict(self.SECONDS, **(self.PGO_SECONDS if pgo else {}))
        self.w["compile"] /= max(1, jobs)
        if pgo:
            self.w["train_compile"] /= max(1, jobs)
        self.total = sum(self.w.values())
        self.cur, self.base, self.part_frac, self.text = "check", 0.0, 0.0, ""
        self.t0 = self.phase_t = time.monotonic()
        self.done_w = self.done_t = 0.0   # the phases run to their end: their shares and the time they took
        self.shown, self.last, self.closed = 0.0, 0.0, False
        self.samples = collections.deque()
        self.lock = threading.RLock()
        threading.Thread(target=self.tick, daemon=True).start()

    def no_training(self):
        """"Optimise for this PC" with the profile of an earlier build: its phases are not on the bar."""
        with self.lock:
            self.ORDER = KitProgress.ORDER
            self.w = {n: self.w[n] for n in self.ORDER}
            self.total = sum(self.w.values())
            self.base = sum(self.w[n] for n in self.ORDER[:self.ORDER.index(self.cur)])

    def tick(self):
        import time
        while not self.closed:
            time.sleep(1.0)
            self.emit(True)

    def phase(self, name, text):
        import time
        with self.lock:
            now = time.monotonic()
            say("[kit-build] %s at %.0f s" % (name, now - self.t0))   # the phases' times, in the log
            if self.ORDER.index(name) == self.ORDER.index(self.cur) + 1:   # one after the other: a measure of this PC
                self.done_w += self.w[self.cur]
                self.done_t += now - self.phase_t
            self.cur, self.part_frac, self.text, self.phase_t = name, 0.0, text, now
            self.base = sum(self.w[n] for n in self.ORDER[:self.ORDER.index(name)])
            self.emit(True)

    def part(self, done, total, text=None):
        with self.lock:
            self.part_frac = max(self.part_frac, min(1.0, float(done) / total) if total else 0.0)
            if text:
                self.text = text
            self.emit(False)

    def tool_line(self, line):
        if self.cur != "lift_ppu":
            return
        m = self.LIFTED.search(line)
        if m:   # the lifting is about a quarter of the phase, the writing the rest
            n, total = int(m.group(1)), int(m.group(2))
            self.part(n, 4 * total)   # the line keeps its words: with counts and the time left it is too long
            return
        m = self.WROTE.search(line)
        if m:
            k = int(m.group(1)) + 1
            self.part(self.chunks + 3 * k, 4 * self.chunks)

    def emit(self, force):
        import time
        with self.lock:
            now = time.monotonic()
            if self.closed or (not force and now - self.last < 0.5):
                return
            self.last = now
            part = self.part_frac
            if self.cur in self.QUIET:
                speed = self.done_t / self.done_w if self.done_w >= 50 else 1.0
                part = max(part, min(0.9, (now - self.phase_t) / max(1.0, self.w[self.cur] * speed)))
            frac = min(1.0, (self.base + self.w[self.cur] * part) / self.total)
            self.shown = frac = max(self.shown, frac)
            self.samples.append((now, frac))
            while len(self.samples) > 2 and now - self.samples[1][0] >= 90:
                self.samples.popleft()
            t, f = self.samples[0]
            left = int((1.0 - frac) * (now - t) / (frac - f)) if now - t >= 15 and frac - f > 0.003 else -1
            self.say("@progress %d %d %s" % (int(frac * 1000), left, self.text))

    def say(self, line, last=False):
        with self.lock:
            if self.closed:
                return
            self.closed = last
            self.report.write(line + "\n")
            self.report.flush()


def cmd_kit_build(args):
    """The Kit's step on a player's PC, which the launcher runs: GOWA_ELF checked against the build this port was made
    from, analyzed and lifted into GOWA_WORK, the DLL compiled and linked there (`module`), then put into --out with
    what it was made from (ascension_game.ini), and what it made in GOWA_WORK removed. A stopped build goes on from the
    lift it finished and the objects it made. For the launcher it writes only "@" lines; the rest goes to build.log
    in --out."""
    import time
    global PROGRESS
    t0 = time.monotonic()
    out = os.path.abspath(args.out)
    if not os.environ.get("GOWA_WORK") or not os.path.normcase(WORK).startswith(os.path.normcase(out) + os.sep):
        die("GOWA_WORK must be a folder inside --out")   # what it removes at the end is under it
    os.makedirs(out, exist_ok=True)
    report = os.fdopen(os.dup(1), "w", encoding="utf-8", errors="replace")
    sys.stdout.flush()
    sys.stderr.flush()
    fd = os.open(os.path.join(out, "build.log"), os.O_WRONLY | os.O_CREAT | os.O_TRUNC | getattr(os, "O_BINARY", 0))
    os.dup2(fd, 1)
    os.dup2(fd, 2)
    os.close(fd)
    jobs = module_jobs(args.jobs)
    PROGRESS = KitProgress(report, jobs, KIT_CHUNKS, pgo=getattr(args, "pgo", False))
    say("kit-build %s: Python %s, %d cores, %d MB free, %d compiles at a time, for %s\nwork %s\nout  %s"
        % (datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S"), platform.python_version(), os.cpu_count() or 0,
           bench.free_ram_mb(), jobs, args.cpu, WORK, out))
    try:
        rc = kit_build(out, jobs, args, t0)
    except SystemExit as e:
        rc = e.code if isinstance(e.code, int) else 1
        if rc:
            PROGRESS.say("@error " + (LAST_ERROR[0] if LAST_ERROR else "stopped"), True)
    except BaseException as e:   # what nobody foresaw, said in one line, with its trace in the log
        import traceback
        traceback.print_exc()
        PROGRESS.say("@error %s: %s" % (type(e).__name__, e), True)
        rc = 1
    sys.stdout.flush()
    return rc


def kit_module(mod, jobs, profile, note, cpu):
    """The DLL a player plays with, from the training's profile when there is one: what ascension_game.ini says of the
    profile. The code clang makes of it is another on every PC, so a build with it can stop where the normal one never
    does (issue #117): then the DLL is built without, as when the training itself fails."""
    try:
        cmd_module(argparse.Namespace(out=mod, jobs=str(jobs), pgo=profile, cpu=cpu))
        return note
    except SystemExit:
        if not profile:
            raise
        why = LAST_ERROR[0] if LAST_ERROR else "stopped"
        say("[pgo] with the profile: %s; built again without one" % why)
    cmd_module(argparse.Namespace(out=mod, jobs=str(jobs), pgo=None, cpu=cpu))
    return "none (with the profile: %s)" % why.splitlines()[0]


def put_on_disk(src, to):
    """src copied to `to`, on the disk itself before it takes that name: (its size, its SHA-256). A PC that stopped
    right after a build kept the names of what Windows had not written yet, with zeros in the files (issue #93)."""
    h, size = hashlib.sha256(), 0
    with open(src, "rb") as f, open(to + ".new", "wb") as g:
        while True:
            b = f.read(1 << 20)
            if not b:
                break
            h.update(b)
            size += len(b)
            g.write(b)
        g.flush()
        os.fsync(g.fileno())
    os.replace(to + ".new", to)
    return size, h.hexdigest()


def kit_build(out, jobs, args, t0):
    import time
    PROGRESS.phase("check", "Checking the game")
    elf = game_elf()
    if not os.path.isfile(elf):
        die("no GOWA.elf: %s" % elf)
    if sha256(elf) != GAME_ELF_SHA256:
        die("not the GOWA.elf of 1.12: %s" % elf)
    extra = kit_extras()
    if extra:   # an older Kit's, unpacked over this one: kit_native_sources leaves its sources out
        say("%d file(s) in the Kit's folder are not this Kit's (an older one unpacked over it?), and are left out of "
            "what it compiles:\n  %s" % (len(extra), "\n  ".join(extra[:20]) + ("\n  ..." if len(extra) > 20 else "")))
    made = sum(os.path.getsize(os.path.join(d, f)) for d, _, fs in os.walk(WORK) for f in fs) if os.path.isdir(WORK) else 0
    # The training copy of "Optimise for this PC" makes a second build folder, as large as the first.
    pgo_want = bool(getattr(args, "pgo", False))
    profile, pgo_note, reused_pgo = None, "off", False
    if pgo_want and not getattr(args, "fresh_pgo", False):
        profile, pgo_note = kit_pgo_cached(out, args.cpu, module_abi())
        reused_pgo = profile is not None
        if reused_pgo:
            PROGRESS.no_training()
    need = (3072 << 20) if (pgo_want and not reused_pgo) else (1536 << 20)
    need, free = max(256 << 20, need - made), shutil.disk_usage(out).free
    if free < need:
        die("needs %.1f GB free on %s, has %.1f GB" % (need / 2.0**30, os.path.splitdrive(out)[0] or out, free / 2.0**30))
    os.makedirs(WORK, exist_ok=True)
    kit, abi = kit_id(), module_abi()
    stamp = os.path.join(WORK, "lifted.txt")
    lifted = "elf %s\nkit %s\n" % (GAME_ELF_SHA256, kit)
    if os.path.isfile(stamp) and open(stamp, encoding="ascii").read() == lifted:
        say("lifted before (%s): on to the compiling" % stamp)
    else:
        cmd_analyze(argparse.Namespace())
        cmd_lift(argparse.Namespace(no_missed=True, jobmods_only=False, jobs="auto", chunks=str(KIT_CHUNKS), lazy_flags="on",
                                    dead_saves="off"))
        with open(stamp, "w", encoding="ascii") as f:
            f.write(lifted)
    mod = os.path.join(WORK, "build-module")
    if pgo_want:
        if reused_pgo:
            say("[pgo] reusing cached profile %s (%s)" % (profile, pgo_note))
        else:
            profile, pgo_note = kit_pgo_profile(out, jobs, args.cpu)
    pgo_note = kit_module(mod, jobs, profile, pgo_note, args.cpu)
    if profile and pgo_note.startswith("on ("):
        if not reused_pgo:
            kit_pgo_save(out, profile, args.cpu, abi)
    elif reused_pgo:
        # Cached profile failed to build the DLL (kit_module fell back without it): drop it so the next build retrains.
        for name in (PGO_CACHE, PGO_CACHE_META):
            try:
                os.remove(os.path.join(out, name))
            except OSError:
                pass
    # The DLL first, then what it was made from: the launcher takes the DLL only with that.
    dll = os.path.join(out, MODULE_DLL)
    size, digest = put_on_disk(os.path.join(mod, MODULE_DLL), dll)
    secs = int(time.monotonic() - t0)
    ini = os.path.join(out, KIT_INI)
    with open(ini + ".new", "w", encoding="utf-8", newline="\n") as f:
        f.write("; ascension_game.dll beside this file was built on this PC from the game's GOWA.elf by gowa.py kit-build.\n"
                "; The launcher builds it again when the program or the Kit is another version.\n"
                "abi = %d\nkit = %s\ncpu = %s\nelf = %s\nseconds = %d\npgo = %s\nsize = %d\nsha256 = %s\n"
                % (abi, kit, args.cpu, GAME_ELF_SHA256, secs, pgo_note, size, digest))
        f.flush()
        os.fsync(f.fileno())
    os.replace(ini + ".new", ini)
    if not args.keep_work:
        for name in KIT_WORK_MADE:
            p = os.path.join(WORK, name)
            if name == "train" and not all(junction_off(os.path.join(p, "hdd0", "game", t)) for t in TITLES):
                continue   # never removed through the junction to the player's game
            if os.path.isdir(p):
                shutil.rmtree(p, ignore_errors=True)
            elif os.path.isfile(p):
                os.remove(p)
        try:
            os.rmdir(WORK)
        except OSError:
            pass
    say("built in %d:%02d: %s" % (secs // 60, secs % 60, dll))
    PROGRESS.say("@done %d" % secs, True)
    return 0


# "Optimise for this PC": the training run (docs/notes/2026-11-14-kit-pgo.md). Its route is the one a New Game takes on
# an empty profile, which every player's copy takes alike: the first boot's brightness and screen size (Cross), the
# opening movie (it cannot be skipped on a first boot), the welcome note (Circle), Single Player, Profile 1, a new
# profile (Yes), New Game and Normal (Cross); then the opening level, played with combat buttons alone.
TRAIN_LEVEL = "WAD/PS3_BE/HECABAS.WAD"   # the opening level's first file
TRAIN_PLAY = 180                         # s of it
TRAIN_EXPECTED = 440                     # s a run takes on a Ryzen 5 4600H, for the launcher's bar
TRAIN_TRIES = 2                          # a run that froze or lost its way is made once more, from the start
TRAIN_BTN = {"cross": 0x4000, "circle": 0x2000, "square": 0x8000, "triangle": 0x1000, "r1": 0x0800, "l1": 0x0400}
TRAIN_FIGHT = ("square", "square", "triangle", "square", "circle", "cross", "square", "r1", "triangle", "l1")
# What the logs say on the way. The unlocks are saved as the movie starts, and again just before the welcome note.
TRAIN_MOVIE_OPEN, TRAIN_MOVIE_CLOSE = "[cellVdec] Open(", "[cellVdec] Close("
TRAIN_PREFS = 'name="SaveDataUtil::SaveUnlocksPrefs"'
TRAIN_PROFILE = 'name="SaveDataUtil::CreateSaveProfile"'


class TrainStop(Exception):
    """The training run cannot go on: why."""


class TrainLog:
    """What the training run's logs said so far, read as they grow: how often each mark came, and the flips per second
    of each of GOWA_THREADS' 10 s windows."""

    def __init__(self, paths, marks):
        self.paths, self.marks = paths, marks
        self.pos, self.rest = [0] * len(paths), [b""] * len(paths)
        self.seen, self.flips = dict.fromkeys(marks, 0), []

    def poll(self):
        for i, path in enumerate(self.paths):
            try:
                with open(path, "rb") as f:
                    f.seek(self.pos[i])
                    data = f.read()
            except OSError:
                continue
            self.pos[i] += len(data)
            lines = (self.rest[i] + data).split(b"\n")
            self.rest[i] = lines.pop()
            for raw in lines:
                line = raw.decode("utf-8", "replace")
                for m in self.marks:
                    if m in line:
                        self.seen[m] += 1
                if line.startswith("[threads] t="):
                    f = re.search(r" flips=([\d.]+)/s", line)
                    if f:
                        self.flips.append(float(f.group(1)))
        return self

    def frozen(self):
        """No flips for a minute after there were some, as the bench judges it: the game stopped."""
        return any(self.flips) and len(self.flips) >= 6 and max(self.flips[-6:]) < 0.5


def ini_read(path):
    """section -> {key: value} of an INI as ps3_settings reads it (keys lowercased, quotes taken off)."""
    out, sec = {}, ""
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            lines = f.read().splitlines()
    except OSError:
        return out
    for line in lines:
        s = line.strip()
        if not s or s[0] in ";#":
            continue
        if s.startswith("[") and "]" in s:
            sec = s[1:s.index("]")].strip().lower()
            continue
        if "=" in s:
            k, v = s.split("=", 1)
            v = v.strip()
            if len(v) >= 2 and v[0] == v[-1] == '"':
                v = v[1:-1]
            out.setdefault(sec, {})[k.strip().lower()] = v
    return out


def junction_on(link, target):
    """A junction link -> target (no rights needed on NTFS); whether the game's USRDIR is seen through it."""
    try:
        import _winapi
        _winapi.CreateJunction(target, link)
    except Exception:   # an older Python, or a file system without them: mklink says it its way
        subprocess.run(["cmd", "/c", "mklink", "/J", link, target], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return os.path.isdir(os.path.join(link, "USRDIR"))


def junction_off(link):
    """The junction itself removed, never what it points to (RemoveDirectory takes the link); whether it is gone."""
    if os.path.lexists(link):
        try:
            os.rmdir(link)
        except OSError:
            pass
    return not os.path.lexists(link)


PGO_CACHE = "game.profdata"
PGO_CACHE_META = "game.profdata.json"


def kit_lifter():
    """The tools that write the lifted code, as one digest: with other tools its functions can have another shape, and
    clang leaves out a profile that does not fit without a word (pgo_flags)."""
    h = hashlib.sha256()
    for p in sorted(py_closure([os.path.join(TOOLS, t) for t in KIT_TOOLS], TOOLS), key=os.path.basename):
        with open(p, "rb") as f:
            h.update(os.path.basename(p).encode() + b"\0" + f.read().replace(b"\r\n", b"\n") + b"\0")
    return h.hexdigest()[:16]


def kit_pgo_key(cpu, abi=None, llvm=None):
    """What a cached PGO profile is tied to: the game ELF, CPU target, module ABI, clang version and the lifter. The
    launcher reads the CPU and the ABI, to say how long a build takes (kit_trains)."""
    try:
        clang, lifter = llvm_version(llvm or kit_llvm())[0], kit_lifter()
    except (SystemExit, Exception):
        return None
    return {"elf": GAME_ELF_SHA256, "cpu": cpu, "abi": module_abi() if abi is None else abi, "clang": clang, "lifter": lifter}


def kit_pgo_cached(out, cpu, abi=None, llvm=None):
    """(profile path, ini note) of a valid cached PGO profile in `out`, or (None, None)."""
    prof = os.path.join(out, PGO_CACHE)
    meta_path = os.path.join(out, PGO_CACHE_META)
    if not os.path.isfile(prof) or os.path.getsize(prof) < 4096 or not os.path.isfile(meta_path):
        return None, None
    want = kit_pgo_key(cpu, abi, llvm)
    if want is None:
        return None, None
    try:
        with open(meta_path, encoding="utf-8") as f:
            meta = json.load(f)
        if not isinstance(meta, dict) or any(meta.get(k) != v for k, v in want.items()):
            return None, None
        digest = sha256(prof)
        if meta.get("sha256") != digest:
            return None, None
    except (OSError, ValueError):
        return None, None
    return prof, "on (reused profile %s)" % digest[:12]


def kit_pgo_save(out, src, cpu, abi=None, llvm=None):
    """Save a verified PGO profile beside ascension_game.dll so future updates with the same key can reuse it."""
    want = kit_pgo_key(cpu, abi, llvm)
    if want is None or not os.path.isfile(src) or os.path.getsize(src) < 4096:
        return False
    prof = os.path.join(out, PGO_CACHE)
    meta_path = os.path.join(out, PGO_CACHE_META)
    try:
        _, digest = put_on_disk(src, prof)
        meta = dict(want, sha256=digest)
        with open(meta_path + ".new", "w", encoding="utf-8", newline="\n") as f:
            json.dump(meta, f, sort_keys=True)
            f.write("\n")
            f.flush()
            os.fsync(f.fileno())
        os.replace(meta_path + ".new", meta_path)
        return True
    except OSError:
        return False


def kit_pgo_profile(out, jobs, cpu="avx2"):
    """The training copy built (instrumented), played (kit_train) and its counters merged: the profile and what
    ascension_game.ini says of it, or (None, why not), and the build goes on without one."""
    import time
    t0 = time.monotonic()
    train = os.path.join(WORK, "train")
    try:
        mod = os.path.join(WORK, "build-train")
        cmd_module(argparse.Namespace(out=mod, jobs=str(jobs), pgo="gen", phases="train_", cpu=cpu))
        raw, why = kit_train(out, os.path.join(mod, MODULE_DLL), train)
        if not raw:
            say("[pgo] no profile: %s; the build goes on without one" % why)
            return None, "none (%s)" % why
        PROGRESS.phase("merge", "Optimising for this PC: what it learned")
        prof = os.path.join(train, "game.profdata")
        r = subprocess.run([os.path.join(kit_llvm(), "llvm-profdata.exe"), "merge", "-o", prof, raw],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
        say(r.stdout[-2000:])
        if r.returncode or not os.path.isfile(prof) or os.path.getsize(prof) < 4096:
            say("[pgo] the profile did not merge; the build goes on without one")
            return None, "none (the profile did not merge)"
        secs = time.monotonic() - t0
        say("[pgo] profile %s: %.1f MB, after %d s" % (prof, os.path.getsize(prof) / 1048576.0, secs))
        return prof, "on (trained in %d s, profile %s)" % (secs, sha256(prof)[:12])
    except (SystemExit, Exception) as e:   # whatever stopped it, the player still gets a game
        if isinstance(e, SystemExit):
            why = LAST_ERROR[0] if LAST_ERROR else "stopped"
        else:
            import traceback
            traceback.print_exc()
            why = "%s: %s" % (type(e).__name__, e)
        say("[pgo] %s; the build goes on without a profile" % why)
        return None, "none (%s)" % why


def kit_train(out, dll, train):
    """The training run: the program on the instrumented DLL (GOWA_GAME_MODULE), with a settings file of its own and an
    empty hdd0 whose game folder is a junction to the player's (only read), muted (PS3_MUTE), deaf to the player's pads
    and keyboard (PAD_NO_HOST), and driven through PAD_FILE by what its logs say. The player's settings, shader cache,
    saves and folders are only read. A run that froze or lost its way is made once more, from the start (one of five
    first boots of the training copy stopped on its first frames: docs/notes/2026-11-14-kit-pgo.md). Returns (the raw
    profile, None) or (None, why)."""
    import time
    exe = os.environ.get("GOWA_TRAIN_EXE") or os.path.join(os.path.dirname(ROOT), "Ascension-R.exe")
    src = os.environ.get("GOWA_TRAIN_SETTINGS") or os.path.join(os.path.dirname(out), "ascension-r.ini")
    if not os.path.isfile(exe):
        return None, "no Ascension-R.exe beside the Kit"
    ini = ini_read(src)
    paths = ini.get("paths", {})
    hdd0 = paths.get("hdd0") or os.path.join(os.path.dirname(src), "gamedata", "dev_hdd0")
    # The title the settings' vfs folder holds: its folder in hdd0 is the game (a digital release) or its update (a
    # disc, whose base game the run reads through the same vfs folder).
    title = title_of(os.path.join(paths.get("vfs") or os.path.join(os.path.dirname(src), "vfs"), "PS3_GAME"))
    game = os.path.join(hdd0, "game", title)
    if not os.path.isdir(os.path.join(game, "USRDIR")):
        return None, "the game's folder is not at %s" % game
    cache = ini.get("graphics", {}).get("shader_cache") or os.path.join(os.path.dirname(src), "d3d12_shader_cache.bin")
    PROGRESS.phase("train", "Optimising for this PC: the game plays by itself (leave it open)")
    link = os.path.join(train, "hdd0", "game", title)
    raw = os.path.join(train, "game.profraw")
    t_start, why = time.monotonic(), None
    for attempt in range(1, TRAIN_TRIES + 1):
        if os.path.isdir(train):
            if not junction_off(link):
                return None, "an earlier training's junction could not be removed"
            shutil.rmtree(train, ignore_errors=True)
        os.makedirs(os.path.join(train, "hdd0", "game"))
        os.makedirs(os.path.join(train, "hdd0", "home", "00000001", "savedata"))
        if not junction_on(link, game):
            junction_off(link)
            return None, "no junction to the game's folder could be made here"
        try:
            ok, why = kit_train_run(exe, kit_train_settings(train, ini, cache), dll, train, raw, t_start)
        finally:
            gone = junction_off(link)
        if not gone:
            return None, "the junction %s could not be removed: the training folder stays" % link
        if ok:
            return raw, None
        say("[pgo] training run %d of %d: %s" % (attempt, TRAIN_TRIES, why))
    return None, why


def kit_train_settings(train, ini, cache):
    """The training run's settings: the player's paths, language and patches (their code paths), on the training's
    hdd0, in a 720p window with no frame cap, VSync or frame generation, Kratos taking no damage, and a copy of the
    player's shader cache (the run is killed at its end, which no file of the player's must see)."""
    paths = ini.get("paths", {})
    keep = lambda sec, key, default: ini.get(sec, {}).get(key, default)
    mine = os.path.join(train, "d3d12_shader_cache.bin")
    if os.path.isfile(cache):
        shutil.copyfile(cache, mine)
    elf = os.environ.get("GOWA_ELF") or paths.get("elf", "")   # the launcher's, as it starts the build
    lines = ["[paths]", "elf = " + elf, "vfs = " + paths.get("vfs", ""), "hdd0 = " + os.path.join(train, "hdd0")]
    if paths.get("ffmpeg"):
        lines.append("ffmpeg = " + paths["ffmpeg"])
    lines += ["[display]", "mode = windowed", "window_size = 1280x720", "vsync = off", "frame_cap = off", "show_fps = off",
              "[graphics]", "gpu = " + keep("graphics", "gpu", "discrete"), "render_scale = 1", "scaling = bilinear",
              "sharpening = off", "frame_generation = off", "antialiasing = off",
              "async_shaders = " + keep("graphics", "async_shaders", "2"), "shader_cache = " + mine,
              "[system]", "language = " + keep("system", "language", "auto"), "[cheats]", "damage_taken = 0",
              "[launcher]", "show = off", "[patches]"]
    lines += ["%s = %s" % kv for kv in sorted(ini.get("patches", {}).items())]
    settings = os.path.join(train, "ascension-r.ini")
    with open(settings, "w", encoding="utf-8", newline="\r\n") as f:
        f.write("\n".join(lines) + "\n")
    return settings


def kit_train_run(exe, settings, dll, train, raw, t_start):
    """One run of the training route, to TRAIN_PLAY s of the opening level and a write of the counters after it,
    then the program killed: (True, None), or (False, why)."""
    import time
    pad = os.path.join(train, "pad.txt")
    open(pad, "w").close()
    for name in (raw, raw + ".new"):
        if os.path.isfile(name):
            os.remove(name)
    env = dict(os.environ, GOWA_GAME_MODULE=dll, LLVM_PROFILE_FILE=raw, PAD_FILE=pad, PAD_NO_HOST="1", PS3_MUTE="1",
               GOWA_PRECOMPILE_FIRST="0", GOWA_THREADS="10")
    log_o, log_e = os.path.join(train, "game.log"), os.path.join(train, "game.err")
    log = TrainLog((log_o, log_e), (TRAIN_MOVIE_OPEN, TRAIN_MOVIE_CLOSE, TRAIN_PREFS, TRAIN_PROFILE, TRAIN_LEVEL))
    t0 = time.monotonic()
    p = None

    def t():
        return time.monotonic() - t0

    def press(b, n=10):
        with open(pad, "w") as f:
            f.write("0x%04X %d" % (TRAIN_BTN[b], n))

    def wait(secs):
        end = t() + secs
        while True:
            if p.poll() is not None:
                raise TrainStop("the game ended by itself at %d s (exit code %s)" % (t(), p.returncode))
            if log.poll().frozen():
                raise TrainStop("the game froze at %d s" % t())
            PROGRESS.part(min(time.monotonic() - t_start, TRAIN_EXPECTED - 1), TRAIN_EXPECTED)
            if t() >= end:
                return
            time.sleep(0.5)

    try:
        with open(log_o, "w") as fo, open(log_e, "w") as fe:
            p = subprocess.Popen([exe, "--settings", settings, "--no-launcher"], cwd=os.path.dirname(exe), env=env,
                                 stdout=fo, stderr=fe)
        say("[pgo] training: %s, pid %d" % (exe, p.pid))
        nxt = 12.0   # the first boot's brightness and screen size: Cross until the movie opens
        while not log.seen[TRAIN_MOVIE_OPEN]:
            if t() > 150:
                raise TrainStop("the opening movie did not start")
            if t() >= nxt:
                press("cross")
                nxt = t() + 6
            wait(0.5)
        opened = t()
        while not log.seen[TRAIN_MOVIE_CLOSE]:
            if t() > opened + 300:
                raise TrainStop("the opening movie did not end")
            wait(1)
        closed = t()
        say("[pgo] the opening movie from %d to %d s" % (opened, closed))
        while log.seen[TRAIN_PREFS] < 2 and t() < closed + 20:
            wait(0.5)
        wait(2)
        press("circle")   # the welcome note; Cross does not take it away
        nxt = t() + 6     # Single Player, Profile 1, Yes (a new profile), New Game, Normal
        while not log.seen[TRAIN_LEVEL]:
            if t() > closed + 150:
                raise TrainStop("the menus did not reach the opening level (%s)" %
                                ("a profile was made" if log.seen[TRAIN_PROFILE] else "no profile was made"))
            if t() >= nxt:
                press("cross")
                nxt = t() + 6
            wait(0.5)
        level = t()
        say("[pgo] the opening level at %d s" % level)
        k = 0
        while t() < level + TRAIN_PLAY:
            press(TRAIN_FIGHT[k % len(TRAIN_FIGHT)], 6)
            k += 1
            wait(0.7)
        played = time.time()   # the counters to the end of the play: the next write (every 15 s)
        while not (os.path.isfile(raw) and os.path.getmtime(raw) > played):
            if t() > level + TRAIN_PLAY + 45:
                raise TrainStop("no counters were written after the play")
            wait(0.5)
        say("[pgo] trained: %d s in all, %d s of the level, %.1f MB of counters" %
            (t(), t() - level, os.path.getsize(raw) / 1048576.0))
        return True, None
    except TrainStop as e:
        return False, str(e)
    finally:
        if p is not None and p.poll() is None:
            p.kill()
            try:
                p.wait(30)
            except subprocess.TimeoutExpired:
                pass


def py_closure(entries, folder):
    """The .py files of folder that entries import or name, and those that they import or name, and so on."""
    import ast
    seen, todo = [], list(entries)
    while todo:
        p = todo.pop()
        if p in seen:
            continue
        seen.append(p)
        with open(p, encoding="utf-8") as f:
            tree = ast.parse(f.read(), p)
        for node in ast.walk(tree):
            names = []
            if isinstance(node, ast.Import):
                names = [a.name.split(".")[0] for a in node.names]
            elif isinstance(node, ast.ImportFrom) and node.module and node.level == 0:
                names = [node.module.split(".")[0]]
            elif isinstance(node, ast.Constant) and isinstance(node.value, str) and re.fullmatch(r"[\w.-]+\.py", node.value):
                names = [node.value[:-3]]
            for n in names:
                if os.path.isdir(os.path.join(folder, n)):
                    die("%s imports the package %s: the Kit takes single files" % (p, n))
                f = os.path.join(folder, n + ".py")
                if os.path.isfile(f) and f not in seen:
                    todo.append(f)
    return seen


def kit_headers(mod):
    """Every file of this tree that clang includes for a source of the DLL, for the sources `module` made in mod."""
    import concurrent.futures
    llvm = kit_llvm()
    clang = os.path.join(llvm, "clang-cl.exe")
    resource = os.path.normcase(os.path.join(os.path.dirname(llvm), "lib", "clang"))
    made = [os.path.normcase(p) + os.sep for p in (RECOMPILED, os.path.join(WORK, "spu"), mod)]
    env = {"SystemRoot": os.environ.get("SystemRoot", r"C:\Windows"), "TEMP": os.environ.get("TEMP", mod),
           "TMP": os.environ.get("TMP", mod), "PATH": llvm}

    def includes(ks):
        kind, src = ks
        r = subprocess.run([clang] + module_flags(kind, src) + ["/E", "/showIncludes", src], stdout=subprocess.DEVNULL,
                           stderr=subprocess.PIPE, env=env, cwd=mod)
        if r.returncode:
            die("%s does not preprocess: %s" % (src, r.stderr.decode("utf-8", "replace")[-2000:]))
        return [m.strip() for m in re.findall(r"Note: including file:\s*(.+)", r.stderr.decode("utf-8", "replace"))]

    found = {}
    with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as ex:
        for paths in ex.map(includes, module_sources(mod)):
            for p in paths:
                p = os.path.abspath(os.path.join(mod, p))
                found[os.path.normcase(p)] = p
    keep, root = set(), os.path.normcase(ROOT) + os.sep
    for low, p in found.items():
        if low.startswith(resource) or any(low.startswith(m) for m in made):
            continue   # clang's own, or made from the game
        if not low.startswith(root):
            die("%s is included from outside this tree and clang" % p)
        keep.add(p[len(root):])
    return keep


def cmd_kit_tree(args):
    """The Kit's folder, kit/ beside Ascension-R.exe in the Kit release: python.org's embeddable Python, clang-cl and
    lld-link, and the files of this tree that build the game's DLL from a player's GOWA.elf. Those are found from what
    the build runs: the tools by what they import and start, the headers by what clang includes for every source of the
    DLL that `module` made here. Nothing made from the game, and nothing that decrypts, goes into it."""
    import check_repo  # noqa: E402  (scripts/check_repo.py)
    out = os.path.abspath(args.out)
    if os.path.exists(out):
        if not args.replace:
            die("%s exists (--replace)" % out)
        shutil.rmtree(out)
    mod = os.path.join(WORK, "build-module")
    if not os.path.isfile(os.path.join(mod, "native", "spu_g6_routines.c")):
        die("run `module` first: the Kit's headers are the ones its sources include")
    say("which headers the DLL's sources include")
    rel = set(kit_headers(mod))
    rel |= set(os.path.join("scripts", n) for n in KIT_SCRIPTS)
    rel |= set(os.path.relpath(p, ROOT) for p in py_closure([os.path.join(TOOLS, t) for t in KIT_TOOLS], TOOLS))
    rel.add(os.path.join("port", "game_module.c"))
    rel |= set(os.path.normpath(r) for r in KIT_PLAY)
    for d in KIT_PLAY_FOLDERS:
        rel |= set(os.path.relpath(p, ROOT) for p in glob_in(ROOT, d, "*") if os.path.isfile(p))
    rel |= set(os.path.relpath(p, ROOT) for p in glob_in(KIT_DIR, "**", "*", recursive=True) if os.path.isfile(p))
    rel |= set(os.path.relpath(p, ROOT) for p in glob_in(ROOT, "native", "spu_*.c")
               if os.path.basename(p) != "spu_g6_routines.c")   # written from the game at build time
    rel = sorted(os.path.normpath(r) for r in rel)
    bad = [r for r in rel if os.path.basename(r).lower() in KIT_NEVER or r.split(os.sep)[0] in check_repo.BAD_FOLDERS]
    for r in rel:
        with open(os.path.join(ROOT, r), "rb") as f:
            if check_repo.has_key(f.read()):
                bad.append(r + " (a key)")
    if bad:
        die("not for the Kit:\n  " + "\n  ".join(bad))
    for r in rel:
        os.makedirs(os.path.dirname(os.path.join(out, r)), exist_ok=True)
        shutil.copyfile(os.path.join(ROOT, r), os.path.join(out, r))
    names = {}
    for r in rel:   # the Python finds scripts/ and ps3recomp/tools/ by one path: one name, one module
        if r.endswith(".py"):
            names.setdefault(os.path.basename(r), []).append(r)
    clash = [v for v in names.values() if len(v) > 1]
    if clash:
        die("the same module in two folders: %s" % clash)

    py = load_local().get("kit_python") or os.path.join(os.path.dirname(ROOT), "python-embed", KIT_PYTHON)
    if not os.path.isfile(os.path.join(py, "python.exe")) or not os.path.isfile(os.path.join(py, KIT_PYTHON_PTH)):
        die("no embeddable Python %s in %s (python.org's python-%s-embed-amd64.zip, unpacked)" % (KIT_PYTHON, py, KIT_PYTHON))
    os.makedirs(os.path.join(out, "python"))
    for n in os.listdir(py):
        if os.path.isfile(os.path.join(py, n)) and not n.endswith("._pth"):
            shutil.copyfile(os.path.join(py, n), os.path.join(out, "python", n))
    with open(os.path.join(out, "python", KIT_PYTHON_PTH), "w", encoding="utf-8", newline="\r\n") as f:
        f.write("python314.zip\n.\n..\\scripts\n..\\ps3recomp\\tools\n")
    llvm = kit_llvm()
    os.makedirs(os.path.join(out, "llvm", "bin"))
    # llvm-profdata and clang's profile runtime: "Optimise for this PC" (kit-build --pgo).
    for t in ("clang-cl.exe", "lld-link.exe", "llvm-profdata.exe"):
        shutil.copyfile(os.path.join(llvm, t), os.path.join(out, "llvm", "bin", t))
    rt = profile_runtime(llvm)
    os.makedirs(os.path.join(out, "llvm", os.path.dirname(os.path.relpath(rt, os.path.dirname(llvm)))))
    shutil.copyfile(rt, os.path.join(out, "llvm", os.path.relpath(rt, os.path.dirname(llvm))))
    ver = llvm_version(llvm)[0]
    lic = load_local().get("llvm_license") or os.path.join(os.path.dirname(ROOT), "llvm-license", "llvmorg-" + ver)
    have = [n for n in KIT_LLVM_LICENSES if os.path.isfile(os.path.join(lic, n, "LICENSE.TXT"))]
    if "llvm" not in have:
        die("no llvm\\LICENSE.TXT in %s: llvm-project's, at the tag llvmorg-%s" % (lic, ver))
    for n in have:
        shutil.copyfile(os.path.join(lic, n, "LICENSE.TXT"), os.path.join(out, "llvm", "LICENSE-%s.TXT" % n))
    missing = [n for n in KIT_LLVM_LICENSES if n not in have]
    if missing:
        say("not in the Kit yet: the LICENSE.TXT of %s (llvm-project, llvmorg-%s)" % (" and ".join(missing), ver))
    inc = glob_in(os.path.dirname(llvm), "lib", "clang", "*", "include")
    if len(inc) != 1:
        die("not one clang resource folder: %s" % inc)
    shutil.copytree(inc[0], os.path.join(out, "llvm", os.path.relpath(inc[0], os.path.dirname(llvm))))

    # What the Kit ships, before its id: the list is one of its files.
    shipped = sorted(os.path.relpath(os.path.join(d, f), out).replace(os.sep, "/") for d, _, fs in os.walk(out) for f in fs)
    with open(os.path.join(out, KIT_FILES), "w", encoding="utf-8", newline="\n") as f:
        f.write("".join(r + "\n" for r in shipped if r not in (KIT_ID, KIT_FILES)))
    digest = kit_digest(out)
    with open(os.path.join(out, KIT_ID), "w", encoding="ascii") as f:
        f.write(digest + "\n")
    files = [os.path.join(d, f) for d, _, fs in os.walk(out) for f in fs]
    say("%s: %d files from this tree, %d in all, %.0f MB; kit %s" % (out, len(rel), len(files),
                                                                    sum(os.path.getsize(p) for p in files) / 1048576.0, digest[:16]))
    return 0


def kit_beside_build(rel):
    """Whether a path under the Kit (with /) is one that no DLL is made from: what the game runs while it plays
    (KIT_PLAY), the mods' scripts (KIT_MODS), and the list of the Kit's files, whose names of sources the id has
    already."""
    return (rel in KIT_PLAY or rel in KIT_MODS or rel == KIT_FILES
            or any(rel.startswith(d + "/") for d in KIT_PLAY_FOLDERS))


def kit_digest(kit):
    """The Kit's id: the SHA-256 of the path and SHA-256 of every file in its folder but kit-id.txt, and but the
    __pycache__ the tools' own Pythons write there when they run (the Kit's runs with -B, the ones it starts do not),
    and but what no DLL is made from (kit_beside_build): the id says which DLL the Kit builds, and a player builds
    the game's code again only when it changes."""
    h = hashlib.sha256()
    for r in sorted(os.path.relpath(os.path.join(d, f), kit) for d, _, fs in os.walk(kit) for f in fs):
        u = r.replace(os.sep, "/")
        if r != KIT_ID and "__pycache__" not in r.split(os.sep) and not kit_beside_build(u):
            h.update(("%s %s\n" % (u, sha256(os.path.join(kit, r)))).encode())
    return h.hexdigest()


def llvm_version(llvm):
    """(version, commit) of the clang-cl in this folder, as its --version names them."""
    text = subprocess.run([os.path.join(llvm, "clang-cl.exe"), "--version"], stdout=subprocess.PIPE, text=True).stdout
    m = re.search(r"clang version (\S+)(?: \(\S+ ([0-9a-f]{40})\))?", text)
    return m.group(1), m.group(2) or "?"


def ini_set(lines, section, key, value, keep=False):
    """Set section.key in an INI kept as its lines, as the runtime's
    ps3_settings does: in place, else at the end of the section, else in a new
    section at the end. keep=True leaves a value that is already there."""
    sec, last, at = None, -1, -1
    for i, line in enumerate(lines):
        s = line.strip()
        if s.startswith("[") and "]" in s:
            sec = s[1:s.index("]")].strip().lower()
            if sec == section:
                last = i
            continue
        if sec != section or not s or s[0] in ";#" or "=" not in s:
            continue
        last = i
        if at < 0 and s.split("=", 1)[0].strip().lower() == key:
            at = i
    quote = value != value.strip() or any(c in value for c in ' ;#"')
    text = ('%s = "%s"' if quote else "%s = %s") % (key, value)
    if at >= 0:
        if not keep:
            lines[at] = text
    elif last >= 0:
        lines.insert(last + 1, text)
    else:
        if lines and lines[-1].strip():
            lines.append("")
        lines += ["[%s]" % section, text]


def write_settings(ffmpeg):
    """build/ascension-r.ini: this machine's paths, so Ascension-R.exe starts
    without this script. A player's settings in the file are kept."""
    path = os.path.join(BUILD, "ascension-r.ini")
    old_name = os.path.join(BUILD, "gowa.ini")
    if not os.path.exists(path) and os.path.exists(old_name):
        shutil.copyfile(old_name, path)  # the name before the rename; the old file stays as it is
    lines = []
    if os.path.exists(path):
        with open(path, encoding="utf-8") as f:
            lines = f.read().splitlines()
    else:
        lines = ["; Ascension-R settings. [paths] is written by `gowa.py build`;",
                 "; the other sections are the player's.", ""]
    ini_set(lines, "paths", "elf", game_elf())
    ini_set(lines, "paths", "vfs", os.path.join(ROOT, "vfs"))
    ini_set(lines, "paths", "hdd0", HDD0)
    if ffmpeg:
        ini_set(lines, "paths", "ffmpeg", os.path.join(ffmpeg, "bin"))
    ini_set(lines, "graphics", "shader_cache", os.path.join(BUILD, "d3d12_shader_cache.bin"), keep=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    say("settings: " + os.path.relpath(path, ROOT))


def cmd_run(args):
    elf = need_elf()
    exe = os.path.join(BUILD, "Ascension-R" + (".exe" if os.name == "nt" else ""))
    if not os.path.exists(exe):
        die("no build; run `build` first")
    env = dict(os.environ)
    env.setdefault("PS3_VFS_ROOT", os.path.join(ROOT, "vfs"))
    env.setdefault("PS3_HDD0_ROOT", HDD0)
    ffmpeg = find_ffmpeg()
    if ffmpeg:
        env["PATH"] = os.path.join(ffmpeg, "bin") + os.pathsep + env.get("PATH", "")
    # What the title itself needs (the boot path and the runtime switches) is
    # set by main.cpp, so the executable also starts without this script.
    # Keep the compiled guest shaders between runs: a scene's first draws
    # otherwise compile its programs on the drain thread. The file is built
    # from the game's own programs, so it lives under build/, which git ignores.
    env.setdefault("D3D12_SHADER_CACHE", os.path.join(BUILD, "d3d12_shader_cache.bin"))
    # The runtime logs every lv2 wait and SPURS poll whenever stderr is
    # redirected, which it always is here (the log file). That is ~20k lines a
    # second through one CRT FILE lock that every guest thread shares; the
    # diagnostics this port relies on are switched on by their own variables.
    env.setdefault("PS3_VERBOSE", "1" if args.verbose else "0")
    logs = os.path.join(ROOT, "logs")
    os.makedirs(logs, exist_ok=True)
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    log = os.path.join(logs, stamp + ".log")
    say("log: " + os.path.relpath(log, ROOT))
    if getattr(args, "trace", False):
        # For stutter in a hand-played session: an ftrace of the whole run,
        # flips included, written when the window is closed. 12M spans is
        # about half an hour of gameplay.
        trace = os.path.join(logs, stamp + ".ftrace.txt")
        env.setdefault("PS3_FTRACE", "0:86400:" + trace.replace("\\", "/"))
        env.setdefault("PS3_FTRACE_CAP", str(12 << 20))
        say("trace: " + os.path.relpath(trace, ROOT))
    with open(log, "w", encoding="utf-8", errors="replace") as f:
        p = subprocess.Popen([exe, "--no-launcher", elf] + args.extra, cwd=ROOT, env=env,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             text=True, encoding="utf-8", errors="replace")
        timer = None
        if args.seconds:
            # A boot that hangs never closes its window; stop it so the log
            # can be read.
            timer = threading.Timer(args.seconds, p.kill)
            timer.start()
        for line in p.stdout:
            f.write(line)
            if not args.quiet:
                sys.stdout.write(line)
        rc = p.wait()
        if timer:
            timer.cancel()
    killed = " (stopped after %ds)" % args.seconds if args.seconds and rc in (1, -9) else ""
    say("exit code %d%s, log in %s" % (rc, killed, os.path.relpath(log, ROOT)))
    return rc


def cmd_replay(args):
    """SPU_JOB_REPLAY: run the jobs an SPU_JOB_CAPTURE run recorded, alone, and report the
    time per job and whether each one's output came out the same (runtime/spu/spu_jobcap.c)."""
    exe = os.path.abspath(args.exe or os.path.join(BUILD, "Ascension-R" + (".exe" if os.name == "nt" else "")))
    if not os.path.isfile(exe):
        die("no executable: " + exe)
    env = dict(os.environ)
    env["SPU_JOB_REPLAY"] = os.path.abspath(args.dir)
    env["SPU_JOB_REPLAY_REPS"] = str(args.reps)
    if args.only:
        env["SPU_JOB_REPLAY_ONLY"] = args.only
    env["SPU_JOB_REPLAY_CMP"] = args.cmp
    if args.cmp == "state":
        env["SPU_JOB_REPLAY_STATE"] = args.state
    p = subprocess.run([exe, "--no-launcher"], cwd=os.path.dirname(exe), env=env,
                       stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True, errors="replace")
    for line in p.stderr.splitlines():
        if line.startswith("[replay"):
            print(line)
    return p.returncode


def llvm_tool(name):
    """An LLVM tool from the same places toolchain_env looks for clang-cl."""
    exe = name + (".exe" if os.name == "nt" else "")
    for cand in (load_local().get("llvm_bin"), os.environ.get("GOWA_LLVM_BIN"),
                 os.path.join(os.path.dirname(ROOT), "llvm", "bin")):
        if cand and os.path.isfile(os.path.join(cand, exe)):
            return os.path.join(cand, exe)
    return shutil.which(name)


def spu_line_frames(rvas):
    """RVA -> the frames llvm-symbolizer gives for it (innermost first) as
    (function, file, line), from the PDB a PORT_SPU_LINES build writes."""
    exe = os.path.join(BUILD, "Ascension-R.exe")
    if not os.path.exists(os.path.join(BUILD, "Ascension-R.pdb")):
        die("no build/Ascension-R.pdb: build with --spu-lines")
    sym = llvm_tool("llvm-symbolizer")
    if not sym:
        die("llvm-symbolizer not found")
    base = 0x140000000
    rvas = sorted(rvas)
    p = subprocess.run([sym, "--obj=" + exe, "--output-style=JSON", "--relativenames"],
                       input="\n".join("0x%X" % (base + r) for r in rvas),
                       capture_output=True, text=True)
    out = {}
    for r, line in zip(rvas, p.stdout.splitlines()):
        frames = []
        for s in json.loads(line).get("Symbol", []):
            frames.append((s.get("FunctionName", "?"), s.get("FileName", ""), s.get("Line", 0)))
        out[r] = frames
    return out


def spu_line_report(samples, syms, starts, top):
    """--lines: the lifted SPU samples by lifted C line (one SPU instruction
    each) and by the kind of operation on it: the helper it is inside, else
    the first helper the line calls, else the shape of the line."""
    def obj(r):
        i = bisect.bisect_right(starts, r) - 1
        return syms[i][2] if i >= 0 else ""
    spu = [r for r in samples if r and not r & 0x80000000 and "spu_recomp" in obj(r)]
    if not spu:
        print("no samples in lifted SPU code")
        return
    frames = spu_line_frames(set(spu))
    src_cache = {}

    def text(path, line):
        full = path if os.path.isabs(path) else os.path.join(BUILD, path)
        if full not in src_cache:
            try:
                src_cache[full] = open(full, encoding="utf-8", errors="replace").read().split("\n")
            except OSError:
                src_cache[full] = []
        src = src_cache[full]
        return src[line - 1].strip() if 0 < line <= len(src) else ""

    by_line, by_kind = {}, {}
    for r in spu:
        fr = frames.get(r) or []
        outer = next((f for f in reversed(fr) if f[1].endswith("spu_recomp.c")), None)
        inner = fr[0] if fr else ("?", "", 0)
        if outer is None:
            key, kind = ("(no line)", "", 0), "(no line)"
        else:
            key = (outer[0], outer[1], outer[2])
            if inner is not outer and not inner[1].endswith("spu_recomp.c"):
                kind = inner[0]
            else:
                t = text(outer[1], outer[2])
                m = re.search(r"\b(spu_\w+|SPU_\w+)\s*\(", t)
                kind = (m.group(1) if m else
                        "register copy" if re.match(r"ctx->gpr\[\d+\] = ctx->gpr\[\d+\];", t) else
                        "branch" if t.startswith(("if", "goto", "}", "return")) else
                        "line 0" if outer[2] == 0 else "other: " + t[:40])
        by_line[key] = by_line.get(key, 0) + 1
        by_kind[kind] = by_kind.get(kind, 0) + 1
    tot = len(spu)
    print("lifted SPU samples: %d" % tot)
    print("by operation:")
    for k, c in sorted(by_kind.items(), key=lambda kv: -kv[1])[:top]:
        print("  %5.1f%%  %s" % (100.0 * c / tot, k))
    print("by lifted line:")
    for (fn, path, line), c in sorted(by_line.items(), key=lambda kv: -kv[1])[:top]:
        print("  %5.1f%%  %s:%d  %s" % (100.0 * c / tot, fn[:44], line, text(path, line)[:70]))


def symbolize_rvas(args, syms, starts):
    """--rvas: a PS3_SAMPLE_RVAS file (one RVA per sample, "# <ms>" after each
    report's block), counted by function and by object file over the last
    --last seconds. Lifted PPU functions show as func_XXXXXXXX. A file from
    PS3_SAMPLE_THREAD tags each RVA with the thread name it matched; each name
    is then counted on its own (--thread picks one), and a SPURS worker's
    sample with the workload it was running (--wid picks one)."""
    blocks, cur, names = [], [], []
    for line in open(args.rvas):
        if line.startswith("#!"):
            names = line.split(None, 2)[2].rstrip("\n").split("|")
        elif line.startswith("#"):
            blocks.append((int(line.split()[1]), cur))
            cur = []
        elif line.strip():
            f = line.split()
            r = int(f[0], 16)
            if r == 0 and args.callers and len(f) > 3 and int(f[3], 16):
                r = int(f[3], 16) | 0x80000000          # a wait, named by its caller
            cur.append((r, int(f[1]) if len(f) > 1 else 0, int(f[2]) if len(f) > 2 else -1))
    if not blocks:
        die("no sample blocks in %s" % args.rvas)
    end = blocks[-1][0]
    picked = [b for t, b in blocks if t >= end - args.last * 1000]
    tagged = [s for b in picked for s in b if args.wid is None or s[2] == args.wid]
    say("%d samples in the last %.0f s (%d reports)" % (len(tagged), args.last, len(picked)))
    names = names or ["all threads"]

    def name(r):
        if r == 0:
            return "(outside the executable)", ""
        if r & 0x80000000:
            n, o = name(r & 0x7FFFFFFF)
            return "(wait) " + n, o
        i = bisect.bisect_right(starts, r) - 1
        if i < 0:
            return "?", ""
        m = re.match(r"\?(func_[0-9A-F]{8})@@", syms[i][1])
        return (m.group(1) if m else syms[i][1]), syms[i][2]

    for cls, cname in enumerate(names):
        if args.thread and not cname.startswith(args.thread):
            continue
        samples = [r for r, c, w in tagged if c == cls]
        if not samples:
            continue
        print("=== %s: %d samples ===" % (cname, len(samples)))
        wids = {}
        for r, c, w in tagged:
            if c == cls and w >= 0:
                wids[w] = wids.get(w, 0) + 1
        if wids:
            print("by workload: " + ", ".join("w%d %.1f%%" % (w, 100.0 * n / len(samples))
                                              for w, n in sorted(wids.items(), key=lambda kv: -kv[1])))
        by_fn, by_obj = {}, {}
        for r in samples:
            n, o = name(r)
            by_fn[(n, o)] = by_fn.get((n, o), 0) + 1
            kind = ("(wait) " + (o or n) if n.startswith("(wait)") else
                    "lifted PPU" if n.startswith("func_") else
                    "lifted SPU" if "spu_recomp" in o else o or n)
            by_obj[kind] = by_obj.get(kind, 0) + 1
        tot = len(samples)
        print("by object file:")
        for k, c in sorted(by_obj.items(), key=lambda kv: -kv[1])[:15]:
            print("  %5.1f%%  %s" % (100.0 * c / tot, k))
        print("by function:")
        for (n, o), c in sorted(by_fn.items(), key=lambda kv: -kv[1])[:args.top]:
            print("  %5.1f%%  %-48s %s" % (100.0 * c / tot, n[:48], o))
        if args.lines:
            spu_line_report(samples, syms, starts, args.top)
    return 0


def cmd_symbolize(args):
    """Name the runtime-code RVAs in a PS3_SAMPLE report ("[samp] rva 0x...")
    from the linker map the build writes next to the executable. Only valid
    for the build that produced the log."""
    mp = args.map or os.path.join(BUILD, "Ascension-R.map")
    if not os.path.exists(mp):
        die("no %s; rebuild (the map is written at link time)" % os.path.relpath(mp, ROOT))
    base, syms = 0x140000000, []
    sym = re.compile(r"^\s*0001:[0-9a-fA-F]+\s+(\S+)\s+([0-9a-fA-F]{16})\s+(\S+)")
    with open(mp, encoding="utf-8", errors="replace") as f:
        for line in f:
            if "Preferred load address is" in line:
                base = int(line.split()[-1], 16)
            m = sym.match(line)
            if m:
                syms.append((int(m.group(2), 16) - base, m.group(1), m.group(3).split(":")[-1]))
    syms.sort()
    starts = [s[0] for s in syms]
    if args.rvas:
        return symbolize_rvas(args, syms, starts)
    log = args.log or max((os.path.join(ROOT, "logs", n) for n in os.listdir(os.path.join(ROOT, "logs"))
                           if n.endswith(".log")), key=os.path.getmtime)
    rva = re.compile(r"\[samp\] rva 0x([0-9A-Fa-f]+)\s+([\d.]+)%")
    for line in open(log, encoding="utf-8", errors="replace"):
        if line.startswith("[samp] --- report"):
            print(line.rstrip())
        m = rva.search(line)
        if not m:
            continue
        r = int(m.group(1), 16)
        i = bisect.bisect_right(starts, r) - 1
        name = "%s+0x%X (%s)" % (syms[i][1], r - syms[i][0], syms[i][2]) if i >= 0 else "?"
        print("  %6s%%  0x%08X  %s" % (m.group(2), r, name))
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("doctor", help="check tools, submodule and game files")
    p = sub.add_parser("setup", help="link the installed game into vfs/ and gamedata/")
    p.add_argument("--game-dir", help="installed game folder (holds PARAM.SFO and USRDIR/)")
    p = sub.add_parser("game-files", help="port/game_files*.inc: a title's files the launcher checks, from a whole copy")
    p.add_argument("--game-dir", help="the game's folder at 1.12, or a disc's PS3_GAME (default vfs/PS3_GAME)")
    p.add_argument("--update-dir", help="a disc's update to 1.12, <RPCS3>/dev_hdd0/game/<id> (default gamedata's)")
    p.add_argument("--out", help="where it goes (default port/game_files.inc for NPUA80918, game_files_<id>.inc else)")
    sub.add_parser("analyze", help="loader, SPU images, HLE coverage -> analysis/")
    sub.add_parser("patches", help="list the switchable title patches and check them against the ELF")
    p = sub.add_parser("lift", help="PPU -> C++ in recompiled/")
    p.add_argument("--jobs", default="auto", help="lifter worker processes (default: the cores and free memory)")
    p.add_argument("--chunks", default="96",
                   help="number of source files to split into (default 96; more "
                        "files = less memory per compile job)")
    p.add_argument("--lazy-flags", choices=("off", "on", "check"), default="on",
                   help="the volatile CR fields and XER[CA] in locals of each lifted function; check keeps "
                        "the exact accesses too and reports where the two differ")
    p.add_argument("--dead-saves", choices=("off", "on", "poison"), default="off",
                   help="no guest stores for register saves nothing reads back; poison writes a poison "
                        "value there instead, to catch a reader the pass did not foresee")
    p.add_argument("--cache-regs", choices=("off", "wt", "wb"), default="off",
                   help="the GPRs, FPRs and CTR of each lifted function in C locals (ppu_cache_regs.py): "
                        "wt writes each change through to the context, wb only where it is handed out")
    p.add_argument("--jobmods-only", action="store_true",
                   help="lift only the SPU code this port lifts itself: the Wws_Job policy module, "
                        "the job modules and the position-independent pieces "
                        "(spu/wwspm/, spu/jobmods/, spu/picfrags/; minutes, not the PPU)")
    p.add_argument("--no-missed", action="store_true",
                   help="leave out what the sessions missed (build/logs/missed_code.txt)")
    p = sub.add_parser("missed", help="what the sessions ran without a lift of it, by what the next lift would add")
    p.add_argument("--profile", default=MISSED_PROFILE, help="the profile (default build/logs/missed_code.txt)")
    p.add_argument("--apply", action="store_true", help="write it into the lists now; `lift` does this by itself")
    p = sub.add_parser("jobmods-entries",
                       help="add the job-module interpreter entries of runs (SPU_INTERP_ENTRIES) as extra functions")
    p.add_argument("logs", nargs="+", help="run logs")
    p = sub.add_parser("build", help="configure + build with clang-cl")
    p.add_argument("--jobs", default="3", help="parallel compile jobs (default 3 for 16 GB RAM)")
    p.add_argument("--config", default="Release", choices=["Release", "RelWithDebInfo", "Debug"])
    p.add_argument("--fresh", action="store_true", help="delete build/ and configure again")
    p.add_argument("--no-spu", action="store_true",
                   help="don't lift and register the game ELF's embedded SPU programs")
    p.add_argument("--spu-lines", action="store_true",
                   help="line tables for the lifted SPU code and a PDB, for "
                        "`symbolize --rvas --lines` (PORT_SPU_LINES; same code)")
    p.add_argument("--jobcap", action="store_true",
                   help="SPU job capture and replay hooks (PORT_SPU_JOBCAP), for SPU_JOB_CAPTURE and "
                        "`replay`; a measurement build, not for play")
    p.add_argument("--spu-approx", action="store_true",
                   help="SPU float results of zero may be -0 (PORT_SPU_FLOAT_APPROX); default bit-exact")
    p.add_argument("-D", dest="define", action="append", default=[], metavar="VAR=VALUE",
                   help="another CMake cache setting, kept for later builds (e.g. -D PORT_PPU_FAST_FP=ON)")
    p = sub.add_parser("run", help="start the port")
    p.add_argument("--quiet", action="store_true", help="write the log only, not the console")
    p.add_argument("--seconds", type=int, default=0, help="stop the port after this many seconds")
    p.add_argument("--verbose", action="store_true",
                   help="log every lv2 wait and SPURS poll (PS3_VERBOSE=1; slow)")
    p.add_argument("--trace", action="store_true",
                   help="ftrace the whole session to logs/<stamp>.ftrace.txt, for stutter")
    p.add_argument("extra", nargs="*", help="extra arguments after the ELF path")
    p = sub.add_parser("symbolize", help="name the runtime addresses in a PS3_SAMPLE report")
    p.add_argument("log", nargs="?", help="run log (default: the newest in logs/)")
    p.add_argument("--rvas", help="a PS3_SAMPLE_RVAS file instead of a log: count every sample")
    p.add_argument("--last", type=float, default=1e9, help="with --rvas: only the last N seconds")
    p.add_argument("--top", type=int, default=30, help="with --rvas: functions to list")
    p.add_argument("--thread", help="with --rvas from PS3_SAMPLE_THREAD: only this thread name")
    p.add_argument("--wid", type=int, help="with --rvas from PS3_SAMPLE_THREAD: only samples of "
                                         "SPURS workers running this workload")
    p.add_argument("--map", help="the linker map of the build that recorded the samples (default "
                                 "build/Ascension-R.map; a later build moves the runtime's functions)")
    p.add_argument("--callers", action="store_true",
                   help="with --rvas: name a sample outside the executable by the caller in it "
                        "found on the stack (PS3_SAMPLE_THREAD files)")
    p.add_argument("--lines", action="store_true",
                   help="with --rvas: lifted SPU samples by lifted C line and operation "
                        "(needs a build with --spu-lines)")
    p = sub.add_parser("bench", help="drive the port to the first level and measure flips/s "
                                     "(A/B variants, a baseline, screenshots, GPU use)")
    bench.add_args(p)
    p = sub.add_parser("replay", help="run captured SPU jobs (SPU_JOB_CAPTURE) alone: time and output check")
    p.add_argument("dir", help="the folder the capture wrote")
    p.add_argument("--reps", type=int, default=10, help="runs per job (default 10)")
    p.add_argument("--only", help="only files whose name contains this, e.g. _w15_")
    p.add_argument("--exe", help="the executable (default build/Ascension-R.exe; built with --jobcap, "
                                  "the same runtime as the capture)")
    p.add_argument("--cmp", choices=("state", "strict"), default="state",
                   help="state (default): the requests, PUT and mailbox bytes, the local store in --state "
                        "and r0 r1 r3 r80-r127, what a job leaves; strict: also the frames below the job's "
                        "main frame and every register (native code that replaces lifted calls leaves "
                        "those frames and the scratch registers as it likes)")
    p.add_argument("--state", default="0-3E000,3F780-40000",
                   help="local-store ranges, hex lo-hi, that --cmp state compares (default all but "
                        "0x3E000-0x3F780, the frames below the job's main frame)")
    p = sub.add_parser("frames", help="frame report of a PS3_FTRACE trace (workloads, waits, the RSX, a grid)")
    frames.add_args(p)
    p = sub.add_parser("text", help="the game's text: export it for a translator, build a translation into a mod "
                                    "folder")
    gametext.add_args(p)
    p = sub.add_parser("module", help="the game's DLL with clang-cl and lld-link alone, as the Kit builds it")
    p.add_argument("--out", help="where (default build-module/ in the work folder)")
    p.add_argument("--jobs", default="auto", help="compiles at a time (default: the cores, 384 MB of free memory each)")
    p.add_argument("--pgo", help="gen: the instrumented training copy; a .profdata: optimized with it")
    p.add_argument("--cpu", choices=CPUS, default="avx2", help="avx: for a CPU without AVX2 and FMA3 (default avx2)")
    p = sub.add_parser("kit-tree", help="the Kit's folder: its Python, clang and lld, and what of this tree builds the DLL")
    p.add_argument("--out", required=True, help="where, e.g. build-kit/kit")
    p.add_argument("--replace", action="store_true", help="replace the folder if it is there")
    p = sub.add_parser("kit-build", help="the Kit's build on a player's PC, which the launcher runs: GOWA_ELF lifted and "
                                         "built into GOWA_WORK, the DLL put into --out")
    p.add_argument("--out", required=True, help="where the DLL goes, with build.log and ascension_game.ini")
    p.add_argument("--jobs", default="auto", help="compiles at a time (default: the cores, 384 MB of free memory each)")
    p.add_argument("--keep-work", action="store_true", help="leave what it made in GOWA_WORK")
    p.add_argument("--cpu", choices=CPUS, default="avx2",
                   help="what the DLL is for; the launcher passes avx on a CPU without AVX2 and FMA3 (default avx2)")
    p.add_argument("--pgo", action="store_true",
                   help="Optimise for this PC: build a training copy, let it play the opening by itself, then build with "
                        "what it counted (GOWA_TRAIN_EXE and GOWA_TRAIN_SETTINGS stand in for the Kit's program and the "
                        "player's settings, for a run outside a Kit)")
    p.add_argument("--fresh-pgo", action="store_true",
                   help="with --pgo: train a new profile instead of reusing a cached game.profdata")
    p = sub.add_parser("ffmpeg", help="build the small FFmpeg a release carries, from its source tarball in ../ffmpeg-release")
    p.add_argument("--jobs", default="6", help="parallel compile jobs (default 6)")
    p = sub.add_parser("package", help="build and zip a release into dist/<version>/<release>/; nothing is uploaded")
    p.add_argument("release", choices=sorted(RELEASES),
                   help="prebuilt: the game's code is in the exe, unpack and play; kit: the player's PC builds that part")
    p.add_argument("--jobs", default="3", help="parallel compile jobs (default 3 for 16 GB RAM)")
    p.add_argument("--test", action="store_true", help="from the tree as it is, into dist/test/<release>/, which is replaced each time")
    args = ap.parse_args()
    return {"doctor": cmd_doctor, "setup": cmd_setup, "game-files": cmd_game_files, "analyze": cmd_analyze,
            "lift": cmd_lift, "patches": cmd_patches, "build": cmd_build,
            "run": cmd_run, "jobmods-entries": cmd_jobmods_entries, "missed": cmd_missed, "symbolize": cmd_symbolize,
            "bench": bench.main, "frames": frames.main, "text": gametext.main, "replay": cmd_replay,
            "ffmpeg": cmd_ffmpeg, "package": cmd_package, "module": cmd_module, "kit-tree": cmd_kit_tree,
            "kit-build": cmd_kit_build}[args.cmd](args)


if __name__ == "__main__":
    sys.exit(main())
