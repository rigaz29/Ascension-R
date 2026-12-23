/*
 * Precompile: the game's vertex programs, from its archives, into the shader cache before it runs.
 * Ascension-R.exe --precompile-shaders [--settings <file>]; the game's start runs it while this version's vertex
 * programs are not built yet (the precompile gate, loading_screen.cpp).
 *
 * The programs sit in the WAD and AS files inside the PSARC archives beside the executable, each behind a header
 * of the engine's own: the instruction count (u16), 0 (u16), the input and output masks (u32 each), 0020FFFF, and
 * the program's offset from the header (u16: 0x20 or 0x30 here, more with a longer table), behind the offset of the
 * table that follows it when it has branches (u16, else 0). The program follows there, in big-endian words,
 * with bit 0 of the last word set in its last instruction and in no other. A scan of every archive found 3,455
 * distinct ones (2026-11-08), 94 of the 100 a session of the first level drew with
 * (docs/notes/2026-11-08-shader-precompile-review.md), and 69 more once those with branches were known by their header
 * (docs/notes/2026-12-22-shaders-still-compiled-in-play.md). The game's ELF has two programs of its own (scan_elf).
 * Only WAD and AS entries are read, about 7 GB unpacked of the 37 GB of archives, archive by archive and each in the
 * order its entries lie, as the game's folder may be on a hard disk.
 *
 * The backend compiles each program's text and its raw-fetch text as a draw would, and that of frame generation's draw
 * of what moves for the programs it draws again (rsx_d3d12_precompile_vertex_programs). Fragment programs are not done:
 * their text depends on the textures and state of their draws, which the files do not say.
 *
 * The vertex pass, the port's one compute program for EDGE's lighting on the GPU (native/spu_edge_gpulight.c),
 * is built too, on a thread of its own while the archives are read and the programs compiled: in play the CPU lit
 * the draws until it was there (33 s at a first start after it changed, the frame rate down to 8 at the first
 * level). Its text is the game DLL's in the Kit (ascension_game_vertex_pass, the DLL loaded for that alone), the
 * program's own otherwise; it is one more program in the progress. Without it (no DLL, an older one, a compile
 * that fails) the game compiles it at its first lit draw, as before.
 *
 * Beside the cache it leaves <cache>.vprogs, the programs found (read instead of the archives while their count and
 * bytes are the same: a run after an update takes seconds), and when the build is done <cache>.precompiled, which
 * says the version it was built for: the game's start does it first while that is missing or another version's
 * (loading_screen.cpp). GOWA_PRECOMPILE_FOREGROUND keeps the process at normal priority, for that start.
 *
 * Progress, one line each on stdout, for the gate's screen:
 *   precompile: read <archive n> <of> <name>
 *   precompile: found <programs>
 *   precompile: compile <done> <of>
 *   precompile: done <compiled> <had> <failed> <seconds>
 *   precompile: error <why>
 */
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <algorithm>
#include "third_party/zlib/zlib.h"
#include "ps3emu/ps3_settings.h"
#include "rsx_d3d12_backend.h"
#include "version.h"
#include "game_title.h"

static uint32_t be16(const uint8_t* p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint64_t be40(const uint8_t* p) { return (uint64_t)p[0] << 32 | be32(p + 1); }

static int read_at(HANDLE f, uint64_t off, void* buf, uint32_t n)
{
    OVERLAPPED o = {};
    o.Offset = (DWORD)off;
    o.OffsetHigh = (DWORD)(off >> 32);
    DWORD got = 0;
    return ReadFile(f, buf, n, &got, &o) && got == n;
}

struct PsarcEntry { std::string name; uint32_t block; uint64_t size, off; };

/* A PSARC's table of contents: its entries (named from the manifest, entry 0), the
 * block size, and each block's packed size (0: a whole block stored). */
static int psarc_toc(HANDLE f, std::vector<PsarcEntry>& ents, std::vector<uint32_t>& zs, uint32_t* block)
{
    uint8_t h[32];
    if (!read_at(f, 0, h, 32) || memcmp(h, "PSAR", 4) || memcmp(h + 8, "zlib", 4)) return 0;
    const uint32_t toc_len = be32(h + 12), esz = be32(h + 16), n = be32(h + 20);
    *block = be32(h + 24);
    if (toc_len < 32 || toc_len > (64u << 20) || esz < 30 || !n || (uint64_t)n * esz > toc_len - 32 || !*block) return 0;
    std::vector<uint8_t> t(toc_len - 32);
    if (!read_at(f, 32, t.data(), (uint32_t)t.size())) return 0;
    const uint32_t bsz = *block <= 65536 ? 2 : *block <= 16777216 ? 3 : 4;
    for (size_t k = (size_t)n * esz; k + bsz <= t.size(); k += bsz) {
        uint32_t v = 0;
        for (uint32_t i = 0; i < bsz; i++) v = v << 8 | t[k + i];
        zs.push_back(v);
    }
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t* e = t.data() + (size_t)i * esz;
        ents.push_back({ std::string(), be32(e + 16), be40(e + 20), be40(e + 25) });
    }
    return 1;
}

/* An entry, unpacked into out: its blocks read as one span, then each inflated
 * (or taken as it is: stored whole, or packed no smaller). */
static int psarc_read(HANDLE f, const PsarcEntry& e, const std::vector<uint32_t>& zs, uint32_t block,
                      std::vector<uint8_t>& out, std::vector<uint8_t>& span)
{
    if (e.size > (1ull << 31)) return 0;
    out.resize((size_t)e.size);
    uint64_t packed = 0;
    for (uint64_t got = 0, b = e.block; got < e.size; b++) {
        const uint32_t want = (uint32_t)std::min<uint64_t>(block, e.size - got);
        const uint32_t z = b < zs.size() ? zs[(size_t)b] : 0;
        packed += z ? z : block;
        got += want;
    }
    if (packed > (2ull << 30)) return 0;
    span.resize((size_t)packed);
    /* The last block's stored size may run past the file's end: read what there is. */
    LARGE_INTEGER fs;
    if (!GetFileSizeEx(f, &fs)) return 0;
    uint64_t avail = (uint64_t)fs.QuadPart > e.off ? (uint64_t)fs.QuadPart - e.off : 0;
    const uint32_t nread = (uint32_t)std::min<uint64_t>(packed, avail);
    if (!read_at(f, e.off, span.data(), nread)) return 0;
    size_t at = 0;
    for (uint64_t got = 0, b = e.block; got < e.size; b++) {
        const uint32_t want = (uint32_t)std::min<uint64_t>(block, e.size - got);
        const uint32_t z = b < zs.size() ? zs[(size_t)b] : 0;
        const uint32_t take = z ? z : block;
        if (at + std::min<uint32_t>(take, want) > nread) return 0;
        const uint8_t* s = span.data() + at;
        const int zlib_head = take >= 2 && s[0] == 0x78 && (s[1] == 0xDA || s[1] == 0x9C || s[1] == 0x01 || s[1] == 0x5E);
        if (!z || (take == want && !zlib_head)) {
            memcpy(out.data() + got, s, want);
        } else {
            z_stream zst = {};
            if (inflateInit(&zst) != Z_OK) return 0;
            zst.next_in = (Bytef*)s;
            zst.avail_in = take;
            zst.next_out = out.data() + got;
            zst.avail_out = want;
            const int r = inflate(&zst, Z_FINISH);
            inflateEnd(&zst);
            if (r != Z_STREAM_END || zst.avail_out) return 0;
        }
        at += take;
        got += want;
    }
    return 1;
}

/* The vertex programs in an entry, into found (each once). */
static void scan_vps(const std::vector<uint8_t>& d, std::unordered_set<std::string>& found)
{
    const uint8_t* p = d.data();
    const size_t n = d.size();
    for (size_t i = 0x0C; i + 8 <= n; i++) {
        if (p[i] != 0x00 || p[i + 1] != 0x20 || p[i + 2] != 0xFF || p[i + 3] != 0xFF) continue;
        const size_t h = i - 0x0C;
        const uint32_t ni = be16(p + h), z = be16(p + h + 2), table = be16(p + h + 0x10), off = be16(p + h + 0x12);
        if (!ni || ni > 512 || z || off < 0x20 || off > 0xFC || (off & 3) || h + off + 16ull * ni > n) continue;
        if (table && table != off + 16 * ni) continue;   /* a program with branches: their table, right behind it */
        const uint8_t* u = p + h + off;
        int ok = 1;
        for (uint32_t k = 0; k < ni && ok; k++) ok = ((u[16 * k + 15] & 1) != 0) == (k == ni - 1);
        if (ok) found.emplace((const char*)u, 16ull * ni);
    }
}

/* A fragment program's walk: its 16-byte instructions, each followed by its inline constant when a source of it is
 * one (register type 2 in the low bits of a source word), until the instruction with the end bit; the words are
 * stored with their halves swapped. True when that end is exactly at size. */
static bool fp_ends_at(const uint8_t* p, uint32_t size)
{
    uint32_t k = 0;
    while (k + 16 <= size) {
        uint32_t d[4];
        for (int w = 0; w < 4; w++) {
            const uint32_t be = be32(p + k + 4 * w);
            d[w] = be << 16 | be >> 16;
        }
        k += 16;
        if ((d[1] & 3u) == 2u || (d[2] & 3u) == 2u || (d[3] & 3u) == 2u) k += 16;
        if (d[0] & 1u) return k == size;
    }
    return false;
}

/* The fragment programs in an entry, each once, with their control bits. Behind the engine's header: the program's
 * size (u32, a multiple of 16), its texture coordinate inputs (u32, at most 0xFFFF), its register count and control
 * bits (u32, 0x84 in the second byte in the files, 0x04 once loaded), 0 (u32: the program's RSX address once loaded),
 * the program's offset from the header (u32), then the table of the inline constants the engine patches. The offset
 * is 0x80, or 0x100 and 0x180 when that table is longer: the scan of 2026-11-18 took 0x80 alone and missed 36 of the
 * 74 programs a replay met that were not built ahead (docs/notes/2026-11-18-pixel-shader-prebuild-step2.md). Every one
 * ends at its size. Found by the 0x84, as each header has it in the files. */
template <typename Add>
static void walk_fps(const std::vector<uint8_t>& d, Add add)
{
    const uint8_t* p = d.data();
    const size_t n = d.size();
    if (n < 0x14) return;
    for (const uint8_t* q = p + 0x0A; q < p + n; q++) {
        q = (const uint8_t*)memchr(q, 0x84, (size_t)(p + n - q));
        if (!q) break;
        const size_t h = (size_t)(q - p) - 0x0A;   /* 0x84 is the third byte of the u32 at +0x08 */
        if (h + 0x14 > n || be32(p + h + 0x0C)) continue;
        const uint32_t size = be32(p + h), tcm = be32(p + h + 4), rc = be32(p + h + 8), off = be32(p + h + 0x10);
        if (!size || (size & 15) || size > 0x10000 || tcm > 0xFFFF || off < 0x80 || off > 0x1000 || (off & 15) ||
            h + off + (size_t)size > n || !fp_ends_at(p + h + off, size))
            continue;
        add(std::string((const char*)p + h + off, size), rc & 0xFFu, h);
    }
}

/* The name of the entry the header at h is in: behind 000100B5 and a length that reaches past h. "" if none. */
static std::string entry_name(const std::vector<uint8_t>& d, size_t h)
{
    const uint8_t* p = d.data();
    for (size_t o = h & ~(size_t)3, k = 0; k < 0x4000 && o >= 0x20; k += 4, o -= 4) {
        const uint8_t* e = p + o - 0x20;
        if (be32(e) != 0x000100B5u || o - 0x20 + 8 + be32(e + 4) < h - 0x40) continue;
        const char* n = (const char*)e + 8;
        return std::string(n, strnlen(n, 24));
    }
    return std::string();
}

/* A fragment program of the files: its control bits, and whether no draw takes it.
 *
 * A material's entry is <material>_<lights>, a program a set of dynamic lights: 00000000 with none, FFFFFFFF for any,
 * others for one set (651291EA, C0EFD9EB, ...). Where a material has the 00000000 one, the game drew with that and with
 * 651291EA's, never with another: of 24,990 such sources none was among the 7,704 that much play and its multiplayer
 * had left in shader caches, and of the 14,619 others more than half were
 * (docs/notes/2026-12-24-pixel-shaders-drawn.md). So those are not built ahead. One a draw asks for after all is
 * compiled there, and the log says so ("not built ahead"). */
struct FpInfo { uint32_t ctrl; bool undrawn; };
typedef std::unordered_map<std::string, FpInfo> FpMap;

/* The sets never drawn: any lights, one light's two, and the six a character has besides. */
static const uint32_t k_undrawn[] = { 0xFFFFFFFFu, 0xC0EFD9EBu, 0x421150A8u, 0x47766391u, 0x1F964773u, 0x727ABD80u,
                                      0x12574F53u, 0x62DC2DCDu, 0x18E6FCD8u };

class FpScan {
public:
    void add(const std::vector<uint8_t>& d)
    {
        walk_fps(d, [&](std::string&& prog, uint32_t ctrl, size_t h) {
            unsigned mat = 0, lights = 0;
            const std::string e = entry_name(d, h);
            const bool named = e.size() == 17 && sscanf(e.c_str(), "%8X_%8X", &mat, &lights) == 2;
            if (named && !lights) m_unlit.insert(mat);
            Prog& p = m_progs.try_emplace(std::move(prog), Prog{ ctrl, false, {} }).first->second;
            if (!named || std::find(std::begin(k_undrawn), std::end(k_undrawn), lights) == std::end(k_undrawn)) p.drawn = true;
            else if (!p.drawn) p.mats.insert(mat);
        });
    }
    FpMap done() const
    {
        FpMap out;
        for (const auto& p : m_progs) {
            bool drawn = p.second.drawn;
            for (uint32_t m : p.second.mats) drawn = drawn || !m_unlit.count(m);
            out.emplace(p.first, FpInfo{ p.second.ctrl, !drawn });
        }
        return out;
    }
private:
    struct Prog { uint32_t ctrl; bool drawn; std::unordered_set<uint32_t> mats; };
    std::unordered_map<std::string, Prog> m_progs;
    std::unordered_set<uint32_t> m_unlit;   /* the materials with a program for no lights */
};

/* The texture units a draw of the fragment program compares depth on, besides the text that compares none: which it is
 * follows from the texture's format as it is bound, not from the program. The title's shadow maps are on unit 5, and
 * the programs met with the comparison (5, a session of the first levels) are of those that read units 0 and 5 alone,
 * unit 5 by TEX into x: 10 of the archives'. 0: no such text. */
static uint16_t fp_depth_units(const std::string& prog)
{
    const uint8_t* p = (const uint8_t*)prog.data();
    uint32_t units = 0;
    for (size_t k = 0; k + 16 <= prog.size();) {
        uint32_t d[4];
        for (int w = 0; w < 4; w++) {
            const uint32_t be = be32(p + k + 4 * w);
            d[w] = be << 16 | be >> 16;
        }
        k += 16;
        const uint32_t op = d[0] >> 24 & 0x3Fu, unit = d[0] >> 17 & 15u;
        /* TEX, TXP, TXD, TXL, TXB; the opcode's seventh bit is not one of theirs */
        if (!(d[2] >> 31) && (op == 0x17 || op == 0x18 || op == 0x19 || op == 0x2F || op == 0x31)) {
            units |= 1u << unit;
            if (unit == 5 && (op != 0x17 || (d[0] >> 9 & 15u) != 1u)) return 0;
        }
        if ((d[1] & 3u) == 2u || (d[2] & 3u) == 2u || (d[3] & 3u) == 2u) k += 16;
        if (d[0] & 1u) break;
    }
    return units == 0x21u ? 0x20u : 0;
}

/* The programs in the game's own ELF (paths.elf, decrypted), into those lists that are given: the few its code draws
 * with before and beside the WADs' (the copy of a picture). Behind "CGB" and a zero, 0 (u32), the program's size (u16),
 * 1 or 0 for a fragment or a vertex one (u8); the program 0x20 from there. Read each time, not kept in the lists: those
 * go by the archives. */
static void scan_elf(std::unordered_set<std::string>* vps, FpMap* fps)
{
    const char* elf = ps3_settings_str("paths", "elf", NULL, NULL);
    FILE* f = elf && *elf ? fopen(elf, "rb") : NULL;
    if (!f) return;
    std::vector<uint8_t> d;
    if (!fseek(f, 0, SEEK_END)) {
        const long n = ftell(f);
        if (n > 0 && n < (256 << 20)) d.resize((size_t)n);
        rewind(f);
        if (!d.empty() && fread(d.data(), 1, d.size(), f) != d.size()) d.clear();
    }
    fclose(f);
    const uint8_t* p = d.data();
    for (size_t h = 0; h + 0x20 <= d.size(); h += 4) {
        if (memcmp(p + h, "CGB\0\0\0\0\0", 8)) continue;
        const uint32_t size = be16(p + h + 8);
        const uint8_t* u = p + h + 0x20;
        if (!size || (size & 15) || h + 0x20 + size > d.size()) continue;
        if (p[h + 10] == 1) {
            if (fps && fp_ends_at(u, size)) fps->emplace(std::string((const char*)u, size), FpInfo{ 0, false });
        } else if (p[h + 10] == 0) {
            bool ok = true;
            for (uint32_t k = 0; k < size && ok; k += 16) ok = ((u[k + 15] & 1) != 0) == (k + 16 == size);
            if (vps && ok) vps->emplace((const char*)u, size);
        }
    }
}

/* The ids (their upper halves, sorted) of the programs that play has been seen to draw with, for the order alone: a
 * build left early (Enter) then has those. From shader caches, by --list-pixel-shaders. */
static const uint32_t k_drawn[] = {
#include "pixel_shaders_drawn.inc"
};

/* The fragment programs as the backend takes them: those seen drawn first, each once, and once more for the text that
 * compares depth; without those no draw takes (GOWA_PREBUILD_UNDRAWN=1: with them, last). */
struct FpBatch {
    std::vector<const uint8_t*> ptr;
    std::vector<uint32_t> len, ctrl;
    std::vector<uint16_t> depth;
    uint32_t left_out = 0;
    explicit FpBatch(const FpMap& found)
    {
        const char* e = getenv("GOWA_PREBUILD_UNDRAWN");
        const bool all = e && *e && strcmp(e, "0");
        std::vector<const FpMap::value_type*> order[3];
        for (const auto& p : found) {
            const uint32_t id = (uint32_t)(rsx_d3d12_fragment_program_id((const uint8_t*)p.first.data(),
                                                                         (uint32_t)p.first.size()) >> 32);
            if (std::binary_search(std::begin(k_drawn), std::end(k_drawn), id)) order[0].push_back(&p);
            else if (!p.second.undrawn) order[1].push_back(&p);
            else if (all) order[2].push_back(&p);
            else left_out++;
        }
        for (const auto& o : order)
            for (const auto* p : o) {
                add(p->first, p->second.ctrl, 0);
                if (const uint16_t u = fp_depth_units(p->first)) add(p->first, p->second.ctrl, u);
            }
    }
    void add(const std::string& s, uint32_t c, uint16_t units)
    {
        ptr.push_back((const uint8_t*)s.data());
        len.push_back((uint32_t)s.size());
        ctrl.push_back(c);
        depth.push_back(units);
    }
};

/* The title's view-projection: c264-c267 in 85 of the 102 vertex programs of a level, the rest being full-screen and
 * HUD programs. Its motion blur's draws of what moves have last frame's in c335-c338 and a vertex's last position in
 * attribute 7. For the game's start, and for the precompile, which makes frame generation's texts from them. */
extern "C" void rsx_d3d12_backend_camera_register(int reg, int prev_reg, int prev_attr);
extern "C" void gowa_camera_registers(void)
{
    rsx_d3d12_backend_camera_register(264, 335, 7);
}

/* The cache file the build fills (graphics.shader_cache), or "" for none. */
static std::string cache_file(void)
{
    const char* sc = ps3_settings_str("graphics", "shader_cache", "D3D12_SHADER_CACHE", NULL);
    if (!sc || !*sc || ps3_settings_ieq(sc, "off")) return std::string();
    return sc;
}

/* The programs found, beside the cache as <cache>.vprogs, for the next run: the archives are read once, not again
 * at every version. Kept with the archives' count and bytes, and read only while those are the same. The game's own
 * code: it stays on this PC like the cache, and nothing sends it anywhere. 2: the scan takes the programs with branches
 * too (scan_vps), so a list of 1 is read again. */
static const char k_vpl_magic[8] = { 'G', 'O', 'W', 'A', 'V', 'P', 'L', '2' };

static bool vp_list_read(const std::string& path, uint32_t narc, uint64_t bytes, std::unordered_set<std::string>& out)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    char magic[8];
    uint32_t na = 0, n = 0;
    uint64_t by = 0;
    bool ok = fread(magic, 1, 8, f) == 8 && !memcmp(magic, k_vpl_magic, 8) && fread(&na, 4, 1, f) == 1 &&
              fread(&by, 8, 1, f) == 1 && fread(&n, 4, 1, f) == 1 && na == narc && by == bytes && n && n < 100000;
    std::vector<char> b;
    for (uint32_t i = 0; ok && i < n; i++) {
        uint32_t len = 0;
        ok = fread(&len, 4, 1, f) == 1 && len && len <= 512u * 16u && !(len & 15);
        if (!ok) break;
        b.resize(len);
        ok = fread(b.data(), 1, len, f) == len;
        if (ok) out.emplace(b.data(), len);
    }
    fclose(f);
    if (!ok) out.clear();
    return ok;
}

static void vp_list_write(const std::string& path, uint32_t narc, uint64_t bytes,
                          const std::unordered_set<std::string>& progs)
{
    const std::string tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return;
    const uint32_t n = (uint32_t)progs.size();
    bool ok = fwrite(k_vpl_magic, 1, 8, f) == 8 && fwrite(&narc, 4, 1, f) == 1 && fwrite(&bytes, 8, 1, f) == 1 &&
              fwrite(&n, 4, 1, f) == 1;
    for (const std::string& s : progs) {
        const uint32_t len = (uint32_t)s.size();
        if (!ok) break;
        ok = fwrite(&len, 4, 1, f) == 1 && fwrite(s.data(), 1, len, f) == len;
    }
    ok = !fclose(f) && ok;
    if (!ok || !MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileA(tmp.c_str());
}

/* The fragment programs found, as <cache>.fprogs: the same, each with its control bits, and bit 31 if no draw takes
 * it (FpInfo). 3: that bit, so a list of 2 is read again. */
static const char k_fpl_magic[8] = { 'G', 'O', 'W', 'A', 'F', 'P', 'L', '3' };

static bool fp_list_read(const std::string& path, uint32_t narc, uint64_t bytes,
                         FpMap& out)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    char magic[8];
    uint32_t na = 0, n = 0;
    uint64_t by = 0;
    bool ok = fread(magic, 1, 8, f) == 8 && !memcmp(magic, k_fpl_magic, 8) && fread(&na, 4, 1, f) == 1 &&
              fread(&by, 8, 1, f) == 1 && fread(&n, 4, 1, f) == 1 && na == narc && by == bytes && n && n < 1000000;
    std::vector<char> b;
    for (uint32_t i = 0; ok && i < n; i++) {
        uint32_t len = 0, ctrl = 0;
        ok = fread(&len, 4, 1, f) == 1 && fread(&ctrl, 4, 1, f) == 1 && len && len <= 0x10000u && !(len & 15);
        if (!ok) break;
        b.resize(len);
        ok = fread(b.data(), 1, len, f) == len;
        if (ok) out.emplace(std::string(b.data(), len), FpInfo{ ctrl & 0xFFu, ctrl >> 31 != 0 });
    }
    fclose(f);
    if (!ok) out.clear();
    return ok;
}

static void fp_list_write(const std::string& path, uint32_t narc, uint64_t bytes,
                          const FpMap& progs)
{
    const std::string tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return;
    const uint32_t n = (uint32_t)progs.size();
    bool ok = fwrite(k_fpl_magic, 1, 8, f) == 8 && fwrite(&narc, 4, 1, f) == 1 && fwrite(&bytes, 8, 1, f) == 1 &&
              fwrite(&n, 4, 1, f) == 1;
    for (const auto& s : progs) {
        const uint32_t len = (uint32_t)s.first.size(), ctrl = s.second.ctrl | (s.second.undrawn ? 1u << 31 : 0u);
        if (!ok) break;
        ok = fwrite(&len, 4, 1, f) == 1 && fwrite(&ctrl, 4, 1, f) == 1 && fwrite(s.first.data(), 1, len, f) == len;
    }
    ok = !fclose(f) && ok;
    if (!ok || !MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileA(tmp.c_str());
}

/* <cache>.precompiled: built for this version (loading_screen.cpp's gate reads the first line). */
static void marker_write(const std::string& cache, const uint32_t stats[3])
{
    FILE* f = fopen((cache + ".precompiled").c_str(), "wb");
    if (!f) return;
    fprintf(f, "%s\n%u compiled, %u had, %u failed\n", AR_SHADERS_FOR, stats[0], stats[1], stats[2]);
    fclose(f);
}

/* The vertex pass (EDGE's lighting on the GPU) is built beside the programs, on a thread of its own: one more
 * program in the progress. */
static volatile LONG s_vp_done;
static uint32_t s_pc_done, s_pc_total;   /* the programs' last progress */

static void compile_progress(uint32_t done, uint32_t total)
{
    static DWORD last;
    s_pc_done = done;
    s_pc_total = total;
    const DWORD now = GetTickCount();
    const uint32_t d = done + (uint32_t)s_vp_done, t = total + 1;
    if (d < t && now - last < 250) return;
    last = now;
    printf("precompile: compile %u %u\n", d, t);
}

/* The vertex pass's text: the game's DLL has it in the Kit (loaded for that alone, nothing of it run but the
 * function that returns it), the program itself otherwise. NULL, with why, if there is none. PORT_GAME_MODULE
 * (CMakeLists.txt, this file's own definition): PS3_GAME_MODULE_HOST reaches only the runtime's sources, and
 * with it the Kit's exe was linked against the program's text, which is in the DLL. */
#ifdef PORT_GAME_MODULE
extern "C" int game_module_where(wchar_t* path, size_t n);
static const char* vertex_pass_text(char* why, size_t why_len)
{
    wchar_t p[MAX_PATH + 64];
    if (!game_module_where(p, sizeof p / sizeof p[0])) { snprintf(why, why_len, "no game DLL"); return NULL; }
    HMODULE dll = LoadLibraryExW(p, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!dll) { snprintf(why, why_len, "the game DLL did not load (%lu)", GetLastError()); return NULL; }
    typedef const char* (*VertexPassFn)(void);
    const VertexPassFn f = (VertexPassFn)(void*)GetProcAddress(dll, "ascension_game_vertex_pass");
    if (!f) { snprintf(why, why_len, "the game DLL is from before the vertex pass's precompile"); return NULL; }
    return f();      /* the DLL stays loaded: the text is its constant */
}
#else
extern "C" const char* edge_gpul_vertex_pass_hlsl(void);
static const char* vertex_pass_text(char* why, size_t why_len)
{
    (void)why; (void)why_len;
    return edge_gpul_vertex_pass_hlsl();
}
#endif

struct VertexPassJob {
    const char* text;
    int rc, compiled;
    double seconds;
    char why[600];
};
static DWORD WINAPI vertex_pass_worker(LPVOID arg)
{
    VertexPassJob* j = (VertexPassJob*)arg;
    const DWORD t0 = GetTickCount();
    j->rc = rsx_d3d12_precompile_vertex_pass(j->text, &j->compiled, j->why, sizeof j->why);
    j->seconds = (GetTickCount() - t0) / 1000.0;
    InterlockedExchange(&s_vp_done, 1);
    return 0;
}

/* The game's PSARC archives, sorted, the folder of each, and their bytes in all. False, said as "<tag>: error ...",
 * when there are none. */
static bool game_archives(const char* tag, std::vector<std::string>& arcs, std::vector<std::string>& arc_dir,
                          uint64_t* arc_bytes)
{
    /* The archives where the game opens them, /dev_hdd0/game/<id>/USRDIR (game_title.h), then through the vfs link, then beside
     * the ELF. Not the ELF's folder first: a game folder with only GOWA.SELF has it decrypted into the port's own
     * folder (launcher.cpp, game_refresh), and paths.elf names that copy, beside no archive (issue #9's Kit). */
    const char* hdd0 = ps3_settings_str("paths", "hdd0", "PS3_HDD0_ROOT", NULL);
    const char* vfs = ps3_settings_str("paths", "vfs", "PS3_VFS_ROOT", NULL);
    const char* elf = ps3_settings_str("paths", "elf", NULL, NULL);
    std::vector<std::string> dirs;
    if (hdd0 && *hdd0) dirs.push_back(std::string(hdd0) + "\\game\\" + game_title_of_vfs(vfs)->id + "\\USRDIR");
    if (vfs && *vfs) dirs.push_back(std::string(vfs) + "\\PS3_GAME\\USRDIR");
    if (elf && *elf) {
        const std::string e(elf);
        const size_t slash = e.find_last_of("/\\");
        dirs.push_back(slash == std::string::npos ? std::string(".") : e.substr(0, slash));
    }
    if (dirs.empty()) {
        printf("%s: error the game's folder is not set\n", tag);
        return false;
    }
    /* Every PSARC of those folders, one of each name, from the first folder that has it: a disc's base archives are
     * on the disc and its update's TPPS ones in the update's folder; for an HDD game the two are one folder. */
    {
        std::vector<std::pair<std::string, std::string>> all;
        std::unordered_set<std::string> seen;
        for (const std::string& d : dirs) {
            WIN32_FIND_DATAA fd;
            HANDLE fh = FindFirstFileA((d + "\\*.PSARC").c_str(), &fd);
            if (fh == INVALID_HANDLE_VALUE) continue;
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                std::string key(fd.cFileName);
                for (char& c : key) c = (char)toupper((unsigned char)c);
                if (seen.insert(key).second) all.push_back({ fd.cFileName, d });
            } while (FindNextFileA(fh, &fd));
            FindClose(fh);
        }
        std::sort(all.begin(), all.end());
        for (const auto& x : all) {
            arcs.push_back(x.first);
            arc_dir.push_back(x.second);
        }
    }
    if (arcs.empty()) {
        std::string where;
        for (const std::string& d : dirs) where += (where.empty() ? "" : ", ") + d;
        printf("%s: error no PSARC archives in %s\n", tag, where.c_str());
        return false;
    }
    *arc_bytes = 0;
    for (size_t a = 0; a < arcs.size(); a++) {
        WIN32_FILE_ATTRIBUTE_DATA fa;
        if (GetFileAttributesExA((arc_dir[a] + "\\" + arcs[a]).c_str(), GetFileExInfoStandard, &fa))
            *arc_bytes += (uint64_t)fa.nFileSizeHigh << 32 | fa.nFileSizeLow;
    }
    return true;
}

/* Each WAD and AS entry of the archives, unpacked, archive by archive and each in the order its entries lie (the
 * game's folder may be on a hard disk), to scan. Says "<tag>: read <n> <of> <name>" at each archive. */
template <typename Scan>
static void read_archives(const char* tag, const std::vector<std::string>& arcs, const std::vector<std::string>& arc_dir,
                          Scan scan)
{
    std::vector<uint8_t> buf, span;
    for (size_t a = 0; a < arcs.size(); a++) {
        printf("%s: read %u %u %s\n", tag, (unsigned)a + 1, (unsigned)arcs.size(), arcs[a].c_str());
        HANDLE f = CreateFileA((arc_dir[a] + "\\" + arcs[a]).c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                               FILE_FLAG_SEQUENTIAL_SCAN, NULL);
        if (f == INVALID_HANDLE_VALUE) continue;
        std::vector<PsarcEntry> ents;
        std::vector<uint32_t> zs;
        uint32_t block = 0;
        if (psarc_toc(f, ents, zs, &block) && psarc_read(f, ents[0], zs, block, buf, span)) {
            size_t s = 0;
            for (size_t k = 1; k < ents.size(); k++) {   /* the manifest: one name a line */
                size_t e = s;
                while (e < buf.size() && buf[e] != '\n') e++;
                if (s < buf.size()) ents[k].name.assign((const char*)buf.data() + s, e - s);
                s = e + 1;
            }
            std::vector<const PsarcEntry*> want;
            for (size_t k = 1; k < ents.size(); k++) {
                const std::string& nm = ents[k].name;
                const size_t l = nm.size();
                if ((l > 4 && !_stricmp(nm.c_str() + l - 4, ".WAD")) || (l > 3 && !_stricmp(nm.c_str() + l - 3, ".AS")))
                    want.push_back(&ents[k]);
            }
            std::sort(want.begin(), want.end(), [](const PsarcEntry* x, const PsarcEntry* y) { return x->off < y->off; });
            for (const PsarcEntry* e : want)
                if (psarc_read(f, *e, zs, block, buf, span)) scan(buf, e->name);
        }
        CloseHandle(f);
    }
}

extern "C" int gowa_precompile(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    /* Beside the player, who may be doing something else meanwhile; from the gate before the game
     * (loading_screen.cpp) the player is waiting for it. */
    if (!getenv("GOWA_PRECOMPILE_FOREGROUND")) SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    const DWORD t0 = GetTickCount();
    std::vector<std::string> arcs, arc_dir;   /* the names, sorted, and the folder of each */
    uint64_t arc_bytes = 0;
    if (!game_archives("precompile", arcs, arc_dir, &arc_bytes)) return 1;
    char why[256] = "";
    if (rsx_d3d12_precompile_open(why, sizeof why) != 0) {   /* before 7 GB are read for nothing */
        printf("precompile: error %s\n", why);
        return 1;
    }
    /* the vertex pass meanwhile: the archives' reading and the programs take longer than its one compile */
    static VertexPassJob vp;
    vp.text = vertex_pass_text(vp.why, sizeof vp.why);
    HANDLE vp_thread = vp.text ? CreateThread(NULL, 0, vertex_pass_worker, &vp, 0, NULL) : NULL;
    if (!vp_thread) {
        if (vp.text) snprintf(vp.why, sizeof vp.why, "no thread for it");
        vp.rc = -1;
        InterlockedExchange(&s_vp_done, 1);
    }
    struct VpJoin {   /* every way out waits for it: it writes the cache */
        HANDLE h;
        ~VpJoin() { if (h) { WaitForSingleObject(h, INFINITE); CloseHandle(h); } }
    } vp_join = { vp_thread };
    const std::string sc = cache_file();
    std::unordered_set<std::string> found;
    const bool listed = !sc.empty() && vp_list_read(sc + ".vprogs", (uint32_t)arcs.size(), arc_bytes, found);
    if (!listed) {
        /* The fragment programs in the same reading, for the pixel shaders' build (gowa_prebuild): it then reads no
         * archive. */
        FpScan scan;
        read_archives("precompile", arcs, arc_dir, [&](const std::vector<uint8_t>& d, const std::string&) {
            scan_vps(d, found);
            scan.add(d);
        });
        const FpMap fps = scan.done();
        if (!sc.empty() && !found.empty()) vp_list_write(sc + ".vprogs", (uint32_t)arcs.size(), arc_bytes, found);
        if (!sc.empty() && !fps.empty()) fp_list_write(sc + ".fprogs", (uint32_t)arcs.size(), arc_bytes, fps);
    }
    scan_elf(&found, NULL);
    gowa_camera_registers();
    printf("precompile: found %u\n", (unsigned)found.size());
    std::vector<const uint8_t*> ptr;
    std::vector<uint32_t> len;
    for (const std::string& s : found) {
        ptr.push_back((const uint8_t*)s.data());
        len.push_back((uint32_t)s.size());
    }
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const int threads = std::max(1, std::min(16, (int)si.dwNumberOfProcessors - 1));
    uint32_t stats[3] = {};
    if (rsx_d3d12_precompile_vertex_programs(ptr.data(), len.data(), (uint32_t)ptr.size(), threads, compile_progress,
                                             stats, why, sizeof why) != 0) {
        printf("precompile: error %s\n", why);
        return 1;
    }
    /* the vertex pass, if it is still being compiled: it lands in the cache's journal after the pack, which the
     * game's start reads as well */
    while (vp_join.h && WaitForSingleObject(vp_join.h, 250) == WAIT_TIMEOUT) compile_progress(s_pc_done, s_pc_total);
    if (vp.rc == 0) {
        stats[vp.compiled ? 0 : 1]++;
        printf("precompile: vertex pass %s in %.1f s\n", vp.compiled ? "compiled" : "already built", vp.seconds);
    } else {
        /* not a failure of the precompile: the game compiles it at its first lit draw, as before */
        printf("precompile: vertex pass left to the game: %s\n", vp.why);
    }
    compile_progress(s_pc_done, s_pc_total);
    if (!sc.empty()) marker_write(sc, stats);
    printf("precompile: done %u %u %u %.0f\n", stats[0], stats[1], stats[2], (GetTickCount() - t0) / 1000.0);
    return 0;
}

/* ---------------------------------------------------------------------------------------------------------------
 * The pixel shaders ahead of play (graphics.shader_prebuild): Ascension-R.exe --prebuild-pixel-shaders
 * [--settings <file>], as the launcher's "Build all shaders now" runs it (launcher.cpp, pb_start), on every thread but
 * one. The fragment programs of the archives (<cache>.fprogs, from the vertex programs' reading or read here) into
 * <cache>.dxil.prebuilt, each in the text a draw of it makes with no alpha test or sign expansion, some with a depth comparison too
 * (rsx_d3d12_prebuild_fragment_programs), those it has passed over. The game reads the file when its store has not a
 * source. <cache>.dxil.prebuilt.done says the version it was finished for. Not while the game plays: built beside it,
 * on six cores, it took 7% of the frames and would have taken hours (docs/notes/2026-11-18-pixel-shader-prebuild-step2.md).
 *
 * Progress, one line each on stdout:
 *   prebuild: read <archive n> <of> <name>
 *   prebuild: found <programs>
 *   prebuild: compile <done> <of>
 *   prebuild: done <compiled> <had> <failed> <seconds>
 *   prebuild: error <why>
 * ------------------------------------------------------------------------------------------------------------- */
static void prebuild_progress(uint32_t done, uint32_t total)
{
    static DWORD last;
    static uint32_t last_done = UINT32_MAX;
    const DWORD now = GetTickCount();
    if (done < total && (now - last < 500 || done == last_done)) return;   /* a line when it moves */
    last = now;
    last_done = done;
    printf("prebuild: compile %u %u\n", done, total);
}

extern "C" int gowa_prebuild(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (!getenv("GOWA_PRECOMPILE_FOREGROUND")) SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    const DWORD t0 = GetTickCount();
    const std::string sc = cache_file();
    if (sc.empty()) {
        printf("prebuild: error no shader cache in the settings (graphics.shader_cache)\n");
        return 1;
    }
    std::vector<std::string> arcs, arc_dir;
    uint64_t arc_bytes = 0;
    if (!game_archives("prebuild", arcs, arc_dir, &arc_bytes)) return 1;
    FpMap found;
    if (!fp_list_read(sc + ".fprogs", (uint32_t)arcs.size(), arc_bytes, found)) {
        FpScan scan;
        read_archives("prebuild", arcs, arc_dir, [&](const std::vector<uint8_t>& d, const std::string&) { scan.add(d); });
        found = scan.done();
        if (!found.empty()) fp_list_write(sc + ".fprogs", (uint32_t)arcs.size(), arc_bytes, found);
    }
    scan_elf(NULL, &found);
    const FpBatch b(found);
    printf("prebuild: found %u\n", (unsigned)b.ptr.size());
    printf("prebuild: %u more that no draw takes, left out\n", b.left_out);
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const int lp = (int)si.dwNumberOfProcessors;
    const int threads = std::max(1, std::min(16, lp - 1));
    uint32_t stats[3] = {};
    char why[320] = "";
    if (rsx_d3d12_prebuild_fragment_programs(b.ptr.data(), b.len.data(), b.ctrl.data(), b.depth.data(),
                                             (uint32_t)b.ptr.size(), threads, 0, prebuild_progress, stats, why, sizeof why) != 0) {
        printf("prebuild: error %s\n", why);
        return 1;
    }
    FILE* f = fopen((sc + ".dxil.prebuilt.done").c_str(), "wb");
    if (f) {
        fprintf(f, "%s\n%u found, %u left out, %u compiled, %u had, %u failed\n", AR_SHADERS_FOR, (unsigned)found.size(),
                b.left_out, stats[0], stats[1], stats[2]);
        fclose(f);
    }
    printf("prebuild: done %u %u %u %.0f\n", stats[0], stats[1], stats[2], (GetTickCount() - t0) / 1000.0);
    return 0;
}

/* --list-pixel-shaders <file> [--settings <file>]: the fragment programs of the archives for a study of which are
 * drawn. "W <name>" a file of the archives, then a line a program in it, in its order: its id, its source's key and
 * length in the shader cache, and its entry's name; one more for the text that compares depth where there is one. */
extern "C" int gowa_list_pixel_shaders(const char* path)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    std::vector<std::string> arcs, arc_dir;
    uint64_t arc_bytes = 0;
    if (!game_archives("list", arcs, arc_dir, &arc_bytes)) return 1;
    FILE* f = fopen(path, "wb");
    if (!f) {
        printf("list: error cannot write %s\n", path);
        return 1;
    }
    struct Src { uint64_t id, key[2]; uint32_t len[2]; };
    std::unordered_map<std::string, Src> srcs;   /* a program's, made once */
    read_archives("list", arcs, arc_dir, [&](const std::vector<uint8_t>& d, const std::string& name) {
        fprintf(f, "W %s\n", name.c_str());
        walk_fps(d, [&](std::string&& prog, uint32_t ctrl, size_t h) {
            const auto got = srcs.try_emplace(prog);
            Src& s = got.first->second;
            if (got.second) {
                const uint8_t* u = (const uint8_t*)prog.data();
                const uint32_t n = (uint32_t)prog.size();
                const uint16_t depth = fp_depth_units(prog);
                s.id = rsx_d3d12_fragment_program_id(u, n);
                for (int k = 0; k < 2; k++)
                    if ((k && !depth) ||
                        !rsx_d3d12_fragment_program_source(u, n, ctrl, k ? depth : 0, &s.key[k], &s.len[k]))
                        s.len[k] = 0;
            }
            const std::string e = entry_name(d, h);
            for (int k = 0; k < 2; k++)
                if (s.len[k])
                    fprintf(f, "%016llx %016llx %u %s\n", (unsigned long long)s.id, (unsigned long long)s.key[k],
                            s.len[k], e.empty() ? "-" : e.c_str());
        });
    });
    fclose(f);
    printf("list: done %u\n", (unsigned)srcs.size());
    return 0;
}

/* ---------------------------------------------------------------------------------------------------------------
 * The GPU driver's cache ahead of play (graphics.driver_warm): Ascension-R.exe --warm-driver [--settings <file>], after
 * the two builds. What those compile is DXIL, which the driver compiles again the first time a pipeline has it: here
 * that is done for the cache's vertex programs, and with "all" for the pixel programs built ahead too
 * (rsx_d3d12_warm_driver; docs/notes/2026-12-22-driver-cache-warm.md). A driver update begins the driver's cache again,
 * so <cache>.warmed says for which GPU and driver it was done, for which version, and how much:
 *   <AR_SHADERS_FOR> <vertex|all> <vendor>:<device> <driver>
 *
 * Progress, one line each on stdout:
 *   warm: compile <done> <of>
 *   warm: done <vertex> <pixel> <failed> <seconds>
 *   warm: stopped
 *   warm: error <why>
 * ------------------------------------------------------------------------------------------------------------- */
static int file_line(const std::string& path, char* line, int n)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return 0;
    const int got = fgets(line, n, f) != NULL;
    fclose(f);
    if (got) line[strcspn(line, "\r\n")] = 0;
    return got;
}

/* What graphics.driver_warm asks for: 0 nothing, 1 the vertex programs, 2 the pixel programs too. */
static int warm_wanted(void)
{
    const char* v = ps3_settings_str("graphics", "driver_warm", "GOWA_DRIVER_WARM", "vertex");
    return ps3_settings_ieq(v, "all") ? 2 : ps3_settings_ieq(v, "off") || !strcmp(v, "0") ? 0 : 1;
}

/* The pixel programs built ahead are all there for this version: until then "all" does the vertex programs, and the
 * pixel programs once they are. */
static int warm_level(const std::string& cache)
{
    int l = warm_wanted();
    char line[128];
    if (l == 2 && !(rsx_d3d12_prebuilt_current(cache.c_str()) &&
                    file_line(cache + ".dxil.prebuilt.done", line, sizeof line) &&
                    !strcmp(line, AR_SHADERS_FOR)))
        l = 1;
    return l;
}

static std::string warm_line(int level, const char* driver)
{
    return std::string(AR_SHADERS_FOR " ") + (level == 2 ? "all " : "vertex ") + driver;
}

/* 1 if the driver's cache is still to fill for this version, GPU and driver. No device needed (the start's gate, the
 * launcher). */
extern "C" int gowa_warm_needed(void)
{
    const std::string sc = cache_file();
    if (sc.empty()) return 0;
    const int level = warm_level(sc);
    char id[96], line[256];
    if (!level || !rsx_d3d12_driver_id(id, sizeof id)) return 0;
    if (!file_line(sc + ".warmed", line, sizeof line)) return 1;
    return line != warm_line(level, id) && line != warm_line(2, id);
}

/* The gate's event (its name in GOWA_WARM_STOP), set when the player wants to play now: this process is asked to end,
 * not killed, as the driver still writes its cache. */
static HANDLE s_warm_stop;

static int warm_progress(uint32_t done, uint32_t total)
{
    static DWORD last;
    const DWORD now = GetTickCount();
    if (done >= total || now - last >= 250) {
        last = now;
        printf("warm: compile %u %u\n", done, total);
    }
    return !s_warm_stop || WaitForSingleObject(s_warm_stop, 0) != WAIT_OBJECT_0;
}

static void warm_mark(const std::string& cache, int level, const char* what)
{
    char id[96];
    if (!rsx_d3d12_driver_id(id, sizeof id)) return;
    FILE* f = fopen((cache + ".warmed").c_str(), "wb");
    if (!f) return;
    fprintf(f, "%s\n%s\n", warm_line(level, id).c_str(), what);
    fclose(f);
}

/* It failed: not again at every start, but for another version or driver, or after Clear shaders. */
extern "C" void gowa_warm_give_up(const char* why)
{
    const std::string sc = cache_file();
    if (!sc.empty()) warm_mark(sc, warm_level(sc), why);
}

extern "C" int gowa_warm(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (!getenv("GOWA_PRECOMPILE_FOREGROUND")) SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    const DWORD t0 = GetTickCount();
    const std::string sc = cache_file();
    if (sc.empty()) {
        printf("warm: error no shader cache in the settings (graphics.shader_cache)\n");
        return 1;
    }
    const int level = warm_level(sc);
    if (!level) {
        printf("warm: error graphics.driver_warm is off\n");
        return 1;
    }
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const int threads = std::max(1, std::min(16, (int)si.dwNumberOfProcessors - 1));
    uint32_t stats[3] = {};
    char why[256] = "", what[96];
    if (const char* ev = getenv("GOWA_WARM_STOP")) s_warm_stop = OpenEventA(SYNCHRONIZE, FALSE, ev);
    /* The fragment programs' list, which the pixel shaders' build has just used: which are drawn with two targets. */
    std::vector<std::string> arcs, arc_dir;
    uint64_t arc_bytes = 0;
    FpMap found;
    if (level == 2 && game_archives("warm", arcs, arc_dir, &arc_bytes) &&
        fp_list_read(sc + ".fprogs", (uint32_t)arcs.size(), arc_bytes, found))
        scan_elf(NULL, &found);
    const FpBatch b(found);
    const int r = rsx_d3d12_warm_driver(level == 2, b.ptr.data(), b.len.data(), b.ctrl.data(), b.depth.data(),
                                        (uint32_t)b.ptr.size(), threads, warm_progress, stats, why, sizeof why);
    if (r) {
        if (r < 0) printf("warm: error %s\n", why);
        else       printf("warm: stopped\n");
        return 1;
    }
    snprintf(what, sizeof what, "%u vertex, %u pixel, %u failed", stats[0], stats[1], stats[2]);
    warm_mark(sc, level, what);
    printf("warm: done %u %u %u %.0f\n", stats[0], stats[1], stats[2], (GetTickCount() - t0) / 1000.0);
    return 0;
}
