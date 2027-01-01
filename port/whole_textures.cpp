/*
 * The whole versions of the textures the game first draws small (whole_textures.h): the table of where they are, and
 * the reading of pieces of files in the game's archives (PSARC 1.4, zlib). An archive's files are packed in blocks of
 * 64 KB each on its own, so a texture is a few blocks, not the 145 MB of its .TS.
 */
#include "whole_textures.h"

#include <windows.h>
#include <string.h>
#include <wchar.h>
#include <algorithm>
#include <memory>
#include <mutex>
#include <unordered_map>

#include "rsx_tex_replace.h"
#include "third_party/zlib/zlib.h"

namespace {

#include "texture_streams.inc"
const int k_n = (int)(sizeof k_streams / sizeof k_streams[0]);

uint64_t be(const uint8_t* p, int n)
{
    uint64_t v = 0;
    while (n--) v = v << 8 | *p++;
    return v;
}

struct Archive {
    HANDLE f = INVALID_HANDLE_VALUE;
    uint32_t block = 0;
    std::vector<uint32_t> packed;       /* each block's size in the archive; 0: stored as it is */
    Archive() = default;
    Archive(const Archive&) = delete;
    Archive& operator=(const Archive&) = delete;
    ~Archive() { if (f != INVALID_HANDLE_VALUE) CloseHandle(f); }
};
struct Entry { std::shared_ptr<Archive> a; uint64_t first = 0, size = 0, at = 0; };

std::mutex s_mu;
std::wstring s_usrdir;
bool s_opened;
std::unordered_map<std::string, Entry> s_entries;   /* by the name in capitals: the .WAD, .AS and .TS */

bool read_at(HANDLE f, uint64_t at, void* to, size_t n)
{
    OVERLAPPED o;                       /* its own place: two threads read one archive */
    memset(&o, 0, sizeof o);
    o.Offset = (DWORD)at;
    o.OffsetHigh = (DWORD)(at >> 32);
    DWORD got = 0;
    return ReadFile(f, to, (DWORD)n, &got, &o) && got == n;
}

/* n bytes of a file in an archive, from off. */
bool read_part(const Entry& e, uint64_t off, size_t n, uint8_t* to)
{
    const Archive& a = *e.a;
    if (off > e.size || n > e.size - off) return false;
    uint64_t at = e.at, b = e.first;
    const uint64_t skip = off / a.block;
    if (b + (off + n + a.block - 1) / a.block > a.packed.size()) return false;
    for (uint64_t i = 0; i < skip; i++, b++) at += a.packed[(size_t)b] ? a.packed[(size_t)b] : a.block;
    std::vector<uint8_t> in(a.block), out(a.block);
    for (uint64_t pos = skip * a.block; n; b++, pos += a.block) {
        const size_t whole = (size_t)(std::min)((uint64_t)a.block, e.size - pos);
        const uint32_t z = a.packed[(size_t)b];
        const size_t take = z ? z : whole;
        if (take > in.size() || !read_at(a.f, at, in.data(), take)) return false;
        const bool head = take >= 2 && in[0] == 0x78 && (in[1] == 0xDA || in[1] == 0x9C || in[1] == 0x01 || in[1] == 0x5E);
        const uint8_t* p = in.data();
        if (z && !(take == whole && !head)) {
            uLongf got = (uLongf)out.size();
            z_stream s;
            memset(&s, 0, sizeof s);
            s.next_in = in.data();
            s.avail_in = (uInt)take;
            s.next_out = out.data();
            s.avail_out = (uInt)got;
            if (inflateInit(&s) != Z_OK) return false;
            const int r = inflate(&s, Z_FINISH);
            got = s.total_out;
            inflateEnd(&s);
            if (r != Z_STREAM_END || got != whole) return false;
            p = out.data();
        }
        const size_t from = (size_t)(off - pos), len = (std::min)(n, whole - from);
        memcpy(to, p + from, len);
        to += len;
        off += len;
        n -= len;
        at += z ? z : a.block;
    }
    return true;
}

/* A texture's id: rsx_tex_id's, of blocks. */
uint64_t id_of(const uint8_t* p, size_t n, uint32_t fmt, uint32_t w, uint32_t h)
{
    return rsx_tex_xxh64(p, n, (uint64_t)fmt << 48 | (uint64_t)w << 24 | h);
}

void upper(std::string* s) { for (char& c : *s) if (c >= 'a' && c <= 'z') c -= 32; }

/* An archive's table, and its .WAD, .AS and .TS taken into s_entries. */
void open_archive(const std::wstring& path)
{
    auto a = std::make_shared<Archive>();
    a->f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    uint8_t h[32];
    if (a->f == INVALID_HANDLE_VALUE || !read_at(a->f, 0, h, sizeof h) || memcmp(h, "PSAR", 4) || memcmp(h + 8, "zlib", 4))
        return;
    const uint64_t toc = be(h + 12, 4), size = be(h + 16, 4), n = be(h + 20, 4), block = be(h + 24, 4);
    if (toc <= 32 || toc > (16u << 20) || size < 30 || size > 256 || !n || n * size > toc - 32 || block < 1024 ||
        block > (16u << 20))
        return;
    std::vector<uint8_t> t((size_t)toc - 32);
    if (!read_at(a->f, 32, t.data(), t.size())) return;
    a->block = (uint32_t)block;
    const int bytes = block <= 65536 ? 2 : block <= 16777216 ? 3 : 4;
    for (size_t at = (size_t)(n * size); at + bytes <= t.size(); at += bytes)
        a->packed.push_back((uint32_t)be(&t[at], bytes));
    auto entry = [&](uint64_t i) {
        const uint8_t* e = &t[(size_t)(i * size)];
        Entry x;
        x.a = a;
        x.first = be(e + 16, 4);
        x.size = be(e + 20, 5);
        x.at = be(e + 25, 5);
        return x;
    };
    const Entry list = entry(0);
    if (!list.size || list.size > (16u << 20)) return;
    std::string names((size_t)list.size, '\0');
    if (!read_part(list, 0, names.size(), (uint8_t*)&names[0])) return;
    uint64_t i = 1;
    for (size_t at = 0; at < names.size() && i < n; i++) {
        size_t end = names.find('\n', at);
        if (end == std::string::npos) end = names.size();
        std::string name = names.substr(at, end - at);
        at = end + 1;
        upper(&name);
        const size_t dot = name.rfind('.');
        if (dot == std::string::npos) continue;
        const std::string ext = name.substr(dot);
        if (ext == ".WAD" || ext == ".AS" || ext == ".TS") s_entries.emplace(name, entry(i));
    }
}

/* The file as the archives have it; the first time, they are opened. */
bool find(std::string name, Entry* e)
{
    std::lock_guard<std::mutex> lk(s_mu);
    if (!s_opened) {
        s_opened = true;
        std::vector<std::wstring> all;
        WIN32_FIND_DATAW fd;
        HANDLE f = FindFirstFileW((s_usrdir + L"\\*.PSARC").c_str(), &fd);
        if (f != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && _wcsnicmp(fd.cFileName, L"TPPS", 4))
                    all.push_back(fd.cFileName);
            } while (FindNextFileW(f, &fd));
            FindClose(f);
        }
        std::sort(all.begin(), all.end());
        for (const std::wstring& a : all) open_archive(s_usrdir + L"\\" + a);
    }
    upper(&name);
    auto it = s_entries.find(name);
    if (it == s_entries.end()) return false;
    *e = it->second;
    return true;
}

}  // namespace

void whole_textures_each(const std::function<void(int, const WholeTex&)>& one)
{
    for (int i = 0; i < k_n; i++) one(i, k_streams[i]);
}

uint64_t whole_textures_bytes(void) { return k_stream_most * 2; }

const WholeTex& whole_texture(int i) { return k_streams[i]; }

void whole_textures_from(const std::wstring& usrdir)
{
    std::lock_guard<std::mutex> lk(s_mu);
    s_usrdir = usrdir;
    s_opened = false;
    s_entries.clear();
}

bool whole_texture_read(int i, uint32_t* form, uint32_t* levels, std::vector<uint8_t>* chain, std::string* why)
{
    const WholeTex& t = k_streams[i];
    return whole_texture_read(t, k_stream_files[t.file], form, levels, chain, why);
}

bool whole_texture_read(const WholeTex& t, const std::string& file, uint32_t* form, uint32_t* levels,
                        std::vector<uint8_t>* chain, std::string* why)
{
    const uint32_t unit = t.fmt == 0x86 ? 8 : 16;
    *form = t.fmt == 0x86 ? RSX_TEXPIC_BC1 : t.fmt == 0x87 ? RSX_TEXPIC_BC2 : RSX_TEXPIC_BC3;
    Entry rest, stream;
    if (!find(file, &rest) || !find(file.substr(0, file.rfind('.')) + ".TS", &stream)) {
        *why = file + " is not in the game's archives";
        return false;
    }
    /* The game rounds a level's blocks down, D3D12 up: the same at the sizes the game has, and the chain ends before a
     * level where they are not. */
    size_t first = 0, above = 0, all = 0;
    uint32_t n = 0;
    for (; n < t.levels; n++) {
        const uint32_t w = (std::max)(1, t.w >> n), h = (std::max)(1, t.h >> n);
        const size_t size = (size_t)(std::max)(1u, w / 4) * (std::max)(1u, h / 4) * unit;
        if (size != (size_t)((w + 3) / 4) * ((h + 3) / 4) * unit) break;
        if (!n) first = size;
        if (n < t.top) above += size;
        all += size;
    }
    if (n < t.top || (t.w & 3) || (t.h & 3)) { *why = "a size this cannot take"; return false; }
    chain->resize(all);
    if (!read_part(stream, t.stream, above, chain->data()) ||
        (all > above && !read_part(rest, t.rest, all - above, chain->data() + above))) {
        *why = file + " cannot be read";
        return false;
    }
    /* What was read has to be the textures the table is of: both parts go by their ids. */
    if (id_of(chain->data(), first, t.fmt, t.w, t.h) != t.whole) { *why = file + " is another release's"; return false; }
    const uint32_t sw = (std::max)(1, t.w >> t.top), sh = (std::max)(1, t.h >> t.top);
    const size_t held = (size_t)((sw + 3) / 4) * ((sh + 3) / 4) * unit;
    if (n > t.top && id_of(chain->data() + above, held, t.fmt, sw, sh) != t.part) {
        *why = file + " is another release's";
        return false;
    }
    *levels = n;
    return true;
}
