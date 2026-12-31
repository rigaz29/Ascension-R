/*
 * Ascension-R -- what a session leaves behind when something goes wrong
 *
 * Everyone builds this port on their own PC, with their own GPU and driver, and the problems worth
 * knowing about are the ones that do not happen on the machine it was written on.
 *
 *  - At the start of a session's log: the build, Windows, the CPU, the memory, each GPU with its
 *    driver, the display and the game's version.
 *  - The freeze watch: no new frame for GOWA_FREEZE_WATCH seconds (15; 0 = off) and what each guest
 *    thread is inside, the polling loops they spin in, the SPURS scheduler's workloads, and each host
 *    thread's CPU and stack, go in the log; once more at four times that. A game that froze and was
 *    closed by force says nothing otherwise.
 *  - How a session ended, read back from its log, so the launcher can offer a report for one that
 *    did not end normally.
 *  - DLLs in the process that are neither Windows' nor the port's ("[dlls]" lines), and such files beside
 *    the exe: ReShade, OptiScaler and overlays change what is drawn and crash in ways that look like the port's.
 *  - What held the frame rate back: the GPU's and the game's threads' loads, from the log's "[load]"
 *    lines (one every 10 s, RSX_LOAD_LOG), summed up in the report as "Load:".
 *  - The report: a zip beside the logs, for the player to attach to an issue. Nothing is sent from
 *    here. It holds no file of the game. Folder paths and the account's name are hidden. Saves come
 *    only when asked for, without the game's own images and sounds. missed_code.txt stays out: its
 *    rows start with bytes of the game's code.
 *
 * `Ascension-R --report [--with-saves]` makes one without the window.
 */
#include "report.h"
#include "version.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <dxgi.h>
#include <winevt.h>
#include <intrin.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <algorithm>
#include <string>
#include <utility>
#include <vector>
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "wevtapi.lib")
#pragma comment(lib, "version.lib")

#include "game_find.h"
#include "game_title.h"
#include "mods.h"
#include "ps3emu/ps3_settings.h"

#ifndef GOWA_PORT_COMMIT
#define GOWA_PORT_COMMIT "unknown"
#endif
#ifndef GOWA_FORK_COMMIT
#define GOWA_FORK_COMMIT "unknown"
#endif

extern "C" unsigned cellGcm_flip_request_count(void);
extern "C" const char* g_hle_inflight[64];
extern "C" void ppu_report_guest_lrs(void);
extern "C" int gowa_cpu_kind(void);                     /* cpu_check.c */
extern "C" void gowa_poll_report(void);                /* poll_wait.cpp: the polling loops the guest threads are in */
extern "C" void spurs_debug_dump(const char* why);    /* cellSpurs.c: the SPURS scheduler's state */
extern "C" int rsx_d3d12_backend_generating(void);   /* rsx_d3d12_backend.c: frame generation runs */
extern "C" int rsx_d3d12_backend_gpu_stuck(void);    /* and the GPU's queue has stopped */
extern "C" int rsx_d3d12_prebuilt_current(const char* cache);   /* and the pixel shaders' file is of this build's form */

static std::string s_session_log;   /* this session's, "" when a script took the output */

static std::string narrow(const wchar_t* w)
{
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (n <= 1) return std::string();
    std::string s((size_t)n - 1, 0);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, NULL, NULL);
    return s;
}

static std::wstring wide(const std::string& s)
{
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, NULL, 0);
    if (n <= 1) return std::wstring();
    std::wstring w((size_t)n - 1, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    return w;
}

static std::string strf(const char* fmt, ...)
{
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    return b;
}

static std::string exe_path(void)
{
    char p[1100];
    const DWORD n = GetModuleFileNameA(NULL, p, sizeof p);
    return n && n < sizeof p ? std::string(p) : std::string();
}

static std::string dir_of(const std::string& p)
{
    const size_t i = p.find_last_of("\\/");
    return i == std::string::npos ? std::string() : p.substr(0, i);
}

static std::string base_of(const std::string& p)
{
    const size_t i = p.find_last_of("\\/");
    return i == std::string::npos ? p : p.substr(i + 1);
}

static std::string logs_dir(void)
{
    const std::string d = dir_of(ps3_settings_path());
    return (d.empty() ? std::string(".") : d) + "\\logs";
}

/* The identity of the build, in the log and in a report: a stack from another build reads wrong. */
static uint32_t exe_stamp(void)
{
    const uint8_t* b = (const uint8_t*)GetModuleHandleA(NULL);
    const IMAGE_NT_HEADERS* n = (const IMAGE_NT_HEADERS*)(b + ((const IMAGE_DOS_HEADER*)b)->e_lfanew);
    return n->FileHeader.TimeDateStamp;
}

void gowa_where(const void* a, char* out, size_t n)
{
    HMODULE m = NULL;
    char mod[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)a, &m) && m)
        GetModuleFileNameA(m, mod, sizeof mod);
    const char* b = strrchr(mod, '\\');
    snprintf(out, n, "%s+0x%llX", b ? b + 1 : mod, (unsigned long long)((uintptr_t)a - (uintptr_t)m));
}

/* --- the system ------------------------------------------------------------- */
static void gpu_lines(std::string& s)
{
    IDXGIFactory1* f = NULL;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&f)) || !f) return;
    IDXGIAdapter1* a = NULL;
    for (UINT i = 0; f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; i++) {
        DXGI_ADAPTER_DESC1 d;
        if (SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            LARGE_INTEGER v;
            std::string drv = "unknown";
            if (SUCCEEDED(a->CheckInterfaceSupport(__uuidof(IDXGIDevice), &v)))
                drv = strf("%u.%u.%u.%u", (unsigned)HIWORD(v.HighPart), (unsigned)LOWORD(v.HighPart),
                           (unsigned)HIWORD(v.LowPart), (unsigned)LOWORD(v.LowPart));
            s += strf("GPU %u: %s, driver %s, %llu MB\n", i, narrow(d.Description).c_str(), drv.c_str(),
                      (unsigned long long)d.DedicatedVideoMemory >> 20);
        }
        a->Release();
    }
    f->Release();
}

static std::string system_text(void)
{
    std::string s = strf("Version: %s\n", AR_VERSION);
#ifdef __clang__
    const std::string cc = strf("clang %d.%d.%d", __clang_major__, __clang_minor__, __clang_patchlevel__);
#else
    const std::string cc = "another compiler";
#endif
    s += strf("Build: port %s, ps3recomp %s, %s, exe linked %08X\n", GOWA_PORT_COMMIT, GOWA_FORK_COMMIT, cc.c_str(), exe_stamp());

    typedef LONG (WINAPI *rtl_ver_fn)(OSVERSIONINFOW*);
    const rtl_ver_fn ver = (rtl_ver_fn)(void*)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetVersion");
    OSVERSIONINFOW os;
    memset(&os, 0, sizeof os);
    os.dwOSVersionInfoSize = sizeof os;
    if (ver && !ver(&os))
        s += strf("Windows: %lu.%lu.%lu\n", os.dwMajorVersion, os.dwMinorVersion, os.dwBuildNumber);

    int r[4];
    char brand[49] = {0};
    __cpuid(r, (int)0x80000000);
    if ((unsigned)r[0] >= 0x80000004u)
        for (int i = 0; i < 3; i++) { __cpuid(r, (int)(0x80000002u + i)); memcpy(brand + 16 * i, r, 16); }
    for (int i = 47; i >= 0 && (brand[i] == ' ' || !brand[i]); i--) brand[i] = 0;
    const char* b = brand;
    while (*b == ' ') b++;
    s += strf("CPU: %s, %lu threads%s\n", *b ? b : "unknown", GetActiveProcessorCount(ALL_PROCESSOR_GROUPS),
              gowa_cpu_kind() < 2 ? ", no AVX2" : "");

    MEMORYSTATUSEX m;
    m.dwLength = sizeof m;
    if (GlobalMemoryStatusEx(&m))
        s += strf("Memory: %.1f GB, %.1f GB free\n", m.ullTotalPhys / 1073741824.0, m.ullAvailPhys / 1073741824.0);

    gpu_lines(s);

    DEVMODEA dm;
    memset(&dm, 0, sizeof dm);
    dm.dmSize = sizeof dm;
    if (EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &dm))
        s += strf("Display: %lux%lu at %lu Hz\n", dm.dmPelsWidth, dm.dmPelsHeight, dm.dmDisplayFrequency);

    SYSTEM_POWER_STATUS ps;
    if (GetSystemPowerStatus(&ps))
        s += strf("Power: %s\n", ps.BatteryFlag & 128 ? "no battery" : ps.ACLineStatus == 1 ? "plugged in" : "on battery");

    /* The release, and for a disc its update's version and folder (hdd0\game\<id>, a link the launcher makes):
     * PARAM.SFOs alone, as this is said at each session's start too. */
    const char* vfs = ps3_settings_str("paths", "vfs", "PS3_VFS_ROOT", NULL);
    GameInfo g, u;
    if (vfs && *vfs && game_read_info((wide(vfs) + L"\\PS3_GAME").c_str(), &g)) {
        const GameTitle* t = game_title_find(g.title_id);
        const std::string name = t ? " (" + narrow(t->name) + ")" : std::string();
        const char* hdd0 = ps3_settings_str("paths", "hdd0", "PS3_HDD0_ROOT", NULL);
        if (t && t->kind == GAME_KIND_DISC && hdd0 && *hdd0) {
            const std::wstring upd = wide(hdd0) + L"\\game\\" + wide(g.title_id);
            wchar_t to[GAME_PATH_MAX];
            const std::string at = narrow(game_link_target(upd.c_str(), to, GAME_PATH_MAX) ? to : upd.c_str());
            if (game_read_info(upd.c_str(), &u))
                s += strf("Game: %s%s, the disc %s, its update %s in %s\n", g.title_id, name.c_str(), g.app_ver,
                          u.app_ver, at.c_str());
            else
                s += strf("Game: %s%s, the disc %s, no update in %s\n", g.title_id, name.c_str(), g.app_ver, at.c_str());
        } else {
            s += strf("Game: %s%s, version %s\n", g.title_id, name.c_str(), g.app_ver);
        }
    } else {
        s += "Game: no PARAM.SFO found\n";
    }
    return s;
}

/* --- DLLs of others ---------------------------------------------------------- */
/* What the port ships beside the exe (scripts/gowa.py; tests/test_known_dlls.py holds the two together), and the game's
 * code. What it loads from folders the settings name is in own_folders. Issue #112 had a dxgi.dll, then a d3d12.dll, beside the exe that crashed the game, and nothing in
 * the log said so. */
static const char* const k_own_dlls[] = {
    "ascension_game.dll", "sdl3.dll", "dxcompiler.dll", "dxil.dll", "msvcp140.dll", "vcruntime140.dll",
    "vcruntime140_1.dll", "amd_fidelityfx_loader_dx12.dll", "amd_fidelityfx_framegeneration_dx12.dll",
    "amd_fidelityfx_upscaler_dx12.dll", "sl.interposer.dll", "sl.common.dll", "sl.reflex.dll", "sl.pcl.dll",
    "sl.dlss_g.dll", "avcodec-62.dll", "avutil-60.dll",
};

static std::string lower(std::string s)
{
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

static bool own_dll(const std::string& name)
{
    const std::string n = lower(name);
    for (const char* k : k_own_dlls)
        if (n == k) return true;
    return false;
}

static std::wstring exe_dir(void)
{
    wchar_t p[2048];
    const DWORD n = GetModuleFileNameW(NULL, p, 2048);
    if (!n || n >= 2048) return std::wstring();
    const std::wstring w(p);
    const size_t i = w.find_last_of(L'\\');
    return i == std::wstring::npos ? std::wstring() : w.substr(0, i);
}

/* The folders the port takes DLLs from on purpose: FFmpeg's (paths.ffmpeg), DLSS's and ANR FG's. The names there are
 * not enough: other tools bring an nvngx_dlssg.dll of their own beside the exe. */
static std::vector<std::wstring> own_folders(void)
{
    const std::wstring here = exe_dir();
    std::vector<std::wstring> v(1, here + L"\\dlss");
    const char* ff = ps3_settings_str("paths", "ffmpeg", NULL, NULL);
    if (ff && *ff) v.push_back(wide(ff));
    const char* anr = ps3_settings_str("graphics", "anr_dll", NULL, "anr\\nvngx_dlssg.dll");
    if (anr && *anr) {
        std::wstring a = wide(anr);
        if (a.size() < 2 || (a[1] != L':' && a[0] != L'\\' && a[0] != L'/')) a = here + L"\\" + a;
        const size_t i = a.find_last_of(L"\\/");
        if (_wcsicmp(a.substr(0, i).c_str(), here.c_str())) v.push_back(a.substr(0, i));
    }
    for (std::wstring& f : v) {
        for (wchar_t& c : f) if (c == L'/') c = L'\\';
        while (!f.empty() && f.back() == L'\\') f.pop_back();
    }
    return v;
}

static bool in_folder(const std::wstring& path, const std::wstring& dir)
{
    return !dir.empty() && path.size() > dir.size() && !_wcsnicmp(path.c_str(), dir.c_str(), dir.size()) &&
           path[dir.size()] == L'\\';
}

/* A file's product, version and maker from its version block: "ReShade 6.3.0, crosire", or "no version block". */
static std::string dll_about(const std::wstring& path)
{
    DWORD zero = 0;
    const DWORD n = GetFileVersionInfoSizeW(path.c_str(), &zero);
    std::vector<uint8_t> b(n);
    struct Lang { WORD lang, page; }* l = NULL;
    UINT len = 0;
    if (!n || !GetFileVersionInfoW(path.c_str(), 0, n, b.data()) ||
        !VerQueryValueW(b.data(), L"\\VarFileInfo\\Translation", (void**)&l, &len) || len < sizeof *l)
        return "no version block";
    auto value = [&](const wchar_t* key) {
        wchar_t q[96];
        wchar_t* v = NULL;
        UINT vn = 0;
        swprintf(q, 96, L"\\StringFileInfo\\%04x%04x\\%ls", l->lang, l->page, key);
        std::string out = VerQueryValueW(b.data(), q, (void**)&v, &vn) && vn ? narrow(v) : std::string();
        for (char& c : out) if ((unsigned char)c < 32) c = ' ';
        while (!out.empty() && out.back() == ' ') out.pop_back();
        return out.substr(0, 60);
    };
    std::string s = value(L"ProductName");
    if (s.empty()) s = value(L"FileDescription");
    std::string v = value(L"FileVersion");
    const std::string who = value(L"CompanyName");
    size_t dots = 0;   /* three parts of the version: four read as an address, which the report hides (hide_ips) */
    for (size_t i = 0; i < v.size(); i++)
        if (v[i] == '.' && ++dots == 3) { v.resize(i); break; }
    if (!v.empty()) s += (s.empty() ? "" : " ") + v;
    if (!who.empty()) s += (s.empty() ? "" : ", ") + who;
    return s.empty() ? "no name in it" : s;
}

/* The DLLs in the process now that are neither Windows' nor the port's, each said once: an overlay's comes after the
 * window. At the session's start, and from the freeze watch. */
static void foreign_dlls_say(void)
{
    static std::vector<std::wstring> said;
    static HMODULE mods[1024];
    DWORD got = 0;
    if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &got)) return;
    wchar_t win[MAX_PATH] = L"";
    GetWindowsDirectoryW(win, MAX_PATH);
    const std::wstring here = exe_dir();
    static std::vector<std::wstring> own;
    if (own.empty()) own = own_folders();
    for (DWORD i = 1; i < got / sizeof mods[0] && i < 1024; i++) {   /* 0 is the exe */
        wchar_t p[2048];
        const DWORD n = GetModuleFileNameW(mods[i], p, 2048);
        if (!n || n >= 2048) continue;
        const std::wstring path(p);
        if (in_folder(path, win) ||
            std::any_of(own.begin(), own.end(), [&](const std::wstring& f) { return in_folder(path, f); }))
            continue;
        const size_t cut = path.find_last_of(L'\\');
        const std::string name = narrow(path.c_str() + (cut == std::wstring::npos ? 0 : cut + 1));
        if (own_dll(name) || std::find(said.begin(), said.end(), path) != said.end() || said.size() >= 40) continue;
        said.push_back(path);
        const bool beside = cut != std::wstring::npos && !_wcsicmp(path.substr(0, cut).c_str(), here.c_str());
        printf("[dlls] in the game, not Ascension-R's or Windows': %s%s (%s)%s%s\n", name.c_str(),
               beside ? " beside Ascension-R.exe" : "", dll_about(path).c_str(), beside ? "" : ", from ",
               beside ? "" : narrow(path.substr(0, cut).c_str()).c_str());
    }
    fflush(stdout);
}

/* The DLLs (and .asi plugins) beside the exe that are not the port's, loaded or not, in one line; "" for none. */
static std::string foreign_files(void)
{
    std::string s;
    const std::wstring here = exe_dir();
    WIN32_FIND_DATAW fd;
    HANDLE h = here.empty() ? INVALID_HANDLE_VALUE : FindFirstFileW((here + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return s;
    int n = 0;
    do {
        const std::string name = narrow(fd.cFileName), l = lower(name);
        const size_t dot = l.rfind('.');
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || dot == std::string::npos ||
            (l.substr(dot) != ".dll" && l.substr(dot) != ".asi") || own_dll(name))
            continue;
        if (++n <= 12) s += (s.empty() ? "" : "; ") + name + " (" + dll_about(here + L"\\" + fd.cFileName) + ")";
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (n > 12) s += strf("; %d more", n - 12);
    return s;
}

/* The game the settings run, as the launcher sees it (game_refresh): the folder the vfs folder's PS3_GAME leads to,
 * a disc's update in hdd0\game\<id>, and paths.elf when the game's folder has no GOWA.elf (the launcher decrypts into
 * a folder of its own). */
static void archive_line(const GameArchive* a, void* to)
{
    *(std::string*)to += narrow(a->name) + strf(" %llu table %llu %s%s\n", a->size, a->table, a->ends[0] ? a->ends : "not read",
                                                !a->whole ? " no archive" : a->size < a->whole ? " cut short" : "");
}

static void mp_file_line(const char* line, void* to) { *(std::string*)to += std::string(line) + "\n"; }

static GameState settings_game(GameInfo* g)
{
    memset(g, 0, sizeof *g);
    const char* vfs = ps3_settings_str("paths", "vfs", "PS3_VFS_ROOT", NULL);
    const char* hdd0 = ps3_settings_str("paths", "hdd0", "PS3_HDD0_ROOT", NULL);
    if (!vfs || !*vfs) return GAME_NONE;
    const GameTitle* t = game_title_of_vfs(vfs);
    std::wstring dir = wide(vfs) + L"\\PS3_GAME", upd;
    if (t->kind == GAME_KIND_DISC && hdd0 && *hdd0) upd = wide(hdd0) + L"\\game\\" + wide(t->id);
    wchar_t to[GAME_PATH_MAX];
    if (game_link_target(dir.c_str(), to, GAME_PATH_MAX)) dir = to;
    if (!upd.empty() && game_link_target(upd.c_str(), to, GAME_PATH_MAX)) upd = to;
    GameState st = game_probe_pair(dir.c_str(), upd.empty() ? NULL : upd.c_str(), g);
    const char* elf = ps3_settings_str("paths", "elf", NULL, NULL);
    if (st == GAME_NO_ELF && elf && *elf && game_elf_ok(wide(elf).c_str())) st = g->state = GAME_OK;
    return st;
}

/* A console closed by hand ends the process with no other word. */
static BOOL WINAPI console_closing(DWORD type)
{
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT ||
        type == CTRL_LOGOFF_EVENT || type == CTRL_SHUTDOWN_EVENT) {
        fprintf(stderr, "[session] ended: console event %lu\n", type);
        fflush(stderr);
    }
    return FALSE;
}

void gowa_report_session_start(const char* log_path)
{
    s_session_log = log_path ? log_path : "";
    const std::string s = system_text();
    size_t from = 0, e;
    while ((e = s.find('\n', from)) != std::string::npos) {
        printf("[system] %.*s\n", (int)(e - from), s.c_str() + from);
        from = e + 1;
    }
    const std::string files = foreign_files();
    if (!files.empty()) printf("[dlls] beside Ascension-R.exe, not its own: %s\n", files.c_str());
    fflush(stdout);
    foreign_dlls_say();
    SetConsoleCtrlHandler(console_closing, TRUE);
}

/* --- the freeze watch --------------------------------------------------------- */
namespace {
struct HostThread { DWORD tid; ULONGLONG cpu; char name[48]; };
enum { MAX_THREADS = 512, MAX_FRAMES = 10 };
}

static int threads_read(HostThread* out, int max)
{
    typedef HRESULT (WINAPI *get_desc_fn)(HANDLE, PWSTR*);
    static const get_desc_fn get_desc = (get_desc_fn)(void*)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetThreadDescription");
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    const DWORD pid = GetCurrentProcessId();
    int n = 0;
    THREADENTRY32 te;
    te.dwSize = sizeof te;
    for (BOOL ok = Thread32First(snap, &te); ok && n < max; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == GetCurrentThreadId()) continue;
        HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
        if (!h) continue;
        FILETIME c, e, k, u;
        if (GetThreadTimes(h, &c, &e, &k, &u)) {
            HostThread& t = out[n++];
            t.tid = te.th32ThreadID;
            t.cpu = ((ULONGLONG)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((ULONGLONG)u.dwHighDateTime << 32 | u.dwLowDateTime);
            snprintf(t.name, sizeof t.name, "tid %lu", (unsigned long)t.tid);
            PWSTR w = NULL;
            if (get_desc && SUCCEEDED(get_desc(h, &w)) && w && w[0]) {
                int i = 0;
                for (; w[i] && i < 47; i++) t.name[i] = (char)(w[i] < 128 ? w[i] : '?');
                t.name[i] = 0;
            }
            if (w) LocalFree(w);
        }
        CloseHandle(h);
    }
    CloseHandle(snap);
    return n;
}

/* The return addresses of a thread, stopped for as long as that takes. Nothing here allocates or
 * prints: the thread may hold the heap's lock or stderr's. A bad frame ends the walk. */
static int thread_stack(DWORD tid, uintptr_t* pc, int max)
{
    HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!h) return 0;
    volatile int n = 0;
    if (SuspendThread(h) != (DWORD)-1) {
        static CONTEXT c;   /* aligned, and only this thread walks */
        memset(&c, 0, sizeof c);
        c.ContextFlags = CONTEXT_FULL;
        if (GetThreadContext(h, &c)) {
            __try {
                while (n < max && c.Rip) {
                    pc[n] = (uintptr_t)c.Rip;
                    n = n + 1;
                    DWORD64 img = 0;
                    PRUNTIME_FUNCTION fe = RtlLookupFunctionEntry(c.Rip, &img, NULL);
                    if (!fe) break;
                    PVOID hd = NULL;
                    DWORD64 est = 0;
                    RtlVirtualUnwind(UNW_FLAG_NHANDLER, img, c.Rip, fe, &c, &hd, &est, NULL);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
        }
        ResumeThread(h);
    }
    CloseHandle(h);
    return n;
}

static void freeze_report(ULONGLONG idle, unsigned frames)
{
    static HostThread a[MAX_THREADS], b[MAX_THREADS];
    const int na = threads_read(a, MAX_THREADS);
    Sleep(1000);
    const int nb = threads_read(b, MAX_THREADS);
    fprintf(stderr, "[freeze] no new frame for %llu s, %u frames so far\n", idle, frames);
    /* Only a GPU that stopped is frame generation's doing: a long load with it on (a 17 s shader build, 2026-11-11)
     * was blamed on it too. */
    if (rsx_d3d12_backend_gpu_stuck())
        fprintf(stderr, rsx_d3d12_backend_generating()
                            ? "[freeze] the GPU has stopped, behind frame generation's swap chain (AMD FSR). If this repeats, "
                              "turn frame generation off in the launcher's Graphics tab\n"
                            : "[freeze] the GPU has stopped: a wait for its frames ran out, and none has finished since\n");
    for (unsigned t = 0; t < 64; t++)
        if (g_hle_inflight[t]) fprintf(stderr, "[freeze] guest thread %u is inside %s\n", t, g_hle_inflight[t]);
    ppu_report_guest_lrs();
    /* The polling loops the guest threads spin in, and what SPURS would run: #28 stopped with the main thread
     * waiting for jobs and every SPU worker idle, and the log could not say which side lost the other. */
    gowa_poll_report();
    spurs_debug_dump("freeze");
    for (int i = 0; i < nb; i++) {
        ULONGLONG before = b[i].cpu;
        for (int j = 0; j < na; j++) if (a[j].tid == b[i].tid) { before = a[j].cpu; break; }
        uintptr_t pc[MAX_FRAMES];
        const int n = thread_stack(b[i].tid, pc, MAX_FRAMES);
        std::string line = strf("[freeze] %s, %u%% of a core:", b[i].name, (unsigned)((b[i].cpu - before) / 100000));
        for (int k = 0; k < n; k++) {
            char w[300];
            gowa_where((const void*)pc[k], w, sizeof w);
            line += k ? " < " : " ";
            line += w;
        }
        fprintf(stderr, "%s\n", line.c_str());
    }
    fflush(stderr);
}

static DWORD WINAPI freeze_watch(LPVOID arg)
{
    const ULONGLONG limit = (ULONGLONG)(uintptr_t)arg;
    unsigned last = 0;
    ULONGLONG since = GetTickCount64();
    int told = 0;
    for (unsigned sec = 1;; sec++) {
        Sleep(1000);
        if (sec == 20 || sec % 60 == 0) foreign_dlls_say();
        const unsigned now = cellGcm_flip_request_count();
        const ULONGLONG t = GetTickCount64();
        if (now != last) {
            if (told) { fprintf(stderr, "[freeze] frames again after %llu s\n", (t - since) / 1000); fflush(stderr); }
            last = now;
            since = t;
            told = 0;
            continue;
        }
        if (!last || told >= 2) continue;   /* before the first frame the game is booting */
        const ULONGLONG idle = (t - since) / 1000;
        if (idle >= (told ? limit * 4 : limit)) {
            freeze_report(idle, now);
            told++;
        }
    }
}

void gowa_freeze_watch_start(void)
{
    const char* e = getenv("GOWA_FREEZE_WATCH");
    if (!e && s_session_log.empty()) return;   /* a script's run: as it was */
    const int s = e ? atoi(e) : 15;
    if (s > 0) CreateThread(NULL, 0, freeze_watch, (LPVOID)(uintptr_t)s, 0, NULL);
}

/* --- reading the logs back ------------------------------------------------------ */
/* A file that may still be open for writing, or all of it when it is not long. */
static int read_capped(const std::string& path, std::string& out, size_t head, size_t tail)
{
    out.clear();
    HANDLE h = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz)) { CloseHandle(h); return 0; }
    auto read_n = [&](size_t n) {
        const size_t at = out.size();
        out.resize(at + n);
        DWORD got = 0;
        if (n && !ReadFile(h, &out[at], (DWORD)n, &got, NULL)) got = 0;
        out.resize(at + got);
    };
    if ((unsigned long long)sz.QuadPart <= head + tail) {
        read_n((size_t)sz.QuadPart);
    } else {
        read_n(head);
        out += strf("\n[report] %llu bytes left out here\n", (unsigned long long)sz.QuadPart - head - tail);
        LARGE_INTEGER to;
        to.QuadPart = sz.QuadPart - (LONGLONG)tail;
        SetFilePointerEx(h, to, NULL, FILE_BEGIN);
        read_n(tail);
    }
    CloseHandle(h);
    return 1;
}

static std::string line_at(const std::string& s, size_t p)
{
    size_t e = s.find('\n', p);
    if (e == std::string::npos) e = s.size();
    while (e > p && s[e - 1] == '\r') e--;
    return s.substr(p, e - p);
}

static SessionEnd session_end_of(const std::string& log, std::string* why)
{
    const size_t no = std::string::npos;
    why->clear();
    size_t p;
    if (log.find("=== ps3recomp game runner ===") == no) {
        if ((p = log.rfind("[crash] exception")) != no) { *why = line_at(log, p); return SESSION_CRASH; }
        /* Its last word on starting: why not, or "playing" with nothing after it. Before 0.4.7 only the DLL's own line
         * said it (issue #93, whose report had no such log in it). */
        if ((p = log.rfind("[start] ")) != no) {
            const std::string l = line_at(log, p);
            if (l.find("the game's code is built") != no) return SESSION_NONE;
            if (l.find("not started") != no) *why = l;
            else if ((p = log.rfind("[module] ")) != no) *why = line_at(log, p);
            return SESSION_NO_START;
        }
        if ((p = log.rfind("[module] could not load")) != no) { *why = line_at(log, p); return SESSION_NO_START; }
        return SESSION_NONE;
    }
    if ((p = log.rfind("[crash] exception")) != no) { *why = line_at(log, p); return SESSION_CRASH; }
    if ((p = log.rfind("[D3D12] device lost")) != no) { *why = line_at(log, p); return SESSION_GPU_LOST; }
    /* Frames that stopped and never came back: the player closing the window of a frozen game still saw it freeze. */
    if ((p = log.rfind("[freeze] no new frame")) != no && log.find("[freeze] frames again", p) == no) {
        *why = line_at(log, p);
        return SESSION_FROZE;
    }
    static const char* const clean[] = {
        "[rsx] window closed", "sys_process_exit", "[quit] ", "[boot] ppu_run returned", "[session] ended",
    };
    for (const char* c : clean)
        if ((p = log.rfind(c)) != no) { *why = line_at(log, p); return SESSION_CLEAN; }
    if ((p = log.rfind("[freeze] no new frame")) != no) { *why = line_at(log, p); return SESSION_FROZE; }
    return SESSION_SUDDEN;
}

static const char* session_end_name(SessionEnd e)
{
    switch (e) {
    case SESSION_CLEAN:    return "ended normally";
    case SESSION_SUDDEN:   return "stopped with no reason in the log";
    case SESSION_FROZE:    return "froze";
    case SESSION_GPU_LOST: return "lost the graphics device";
    case SESSION_CRASH:    return "crashed";
    case SESSION_NO_START: return "the game did not start";
    default:               return "only the launcher was open";
    }
}

/* The session logs here, newest first, without this session's. */
static std::vector<std::string> session_logs(void)
{
    std::vector<std::string> v;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((logs_dir() + "\\session-*.log").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return v;
    const std::string me = base_of(s_session_log);
    do {
        if (me != fd.cFileName) v.push_back(fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    std::sort(v.rbegin(), v.rend());
    return v;
}

/* What a session's log says of AMD FSR, from the lines rsx_fsr3.cpp writes: the upscaler's version ("[fsr3] upscaler:
 * 4.1.2", a pinned one with ", as asked (3.1)" after it), what it was asked for, and frame generation's version
 * (fg may be NULL). 0 when the session made no upscaler. */
static int fsr_of(const std::string& log, std::string* up, std::string* asked, std::string* fg)
{
    auto after = [&](const char* key, std::string* out) {
        const size_t at = log.find(key);
        if (at == std::string::npos) return false;
        const size_t from = at + strlen(key);
        size_t end = log.find('\n', from);
        if (end == std::string::npos) end = log.size();
        *out = log.substr(from, end - from);
        while (!out->empty() && (out->back() == '\r' || out->back() == ' ')) out->pop_back();
        return true;
    };
    if (fg && !after("[fsr3] frame generation: ", fg)) fg->clear();
    if (fg) {   /* "3.1.6, as asked (3.1)": the version, and what was asked in words of the report's own */
        const size_t as = fg->find(", as asked (");
        if (as != std::string::npos) {
            const std::string want = fg->substr(as + 12, fg->find(')', as) == std::string::npos ? std::string::npos
                                                                                                 : fg->find(')', as) - as - 12);
            *fg = fg->substr(0, as) + " (asked for " + want + ")";
        }
    }
    std::string u;
    asked->clear();
    if (!after("[fsr3] upscaler: ", &u)) return 0;
    static const char k_asked[] = ", as asked (";
    const size_t as = u.find(k_asked);
    if (as != std::string::npos) {
        const size_t from = as + sizeof k_asked - 1, close = u.find(')', from);
        *asked = u.substr(from, close == std::string::npos ? std::string::npos : close - from);
        u.resize(as);
    }
    *up = u;
    return 1;
}

/* What a session's log says of ANR FG (rsx_anr.cpp's and rsx_fsr3.cpp's lines), in one line without the DLL's path:
 * its signer, size and SHA-256 or why it was not loaded, then whether it made frames, failed or stood aside. "" when the
 * session did not ask for it. */
/* The session's audio gaps and the device's underruns, from its last "[audio] ..." line (cellAudio.c): its "since
 * the start" totals, or nothing when it had none. */
static std::string audio_of(const std::string& log)
{
    const size_t at = log.rfind("[audio] the last 5 s:");
    if (at == std::string::npos) return std::string();
    size_t end = log.find('\n', at);
    if (end == std::string::npos) end = log.size();
    const std::string l = log.substr(at, end - at);
    const char key[] = "| since the start: ";
    const size_t k = l.find(key);
    if (k == std::string::npos) return std::string();
    std::string s = l.substr(k + sizeof key - 1);
    while (!s.empty() && (s.back() == '\r' || s.back() == ' ')) s.pop_back();
    return s + " (gaps: blocks the game had not filled in time; running / waiting / not asked: what its audio work "
               "on the SPUs was doing then)";
}

/* What held the frame rate back, from the session's "[load]" lines (rsx_d3d12_backend.c), one every 10 s: the loads over
 * the slowest quarter of them, beside the frame rate of all. One with a second or more in a frame is a load or a pause
 * and is left out. "" with under a minute of them. */
static std::string load_of(const std::string& log)
{
    struct Row { double fps, gpu, wait, pres, cpu, ppu, spu, rsx, render; };
    std::vector<Row> rows;
    for (size_t at = log.find("[load] t="); at != std::string::npos; at = log.find("[load] t=", at + 9)) {
        Row r;
        double longest, ms;
        if (sscanf(log.c_str() + at, "[load] t=%*u s: %lf fps, the longest frame %lf ms; GPU %lf ms a frame, %lf%%, "
                   "waited for %lf ms, Present %lf ms; CPU %lf%%; PPU main %lf%%, SPU %lf%%, RSX %lf%%, render %lf%%", &r.fps, &longest, &ms, &r.gpu, &r.wait,
                   &r.pres, &r.cpu, &r.ppu, &r.spu, &r.rsx, &r.render) == 11 && longest < 1000.0)
            rows.push_back(r);
    }
    if (rows.size() < 6) return std::string();
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.fps < b.fps; });
    double all = 0;
    for (const Row& r : rows) all += r.fps;
    const size_t n = (rows.size() + 3) / 4;
    Row s = {};
    for (size_t i = 0; i < n; i++) {
        s.fps += rows[i].fps; s.gpu += rows[i].gpu; s.wait += rows[i].wait + rows[i].pres;
        s.cpu += rows[i].cpu; s.ppu += rows[i].ppu; s.spu += rows[i].spu; s.rsx += rows[i].rsx; s.render += rows[i].render;
    }
    return strf("%.1f fps on average; in the slowest quarter %.1f fps, %.1f of a frame's %.1f ms spent waiting for the GPU; "
                "GPU %.0f%%, CPU %.0f%%, PPU main %.0f%%, SPU %.0f%%, RSX %.0f%%, render %.0f%%", all / rows.size(), s.fps / n,
                s.wait / n, s.fps > 0 ? 1000.0 * n / s.fps : 0.0, s.gpu / n, s.cpu / n, s.ppu / n, s.spu / n, s.rsx / n,
                s.render / n);
}

/* The DLLs of others a session had in the game, from its "[dlls] in the game" lines, without their folders. */
static std::string dlls_of(const std::string& log)
{
    static const char key[] = "[dlls] in the game, not Ascension-R's or Windows': ";
    std::string s;
    for (size_t at = log.find(key); at != std::string::npos; at = log.find(key, at + 1)) {
        std::string l = line_at(log, at + sizeof key - 1);
        const size_t from = l.rfind("), from ");
        if (from != std::string::npos) l.resize(from + 1);
        s += (s.empty() ? "" : "; ") + l;
    }
    return s;
}

static std::string anr_of(const std::string& log)
{
    auto line_of = [&](size_t at) {
        size_t end = log.find('\n', at);
        if (end == std::string::npos) end = log.size();
        std::string l = log.substr(at, end - at);
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        return l;
    };
    auto first = [&](const char* key) { const size_t at = log.find(key); return at == std::string::npos ? std::string() : line_of(at); };
    auto last = [&](const char* key) { const size_t at = log.rfind(key); return at == std::string::npos ? std::string() : line_of(at); };
    std::string who;
    /* "[anr] C:\...\nvngx_dlssg.dll: signed by Apex Compute, Inc., 3684136 bytes, SHA-256 ...": the part after the path. */
    for (size_t at = log.find("[anr] "); at != std::string::npos && who.empty(); at = log.find("[anr] ", at + 6)) {
        const std::string l = line_of(at);
        const size_t d = l.find(".dll: ");
        if (d != std::string::npos) who = l.substr(d + 6);
    }
    std::string what;
    const std::string made = first("[anr] frame generation: "), create = first("[anr] CreateFeature failed"),
                      eval = first("[anr] EvaluateFeature failed"), released = last("[anr] released: ");
    if (!made.empty()) what = "made frames at " + made.substr(24);
    if (!create.empty()) what += (what.empty() ? "" : "; ") + create.substr(6);
    if (!eval.empty()) what += (what.empty() ? "" : "; ") + eval.substr(6);
    if (!released.empty()) what += (what.empty() ? "" : "; ") + released.substr(6);
    if (log.find("[fsr3] ANR stopped") != std::string::npos) what += (what.empty() ? "" : "; ") + std::string("stopped, FSR's own took over");
    if (log.find("frame generation: no ANR") != std::string::npos) what += (what.empty() ? "" : "; ") + std::string("not used, FSR's own");
    if (who.empty() && what.empty()) return std::string();
    return who.empty() ? what : what.empty() ? who : who + "; " + what;
}

int gowa_fsr_seen(GowaFsrSeen* out, int n)
{
    int k = 0, looked = 0;
    for (const std::string& name : session_logs()) {
        if (k >= n || ++looked > 5) break;
        /* The line comes with the first scene, well inside a log's first 2 MB. */
        std::string log, up, asked;
        if (!read_capped(logs_dir() + "\\" + name, log, 2u << 20, 0) || !fsr_of(log, &up, &asked, NULL)) continue;
        snprintf(out[k].version, sizeof out[k].version, "%s", up.c_str());
        snprintf(out[k].asked, sizeof out[k].asked, "%s", asked.c_str());
        k++;
    }
    return k;
}

SessionEnd gowa_last_session(int* fg_stuck)
{
    if (fg_stuck) *fg_stuck = 0;
    const std::vector<std::string> logs = session_logs();
    if (logs.empty()) return SESSION_NONE;
    const std::string path = logs_dir() + "\\" + logs[0];
    /* Refusing others' writes fails while a copy of the game still writes it: that one has not ended. */
    HANDLE h = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return SESSION_NONE;
    CloseHandle(h);
    std::string log, why;
    if (!read_capped(path, log, 1u << 20, 8u << 20)) return SESSION_NONE;
    /* The last freeze's own line, which freeze_report writes only when the GPU had stopped with frame generation on.
     * Frame generation merely on is not enough: a freeze of the game's own (a job that never ends, issue #7) with it on
     * was put down to it, and the offer to turn it off took the place of the report. */
    if (fg_stuck) {
        const size_t p = log.rfind("[freeze] no new frame");
        *fg_stuck = p != std::string::npos &&
                    log.find("[freeze] the GPU has stopped, behind frame generation", p) != std::string::npos;
    }
    return session_end_of(log, &why);
}

int gowa_gpu_lost_lately(void)
{
    int looked = 0;
    for (const std::string& name : session_logs()) {
        if (++looked > 5) break;
        std::string log;
        if (read_capped(logs_dir() + "\\" + name, log, 1024, 1u << 20) && log.find("[D3D12] device lost") != std::string::npos)
            return 1;
    }
    return 0;
}

/* --- hiding who the player is --------------------------------------------------- */
static size_t find_ci(const std::string& s, const std::string& what, size_t from)
{
    const size_t n = what.size();
    if (!n || s.size() < n) return std::string::npos;
    const int c0 = tolower((unsigned char)what[0]);
    for (size_t i = from; i + n <= s.size(); i++)
        if (tolower((unsigned char)s[i]) == c0 && !_strnicmp(s.data() + i, what.data(), n)) return i;
    return std::string::npos;
}

static std::vector<std::pair<std::string, std::string>> s_hide;   /* longest first */
static std::vector<std::pair<std::string, std::string>> s_hide_word;

static void hide_path(std::string p, const char* token)
{
    while (p.size() > 3 && (p.back() == '\\' || p.back() == '/')) p.pop_back();
    if (p.size() <= 3) return;
    std::string a = p, b = p;
    std::replace(a.begin(), a.end(), '/', '\\');
    std::replace(b.begin(), b.end(), '\\', '/');
    s_hide.push_back(std::make_pair(a, std::string(token)));
    s_hide.push_back(std::make_pair(b, std::string(token)));
}

/* A name is hidden as a whole word, unless the word is one a log uses by itself. */
static void hide_name(const wchar_t* env, const char* token)
{
    wchar_t w[256];
    if (!GetEnvironmentVariableW(env, w, 256)) return;
    std::string n = narrow(w);
    if (n.size() < 3) return;
    static const char* const common[] = { "user", "users", "admin", "administrator", "owner", "game", "system", "test",
                                          "guest", "home", "default", "player" };
    for (const char* c : common) if (!_stricmp(n.c_str(), c)) return;
    s_hide_word.push_back(std::make_pair(n, std::string(token)));
    char ansi[512];
    if (WideCharToMultiByte(CP_ACP, 0, w, -1, ansi, sizeof ansi, NULL, NULL) && n != ansi)
        s_hide_word.push_back(std::make_pair(std::string(ansi), std::string(token)));
}

static void hide_init(void)
{
    s_hide.clear();
    s_hide_word.clear();
    static const struct { const char* section, *key, *token; } settings[] = {
        { "paths", "elf", "<elf>" }, { "paths", "vfs", "<vfs>" }, { "paths", "hdd0", "<hdd0>" },
        { "paths", "ffmpeg", "<ffmpeg>" }, { "paths", "mods", "<mods>" },
        { "graphics", "shader_cache", "<shader_cache>" },
    };
    for (const auto& k : settings) {
        const char* v = ps3_settings_str(k.section, k.key, NULL, NULL);
        if (v && *v) hide_path(v, k.token);
    }
    {   /* the mods folder as mods.h finds it: [mods] folder, GOWA_MODS_DIR, else beside the settings */
        const std::wstring m = mods_folder();
        char u[2048];
        if (!m.empty() && WideCharToMultiByte(CP_UTF8, 0, m.c_str(), -1, u, sizeof u, NULL, NULL) > 0)
            hide_path(u, "<mods folder>");
    }
    const std::string here = dir_of(exe_path());
    hide_path(here, "<exe>");
    hide_path(dir_of(here), "<port>");
    hide_path(dir_of(ps3_settings_path()), "<settings>");
    static const struct { const char* name, *token; } env[] = {
        { "TEMP", "<temp>" }, { "TMP", "<temp>" }, { "LOCALAPPDATA", "<localappdata>" },
        { "APPDATA", "<appdata>" }, { "USERPROFILE", "<home>" },
    };
    for (const auto& k : env) {
        const char* v = getenv(k.name);
        if (v && *v) hide_path(v, k.token);
    }
    std::stable_sort(s_hide.begin(), s_hide.end(), [](const std::pair<std::string, std::string>& a,
                                                      const std::pair<std::string, std::string>& b) {
        return a.first.size() > b.first.size();
    });
    hide_name(L"USERNAME", "<user>");
    hide_name(L"COMPUTERNAME", "<pc>");
    /* Multiplayer: the host the player joins, by name (an address goes with every other one, in hide_ips). */
    const char* host = ps3_settings_str("online", "server", NULL, NULL);
    if (host && strlen(host) >= 3) s_hide_word.push_back(std::make_pair(std::string(host), std::string("<host>")));
}

/* Every IPv4 address but loopback and 0.0.0.0 as <private ip> or <ip>: the logs of a multiplayer session name the
 * other players' addresses, and a report is posted where anyone reads it. Four numbers of 0-255 with dots between
 * them and no digit or dot either side: a version such as 32.0.21013.1000 has a part past 255 and stays. */
static void hide_ips(std::string& s)
{
    for (size_t i = 0; i < s.size(); i++) {
        if (!isdigit((unsigned char)s[i]) || (i && (isdigit((unsigned char)s[i - 1]) || s[i - 1] == '.'))) continue;
        unsigned v[4];
        size_t j = i;
        int k = 0;
        for (; k < 4; k++) {
            size_t d = 0;
            unsigned x = 0;
            while (j < s.size() && isdigit((unsigned char)s[j]) && d < 4) x = x * 10 + (unsigned)(s[j++] - '0'), d++;
            if (!d || d > 3 || x > 255) break;
            v[k] = x;
            if (k < 3) {
                if (j >= s.size() || s[j] != '.') break;
                j++;
            }
        }
        if (k < 4) continue;
        if (j < s.size() && (isdigit((unsigned char)s[j]) || (s[j] == '.' && j + 1 < s.size() && isdigit((unsigned char)s[j + 1]))))
            continue;
        if (v[0] == 127 || (v[0] == 0 && v[1] == 0 && v[2] == 0 && v[3] == 0)) { i = j; continue; }
        const bool priv = v[0] == 10 || (v[0] == 172 && v[1] >= 16 && v[1] <= 31) || (v[0] == 192 && v[1] == 168) ||
                          (v[0] == 100 && v[1] >= 64 && v[1] <= 127) || (v[0] == 169 && v[1] == 254);
        const std::string token = priv ? "<private ip>" : "<ip>";
        s.replace(i, j - i, token);
        i += token.size() - 1;
    }
}

/* The update's folder in a "Game: ..., its update 01.12 in <folder>" line (system_text, written at each session's
 * start too): the target of the launcher's link, which the settings do not name, and by the time of a report the link
 * may point elsewhere or be gone (#76 showed the player's RPCS3 folder). A folder still named by a drive or a share
 * becomes <update folder>. */
static void hide_update_folder(std::string& s)
{
    static const std::string game = "Game: ";
    for (size_t p = 0; (p = s.find(game, p)) != std::string::npos;) {
        size_t e = s.find('\n', p);
        if (e == std::string::npos) e = s.size();
        size_t end = e;
        while (end > p && s[end - 1] == '\r') end--;
        size_t u = s.find(", its update ", p);
        if (u == std::string::npos || u >= end) u = s.find(", no update in ", p);
        size_t in = u != std::string::npos && u < end ? s.find(" in ", u + 1) : std::string::npos;
        if (in != std::string::npos && in < end) {
            const size_t from = in + 4;
            const bool drive = end - from >= 2 && s[from + 1] == ':';
            const bool share = end - from >= 2 && (s[from] == '\\' || s[from] == '/') && s[from + 1] == s[from];
            if (drive || share) {
                s.replace(from, end - from, "<update folder>");
                e = from + 15;
            }
        }
        p = e;
    }
}

static void hide_in(std::string& s)
{
    hide_ips(s);
    for (const auto& h : s_hide) {
        for (size_t p = 0; (p = find_ci(s, h.first, p)) != std::string::npos; p += h.second.size())
            s.replace(p, h.first.size(), h.second);
    }
    hide_update_folder(s);
    /* Any other account's folder: X:\Users\<name>. */
    static const std::string users = "users";
    for (size_t i = 0; (i = find_ci(s, users, i)) != std::string::npos;) {
        const size_t after = i + 5;
        if (i >= 3 && s[i - 2] == ':' && isalpha((unsigned char)s[i - 3]) && (s[i - 1] == '\\' || s[i - 1] == '/') &&
            after < s.size() && (s[after] == '\\' || s[after] == '/')) {
            size_t e = after + 1;
            while (e < s.size() && !strchr("\\/\r\n\"'<>", s[e])) e++;
            s.replace(after + 1, e - after - 1, "<user>");
            i = after + 7;
        } else {
            i = after;
        }
    }
    for (const auto& h : s_hide_word) {
        const size_t n = h.first.size();
        for (size_t p = 0; (p = find_ci(s, h.first, p)) != std::string::npos;) {
            const int before = p ? (unsigned char)s[p - 1] : 0, after = p + n < s.size() ? (unsigned char)s[p + n] : 0;
            if (isalnum(before) || before == '_' || isalnum(after) || after == '_') { p += n; continue; }
            s.replace(p, n, h.second);
            p += h.second.size();
        }
    }
}

/* --- naming the game's own frames ------------------------------------------------ */
namespace { struct Sym { uint32_t rva, name; }; }
static std::vector<Sym> s_syms;
static std::string s_sym_names;
static int s_map_read;

static void map_read(void)
{
    if (s_map_read) return;
    s_map_read = 1;
    std::string path = exe_path();
    const size_t dot = path.rfind('.');
    if (dot == std::string::npos) return;
    path = path.substr(0, dot) + ".map";
    std::string m;
    if (!read_capped(path, m, 1u << 28, 0)) return;
    uint64_t base = 0x140000000ull;
    const size_t bp = m.find("Preferred load address is ");
    if (bp != std::string::npos) base = strtoull(m.c_str() + bp + 26, NULL, 16);
    size_t from = 0, e;
    while ((e = m.find('\n', from)) != std::string::npos) {
        const char* l = m.c_str() + from;
        from = e + 1;
        while (*l == ' ') l++;
        if (strncmp(l, "0001:", 5)) continue;
        const char* n = strpbrk(l, " ");
        if (!n) continue;
        while (*n == ' ') n++;
        const char* ne = strpbrk(n, " \r\n");
        if (!ne) continue;
        const char* ap = ne;
        while (*ap == ' ') ap++;
        char* end = NULL;
        const uint64_t a = strtoull(ap, &end, 16);
        if (end == ap || a < base) continue;
        Sym s;
        s.rva = (uint32_t)(a - base);
        s.name = (uint32_t)s_sym_names.size();
        /* ?func_0041CBDC@@YAXPEAU... is func_0041CBDC */
        const char* cut = n;
        if (*cut == '?') { cut++; const char* at = strchr(cut, '@'); if (at && at < ne) ne = at; }
        s_sym_names.append(cut, (size_t)(ne - cut));
        s_sym_names.push_back(0);
        s_syms.push_back(s);
    }
    std::stable_sort(s_syms.begin(), s_syms.end(), [](const Sym& a, const Sym& b) { return a.rva < b.rva; });
}

/* Each offset in the game's own code named, if this log came from this build. */
static void name_frames(std::string& s)
{
    const std::string key = base_of(exe_path()) + "+0x";
    if (s.find(key) == std::string::npos) return;
    const std::string stamp = strf("exe linked %08X", exe_stamp());
    if (s.find(stamp) == std::string::npos) return;
    map_read();
    if (s_syms.empty()) return;
    std::string out;
    out.reserve(s.size() + 8192);
    size_t from = 0, p;
    while ((p = s.find(key, from)) != std::string::npos) {
        size_t e = p + key.size();
        uint32_t rva = 0;
        while (e < s.size() && isxdigit((unsigned char)s[e])) {
            const char c = s[e++];
            rva = rva * 16 + (uint32_t)(c <= '9' ? c - '0' : (c | 32) - 'a' + 10);
        }
        out.append(s, from, e - from);
        Sym probe;
        probe.rva = rva;
        probe.name = 0;
        auto it = std::upper_bound(s_syms.begin(), s_syms.end(), probe, [](const Sym& a, const Sym& b) { return a.rva < b.rva; });
        if (it != s_syms.begin()) {
            --it;
            out += strf(" (%s+0x%X)", s_sym_names.c_str() + it->name, rva - it->rva);
        }
        from = e;
    }
    out.append(s, from, std::string::npos);
    s.swap(out);
}

/* --- Windows' own records -------------------------------------------------------- */
/* What Windows wrote when this exe crashed or was closed as not responding, the last two weeks. It
 * sees the ends the game's own handler does not. */
static std::string windows_events(void)
{
    std::string out;
    const std::string exe = base_of(exe_path());
    EVT_HANDLE q = EvtQuery(NULL, L"Application",
                            L"*[System[(EventID=1000 or EventID=1002) and TimeCreated[timediff(@SystemTime) <= 1209600000]]]",
                            EvtQueryChannelPath | EvtQueryReverseDirection);
    if (!q) return out;
    EVT_HANDLE ev[16];
    DWORD got = 0;
    int kept = 0;
    std::vector<wchar_t> buf(1u << 16);
    while (kept < 8 && EvtNext(q, 16, ev, 2000, 0, &got)) {
        for (DWORD i = 0; i < got; i++) {
            DWORD used = 0, props = 0;
            if (kept < 8 && EvtRender(NULL, ev[i], EvtRenderEventXml, (DWORD)(buf.size() * sizeof(wchar_t)), buf.data(), &used, &props)) {
                const std::string x = narrow(buf.data());
                if (find_ci(x, exe, 0) != std::string::npos) { out += x + "\n\n"; kept++; }
            }
            EvtClose(ev[i]);
        }
    }
    EvtClose(q);
    return out;
}

/* --- a zip file ------------------------------------------------------------------ */
static uint32_t s_crc[256];
static INIT_ONCE s_crc_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK crc_init_once(PINIT_ONCE, PVOID, PVOID*)
{
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        s_crc[i] = c;
    }
    return TRUE;
}

static void crc_init(void)
{
    InitOnceExecuteOnce(&s_crc_once, crc_init_once, NULL, NULL);
}

static uint32_t crc_of(const std::string& d)
{
    uint32_t c = 0xFFFFFFFFu;
    for (unsigned char b : d) c = s_crc[(c ^ b) & 255] ^ (c >> 8);
    return ~c;
}

namespace {
struct Bits {
    std::vector<uint8_t>& o;
    uint32_t acc;
    int n;
    void put(uint32_t v, int bits)
    {
        acc |= v << n;
        n += bits;
        while (n >= 8) { o.push_back((uint8_t)acc); acc >>= 8; n -= 8; }
    }
    void end(void) { if (n) o.push_back((uint8_t)acc); acc = 0; n = 0; }
};
}

static uint32_t reversed(uint32_t v, int bits)
{
    uint32_t r = 0;
    for (int i = 0; i < bits; i++) { r = r << 1 | (v & 1); v >>= 1; }
    return r;
}

/* The fixed codes of RFC 1951, section 3.2.6. */
static void put_symbol(Bits& b, int s)
{
    if (s < 144)      b.put(reversed(0x30u + s, 8), 8);
    else if (s < 256) b.put(reversed(0x190u + s - 144, 9), 9);
    else if (s < 280) b.put(reversed((uint32_t)s - 256, 7), 7);
    else              b.put(reversed(0xC0u + s - 280, 8), 8);
}

/* DEFLATE with the fixed codes: a little of the ratio for no tables to build and send. A session's
 * log goes to about a tenth, and the saves, mostly zeros, to a few percent. */
static void deflate_fixed(const std::string& d, std::vector<uint8_t>& out)
{
    static const unsigned short len_base[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
    static const unsigned char len_extra[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
    static const unsigned short dist_base[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
    static const unsigned char dist_extra[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
    enum { WINDOW = 32768, HASH = 1 << 15, CHAIN = 32, MIN_MATCH = 3, MAX_MATCH = 258 };
    const uint8_t* in = (const uint8_t*)d.data();
    const size_t n = d.size();
    std::vector<int32_t> head(HASH, -1), prev(WINDOW, -1);
    auto hash = [&](size_t p) { return (uint32_t)((in[p] << 10) ^ (in[p + 1] << 5) ^ in[p + 2]) & (HASH - 1); };
    auto insert = [&](size_t p) {
        if (p + 2 >= n) return;
        const uint32_t h = hash(p);
        prev[p & (WINDOW - 1)] = head[h];
        head[h] = (int32_t)p;
    };
    Bits b = { out, 0, 0 };
    b.put(1, 1);   /* the last block */
    b.put(1, 2);   /* fixed codes */
    size_t i = 0;
    while (i < n) {
        size_t best = 0, dist = 0;
        if (i + MIN_MATCH <= n) {
            int32_t c = head[hash(i)];
            const size_t most = n - i < MAX_MATCH ? n - i : (size_t)MAX_MATCH;
            for (int k = 0; c >= 0 && i - (size_t)c < WINDOW && k < CHAIN; k++) {
                size_t l = 0;
                while (l < most && in[(size_t)c + l] == in[i + l]) l++;
                if (l > best) { best = l; dist = i - (size_t)c; if (l == most) break; }
                c = prev[(size_t)c & (WINDOW - 1)];
            }
        }
        if (best >= MIN_MATCH) {
            int ls = 28;
            while (len_base[ls] > best) ls--;
            put_symbol(b, 257 + ls);
            if (len_extra[ls]) b.put((uint32_t)(best - len_base[ls]), len_extra[ls]);
            int ds = 29;
            while (dist_base[ds] > dist) ds--;
            b.put(reversed((uint32_t)ds, 5), 5);
            if (dist_extra[ds]) b.put((uint32_t)(dist - dist_base[ds]), dist_extra[ds]);
            for (size_t k = 0; k < best; k++) insert(i + k);
            i += best;
        } else {
            put_symbol(b, in[i]);
            insert(i);
            i++;
        }
    }
    put_symbol(b, 256);
    b.end();
}

namespace {
struct ZipEntry { std::string name; uint32_t crc, csize, usize, offset; uint16_t method, time, date; };
struct Zip { FILE* f; std::vector<ZipEntry> e; uint16_t time, date; uint32_t at; int bad; };
}

static void put16(std::string& b, unsigned v) { b.push_back((char)v); b.push_back((char)(v >> 8)); }
static void put32(std::string& b, uint32_t v) { put16(b, v & 0xFFFF); put16(b, v >> 16); }

/* An entry has the report's time, or with when the time of a file (its local time, to two seconds). */
static void zip_add(Zip& z, const std::string& name, const std::string& data, const FILETIME* when = NULL)
{
    ZipEntry e;
    e.name = name;
    e.time = z.time;
    e.date = z.date;
    FILETIME local;
    WORD dd, dt;
    if (when && FileTimeToLocalFileTime(when, &local) && FileTimeToDosDateTime(&local, &dd, &dt)) {
        e.time = dt;
        e.date = dd;
    }
    e.usize = (uint32_t)data.size();
    e.crc = crc_of(data);
    e.offset = z.at;
    std::vector<uint8_t> c;
    deflate_fixed(data, c);
    const int store = c.size() >= data.size();
    e.method = store ? 0 : 8;
    e.csize = store ? e.usize : (uint32_t)c.size();
    std::string h;
    put32(h, 0x04034B50u); put16(h, 20); put16(h, 0x0800); put16(h, e.method);
    put16(h, e.time); put16(h, e.date); put32(h, e.crc); put32(h, e.csize); put32(h, e.usize);
    put16(h, (unsigned)name.size()); put16(h, 0);
    h += name;
    if (fwrite(h.data(), 1, h.size(), z.f) != h.size()) z.bad = 1;
    const void* body = store ? (const void*)data.data() : (const void*)c.data();
    if (e.csize && fwrite(body, 1, e.csize, z.f) != e.csize) z.bad = 1;
    z.at += (uint32_t)h.size() + e.csize;
    z.e.push_back(e);
}

static int zip_end(Zip& z)
{
    std::string cd;
    for (const ZipEntry& e : z.e) {
        put32(cd, 0x02014B50u); put16(cd, 20); put16(cd, 20); put16(cd, 0x0800); put16(cd, e.method);
        put16(cd, e.time); put16(cd, e.date); put32(cd, e.crc); put32(cd, e.csize); put32(cd, e.usize);
        put16(cd, (unsigned)e.name.size()); put16(cd, 0); put16(cd, 0); put16(cd, 0); put16(cd, 0); put32(cd, 0);
        put32(cd, e.offset);
        cd += e.name;
    }
    std::string eo;
    put32(eo, 0x06054B50u); put16(eo, 0); put16(eo, 0); put16(eo, (unsigned)z.e.size()); put16(eo, (unsigned)z.e.size());
    put32(eo, (uint32_t)cd.size()); put32(eo, z.at); put16(eo, 0);
    if (fwrite(cd.data(), 1, cd.size(), z.f) != cd.size() || fwrite(eo.data(), 1, eo.size(), z.f) != eo.size()) z.bad = 1;
    if (fclose(z.f)) z.bad = 1;
    return z.bad;
}

/* The shader cache's files and their sizes, and the pixel shaders built ahead (Build all shaders now): the mark the
 * build left when it finished, with its version and counts, and whether the file is of this build's form. */
static void note_shaders(std::string& note)
{
    const char* sc = ps3_settings_str("graphics", "shader_cache", "D3D12_SHADER_CACHE", NULL);
    if (!sc || !*sc || ps3_settings_ieq(sc, "off")) { note += "Shaders: no shader cache\n"; return; }
    std::string line = "Shaders:";
    static const char* const ext[] = { ".dxil", ".dxil.journal", ".dxil.prebuilt", ".fprogs", ".vprogs" };
    for (const char* e : ext) {
        WIN32_FILE_ATTRIBUTE_DATA a;
        if (GetFileAttributesExA((std::string(sc) + e).c_str(), GetFileExInfoStandard, &a))
            line += strf(" %s %.1f MB,", e + 1,
                         (double)(((unsigned long long)a.nFileSizeHigh << 32) | a.nFileSizeLow) / 1048576.0);
    }
    std::string done;
    if (read_capped(std::string(sc) + ".dxil.prebuilt.done", done, 4096, 0) && !done.empty()) {
        while (!done.empty() && (done.back() == '\n' || done.back() == '\r')) done.pop_back();
        std::string one;
        for (char c : done) {
            if (c == '\n') one += "; ";
            else if (c != '\r') one += c;
        }
        line += " built ahead by " + one;
    } else {
        line += " no build of the pixel shaders finished";
    }
    line += rsx_d3d12_prebuilt_current(sc) ? " (the file is this build's)" : " (no file of this build's)";
    if (read_capped(std::string(sc) + ".warmed", done, 4096, 0) && !done.empty()) {   /* the driver's cache: precompile.cpp */
        while (!done.empty() && (done.back() == '\n' || done.back() == '\r')) done.pop_back();
        std::replace(done.begin(), done.end(), '\n', ';');
        line += "; the driver prepared by " + done;
    } else {
        line += "; the driver not prepared";
    }
    note += line + "\n";
}

/* --- the report ------------------------------------------------------------------- */
/* The player's own progress, as the game checks it when it loads it: its icon and the time of each file go too. A
 * report's saves were refused without them ("The preferences save data failed to load", issue #7): the icon had
 * been left out, and every file had the report's time, where a profile's DATFEST holds the time it was written. The
 * time of each file goes into its entry, and to the second into save/times.txt ("<folder>/<file> <Unix time>").
 * The game's other images and its sounds stay out. */
static void add_saves(Zip& z, std::string& note)
{
    enum : unsigned long long { MOST = 96ull << 20 };
    const char* hdd0 = ps3_settings_str("paths", "hdd0", "PS3_HDD0_ROOT", NULL);
    if (!hdd0 || !*hdd0) { note += "Saves: no [paths] hdd0\n"; return; }
    std::string root = std::string(hdd0) + "\\home\\00000001\\savedata";
    std::replace(root.begin(), root.end(), '/', '\\');
    WIN32_FIND_DATAA d, f;
    HANDLE hd = FindFirstFileA((root + "\\*").c_str(), &d);
    if (hd == INVALID_HANDLE_VALUE) { note += "Saves: none\n"; return; }
    unsigned long long total = 0;
    int files = 0;
    std::string times;
    do {
        if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || d.cFileName[0] == '.') continue;
        const std::string sub = root + "\\" + d.cFileName;
        HANDLE hf = FindFirstFileA((sub + "\\*").c_str(), &f);
        if (hf == INVALID_HANDLE_VALUE) continue;
        do {
            if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            const char* ext = strrchr(f.cFileName, '.');
            if (ext && _stricmp(f.cFileName, "ICON0.PNG") &&
                (!_stricmp(ext, ".png") || !_stricmp(ext, ".pam") || !_stricmp(ext, ".at3")))
                continue;
            if (total + f.nFileSizeLow > MOST) continue;
            std::string data;
            if (!read_capped(sub + "\\" + f.cFileName, data, MOST, 0)) continue;
            zip_add(z, std::string("save/") + d.cFileName + "/" + f.cFileName, data, &f.ftLastWriteTime);
            const unsigned long long ft = (unsigned long long)f.ftLastWriteTime.dwHighDateTime << 32 |
                                          f.ftLastWriteTime.dwLowDateTime;
            times += strf("%s/%s %llu\n", d.cFileName, f.cFileName, (ft - 116444736000000000ull) / 10000000ull);
            total += data.size();
            files++;
        } while (FindNextFileA(hf, &f));
        FindClose(hf);
    } while (FindNextFileA(hd, &d));
    FindClose(hd);
    if (files) zip_add(z, "save/times.txt", times);
    note += strf("Saves: %d files, %llu bytes\n", files, total);
}

/* A folder's subfolders, sorted by name. */
static std::vector<std::string> subfolders(const std::string& dir)
{
    std::vector<std::string> out;
    WIN32_FIND_DATAA d;
    HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &d);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if ((d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && d.cFileName[0] != '.') out.push_back(d.cFileName);
    } while (FindNextFileA(h, &d));
    FindClose(h);
    std::sort(out.begin(), out.end());
    return out;
}

/* The saves as each session found them. cellSaveData keeps the newest copies of a save before it is written over
 * (Save backups, system.save_backups), in <savedata>_backup/<folder>/<YYYYMMDD-HHMMSS>: for a folder written since a
 * session began, the first copy made after its start holds it as the session found it, and a folder with none is as
 * save/ has it. A session's pad recording played back on that starts where the session started: issue #9's report held
 * the profile as its last session left it, and the game loaded another checkpoint. The copies go once each under
 * save-backup/<folder>/<copy>/, their times in save-backup/times.txt, and save-backup/starts.txt says for each session
 * which copies make its start ("<session> <folder> <copy>", "oldest-kept" when older ones may have been dropped).
 * Copies made before 0.1.0-alpha.12 have the time of the copy: their DATFEST says when the save was written. */
static void add_save_starts(Zip& z, std::string& note, const std::vector<std::string>& sessions)
{
    enum : unsigned long long { MOST = 64ull << 20 };
    const char* hdd0 = ps3_settings_str("paths", "hdd0", "PS3_HDD0_ROOT", NULL);
    if (!hdd0 || !*hdd0 || sessions.empty()) return;
    std::string root = std::string(hdd0) + "\\home\\00000001\\savedata_backup";
    std::replace(root.begin(), root.end(), '/', '\\');
    const std::vector<std::string> folders = subfolders(root);
    if (folders.empty()) {
        note += "Saves at the sessions' starts: no backups (Save backups off, or nothing saved over)\n";
        return;
    }
    const int keep = atoi(ps3_settings_str("system", "save_backups", NULL, "5"));
    std::vector<std::string> packed;
    std::string starts, times, lines;
    unsigned long long total = 0;
    int files = 0;
    for (const std::string& s : sessions) {
        std::string from;
        for (const std::string& f : folders) {
            const std::vector<std::string> copies = subfolders(root + "\\" + f);
            const auto it = std::lower_bound(copies.begin(), copies.end(), s);
            if (it == copies.end()) continue;             /* not saved over since: as save/ has it */
            const std::string key = f + "/" + *it;
            const bool oldest = it == copies.begin() && keep > 0 && (int)copies.size() >= keep;
            starts += s + " " + f + " " + *it + (oldest ? " oldest-kept" : "") + "\n";
            from += strf("%s%s from the copy of %s%s", from.empty() ? "" : ", ", f.c_str(), it->c_str(),
                         oldest ? " (the oldest kept: an older one may be gone)" : "");
            if (std::find(packed.begin(), packed.end(), key) != packed.end()) continue;
            packed.push_back(key);
            const std::string dir = root + "\\" + f + "\\" + *it;
            WIN32_FIND_DATAA d;
            HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &d);
            if (h == INVALID_HANDLE_VALUE) continue;
            do {
                if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                const char* ext = strrchr(d.cFileName, '.');
                if (ext && _stricmp(d.cFileName, "ICON0.PNG") &&
                    (!_stricmp(ext, ".png") || !_stricmp(ext, ".pam") || !_stricmp(ext, ".at3")))
                    continue;
                if (total + d.nFileSizeLow > MOST) continue;
                std::string data;
                if (!read_capped(dir + "\\" + d.cFileName, data, MOST, 0)) continue;
                zip_add(z, "save-backup/" + key + "/" + d.cFileName, data, &d.ftLastWriteTime);
                const unsigned long long ft = (unsigned long long)d.ftLastWriteTime.dwHighDateTime << 32 |
                                              d.ftLastWriteTime.dwLowDateTime;
                times += strf("%s/%s %llu\n", key.c_str(), d.cFileName, (ft - 116444736000000000ull) / 10000000ull);
                total += data.size();
                files++;
            } while (FindNextFileA(h, &d));
            FindClose(h);
        }
        lines += "  " + s + ": " + (from.empty() ? std::string("as save/ has them") : from) + "\n";
    }
    if (!starts.empty()) {
        zip_add(z, "save-backup/starts.txt", starts);
        zip_add(z, "save-backup/times.txt", times);
    }
    note += strf("Saves at the sessions' starts (%d files from %d backup%s, %llu bytes):\n", files, (int)packed.size(),
                 packed.size() == 1 ? "" : "s", total) + lines;
}

int gowa_report_create(int with_saves, char* out, size_t n)
{
    enum { MAX_SESSIONS = 3 };
    crc_init();
    hide_init();
    const std::string dir = logs_dir();
    CreateDirectoryA(dir.c_str(), NULL);
    SYSTEMTIME st;
    GetLocalTime(&st);
    const std::string zip_path = dir + strf("\\report-%04u%02u%02u-%02u%02u%02u.zip", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    Zip z;
    z.f = fopen(zip_path.c_str(), "wb");
    if (!z.f) return -1;
    z.time = (uint16_t)(st.wHour << 11 | st.wMinute << 5 | st.wSecond / 2);
    z.date = (uint16_t)((st.wYear - 1980) << 9 | st.wMonth << 5 | st.wDay);
    z.at = 0;
    z.bad = 0;

    std::string note = strf("Ascension-R problem report, made %04u-%02u-%02u %02u:%02u:%02u\n\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    note += system_text();
    const std::string files = foreign_files();
    if (!files.empty()) note += "Beside Ascension-R.exe, not its own: " + files + "\n";
    GameInfo g;
    const char* vfs = ps3_settings_str("paths", "vfs", "PS3_VFS_ROOT", NULL);
    if (vfs && *vfs) {
        const GameState gs = settings_game(&g);
        if (gs == GAME_INCOMPLETE) {
            wchar_t t[320];
            game_files_text(&g, t, sizeof t / sizeof t[0]);
            note += "Game files: " + narrow(t) + "\n";
        } else if (g.films_bad) {
            note += g.files ? "Game files: the needed ones as they should be\n" : "";
        } else if (g.files) {
            note += strf("Game files: all %d as 1.12 has them\n", g.files);
        }
        if (g.archives_changed) {
            wchar_t t[320];
            game_changed_text(&g, t, sizeof t / sizeof t[0]);
            note += "Game files: " + narrow(t) + strf("; its table has %llu bytes, not %llu", g.changed_table, g.changed_want) +
                    (g.archives_changed > 1 ? strf(" (%d such archives)\n", g.archives_changed) : "\n");
        }
        if (g.title_id[0] && !g.files && g.dir[0] && gs != GAME_OTHER_TITLE) {   /* a release with no list of its files: what they are */
            std::string all;
            game_archives_each(g.dir, archive_line, &all);
            if (g.update[0]) {
                all += "\nThe update's:\n";
                game_archives_each(g.update, archive_line, &all);
            }
            zip_add(z, "archives.txt", all);
            note += "The game's archives: archives.txt (names, sizes and checksums)\n";
            all.clear();
            game_mp_files_each(g.dir, mp_file_line, &all);
            if (g.update[0]) game_mp_files_each(g.update, mp_file_line, &all);
            if (!all.empty()) {
                zip_add(z, "multiplayer-files.txt", all);
                note += "The files multiplayer plays from: multiplayer-files.txt (sizes and checksums)\n";
            }
        }
        if (g.films_bad) {
            wchar_t t[320];
            game_films_text(&g, t, sizeof t / sizeof t[0]);
            note += "Extra films: " + narrow(t) + (g.films_bad > 1 ? " (and the other one)\n" : "\n");
        }
        note += strf("GOWA.elf: %s\n", gs == GAME_OK ? "the one this port is lifted from" : gs == GAME_NO_ELF ? "not there"
                                       : gs == GAME_INCOMPLETE ? "not looked at, the game's files come first"
                                                               : "not the one this port is lifted from");
    }
    note += "\nSessions:\n";

    /* The sessions the game ran in, or was to start in; with none, the newest there is. */
    const std::vector<std::string> logs = session_logs();
    std::vector<std::string> stamps;   /* the sessions' starts, "YYYYMMDD-HHMMSS" from "session-<it>.log" */
    int added = 0;
    for (int pass = 0; pass < 2 && !added; pass++) {
        for (const std::string& name : logs) {
            if (added >= (pass ? 1 : MAX_SESSIONS)) break;
            std::string log, why;
            if (!read_capped(dir + "\\" + name, log, 256u << 10, 8u << 20)) continue;
            const SessionEnd end = session_end_of(log, &why);
            if (!pass && end == SESSION_NONE) continue;
            hide_in(why);
            note += name + ": " + session_end_name(end) + (why.empty() ? "" : ": " + why) + "\n";
            std::string up, asked, fg;
            if (fsr_of(log, &up, &asked, &fg))
                note += "  AMD FSR: upscaler " + up + (asked.empty() ? " (the newest the GPU takes)" : " (asked for " + asked + ")") +
                        (fg.empty() ? "" : ", frame generation " + fg) + "\n";
            const std::string anr = anr_of(log);
            if (!anr.empty()) note += "  ANR FG: " + anr + "\n";
            const std::string audio = audio_of(log);
            if (!audio.empty()) note += "  Audio: " + audio + "\n";
            std::string dlls = dlls_of(log);
            hide_in(dlls);
            if (!dlls.empty()) note += "  DLLs of other programs: " + dlls + "\n";
            const std::string load = load_of(log);
            if (!load.empty()) note += "  Load: " + load + "\n";
            hide_in(log);
            name_frames(log);
            zip_add(z, "logs/" + name, log);
            std::string pad;
            const std::string pad_name = name.substr(0, name.size() - 4) + ".pad";
            if (read_capped(dir + "\\" + pad_name, pad, 1u << 16, 24u << 20) && !pad.empty()) {
                hide_in(pad);
                zip_add(z, "logs/" + pad_name, pad);
            }
            if (name.size() >= 27 && !name.compare(0, 8, "session-")) stamps.push_back(name.substr(8, 15));
            added++;
        }
    }
    if (!added) note += "(no session logs)\n";
    note_shaders(note);
    /* The mods folder's mods as the game takes them (mods.h): names and counts, no paths; a zip not unpacked here. */
    {
        ModList mods;
        mods_scan(&mods, 0);
        note += "Mods: " + mods_summary(mods) + "\n";
    }
    note += "\n";

#ifdef PORT_GAME_MODULE
    /* The Kit: how the game's code was built on this PC, or how far that got (gowa.py kit-build). */
    {
        const std::string d = dir_of(ps3_settings_path());
        std::string blog;
        if (read_capped((d.empty() ? std::string(".") : d) + "\\game-code\\build.log", blog, 64u << 10, 192u << 10) && !blog.empty()) {
            hide_in(blog);
            zip_add(z, "build.log", blog);
            note += "The game's code: build.log\n\n";
        }
    }
#endif
    /* Multiplayer: what its node did (multiplayer.cpp, scripts/mp_node.py), the players' addresses hidden. */
    {
        const std::string d = dir_of(ps3_settings_path());
        std::string nlog;
        if (read_capped((d.empty() ? std::string(".") : d) + "\\online\\node.log", nlog, 64u << 10, 192u << 10) &&
            !nlog.empty()) {
            hide_in(nlog);
            zip_add(z, "multiplayer-node.log", nlog);
            note += "Multiplayer: multiplayer-node.log\n\n";
        }
    }
    /* The code that ran with no lift of it, over the sessions (main.cpp, runtime/diag/missed_code.c): which SPU
     * program a run into the interpreter was in (issue #75). */
    {
        std::string missed;
        if (read_capped(dir + "\\missed_code.txt", missed, 256u << 10, 0) && !missed.empty()) {
            hide_in(missed);
            zip_add(z, "logs/missed_code.txt", missed);
        }
    }
    std::string ini;
    if (read_capped(ps3_settings_path(), ini, 1u << 20, 0) && !ini.empty()) {
        hide_in(ini);
        zip_add(z, "settings.ini", ini);
    }
    std::string events = windows_events();
    if (!events.empty()) {
        hide_in(events);
        zip_add(z, "windows_events.txt", events);
    }
    if (with_saves) {
        add_saves(z, note);
        add_save_starts(z, note, stamps);
    }
    hide_in(note);
    zip_add(z, "report.txt", note);
    if (zip_end(z)) {
        DeleteFileA(zip_path.c_str());
        return -1;
    }
    snprintf(out, n, "%s", zip_path.c_str());
    return 0;
}

static void zip_walk_dir(Zip& z, const std::wstring& base, const std::wstring& rel_fs,
                         const std::wstring& rel_zip, int* files, int depth)
{
    if (z.bad || depth > 32) {
        if (depth > 32) z.bad = 1;
        return;
    }
    const std::wstring full = rel_fs.empty() ? base : base + L"\\" + rel_fs;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((full + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, 0);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND) z.bad = 1;
        return;
    }
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        const std::wstring sub_fs = rel_fs.empty() ? std::wstring(fd.cFileName) : rel_fs + L"\\" + fd.cFileName;
        const std::wstring sub_zip = rel_zip.empty() ? std::wstring(fd.cFileName) : rel_zip + L"/" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            zip_walk_dir(z, base, sub_fs, sub_zip, files, depth + 1);
        } else {
            if (z.e.size() >= 65535) { z.bad = 1; break; }
            const std::wstring file_full = full + L"\\" + fd.cFileName;
            HANDLE hf = CreateFileW(file_full.c_str(), GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
            if (hf == INVALID_HANDLE_VALUE) { z.bad = 1; break; }
            LARGE_INTEGER sz;
            const int size_ok = GetFileSizeEx(hf, &sz) && sz.QuadPart >= 0 && sz.QuadPart <= (100LL << 20) &&
                                (uint64_t)z.at + (uint64_t)sz.QuadPart < 0xF0000000ULL;
            if (!size_ok) {
                CloseHandle(hf);
                z.bad = 1;
                break;
            }
            std::string data((size_t)sz.QuadPart, '\0');
            DWORD got = 0;
            const int read_ok = sz.QuadPart == 0 || (ReadFile(hf, &data[0], (DWORD)sz.QuadPart, &got, NULL) && got == (DWORD)sz.QuadPart);
            CloseHandle(hf);
            if (!read_ok) { z.bad = 1; break; }
            const int n = WideCharToMultiByte(CP_UTF8, 0, sub_zip.c_str(), -1, NULL, 0, NULL, NULL);
            if (n <= 1) { z.bad = 1; break; }
            std::string rel_u8((size_t)n - 1, '\0');
            WideCharToMultiByte(CP_UTF8, 0, sub_zip.c_str(), -1, &rel_u8[0], n, NULL, NULL);
            zip_add(z, rel_u8, data, &fd.ftLastWriteTime);
            if (files) (*files)++;
        }
        if (z.bad) break;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

int gowa_zip_folder(const wchar_t* dir, const wchar_t* zip_path, char* why, size_t why_len, int* files_out,
                    const wchar_t* also, const wchar_t* also_as)
{
    if (files_out) *files_out = 0;
    if (!dir || !*dir || !zip_path || !*zip_path) {
        if (why && why_len) snprintf(why, why_len, "invalid parameters");
        return -1;
    }
    std::wstring base(dir);
    while (base.size() > 3 && (base.back() == L'\\' || base.back() == L'/')) base.pop_back();
    crc_init();
    Zip z = {};
    SYSTEMTIME st;
    GetLocalTime(&st);
    FILETIME ft;
    SystemTimeToFileTime(&st, &ft);
    FILETIME local;
    FileTimeToLocalFileTime(&ft, &local);
    FileTimeToDosDateTime(&local, &z.date, &z.time);
    const std::wstring tmp_path = std::wstring(zip_path) + L".tmp." +
                                  std::to_wstring(GetCurrentProcessId()) + L"." +
                                  std::to_wstring(GetTickCount64());
    z.f = _wfopen(tmp_path.c_str(), L"wb");
    if (!z.f) {
        if (why && why_len) snprintf(why, why_len, "could not create destination zip file");
        return -1;
    }
    int files = 0;
    zip_walk_dir(z, base, std::wstring(), std::wstring(), &files, 0);
    if (also && *also) zip_walk_dir(z, also, std::wstring(), also_as, &files, 0);
    if (files_out) *files_out = files;
    if (zip_end(z) != 0 || z.bad) {
        if (why && why_len) snprintf(why, why_len, "error writing zip archive");
        _wremove(tmp_path.c_str());
        return -1;
    }
    if (!MoveFileExW(tmp_path.c_str(), zip_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        if (why && why_len) snprintf(why, why_len, "could not save destination zip file");
        _wremove(tmp_path.c_str());
        return -1;
    }
    return 0;
}

#else   /* not Windows */
void gowa_report_session_start(const char*) {}
void gowa_where(const void*, char* out, size_t n) { if (n) out[0] = 0; }
void gowa_freeze_watch_start(void) {}
SessionEnd gowa_last_session(int* fg_stuck) { if (fg_stuck) *fg_stuck = 0; return SESSION_NONE; }
int gowa_gpu_lost_lately(void) { return 0; }
int gowa_report_create(int, char*, size_t) { return -1; }
int gowa_zip_folder(const wchar_t*, const wchar_t*, char*, size_t, int*, const wchar_t*, const wchar_t*) { return -1; }
#endif
