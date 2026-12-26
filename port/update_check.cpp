/*
 * Ascension-R -- asking GitHub for a newer release, for the launcher (update_check.h)
 *
 * One GET of the repository's releases from api.github.com, with WinHTTP as game_prepare.cpp's downloads (Windows'
 * proxy settings, TLS), on a thread of its own: the launcher never waits for it, and a PC with no network sees
 * nothing. GitHub lets a client with no account ask 60 times an hour; this asks at most once every six hours, and
 * says who it is in its User-Agent ("Ascension-R/<version>") as GitHub wants, and nothing else.
 *
 * update_check.txt, beside the settings file, keeps what the last answer said, so the notice shows at once at the next
 * start and the settings file is not written behind the player's back:
 *     checked <unix seconds>
 *     latest <tag> <page>          (when a newer release was out)
 *     dismissed <tag>              (its notice closed)
 */
#include "update_check.h"
#include "version.h"
#include "game_find.h"
#include "game_prepare.h"
#include "mods.h"
#include "ps3emu/ps3_settings.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <string>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "shell32.lib")

static const long long k_every = 6 * 3600;   /* seconds between two questions */
static const size_t k_most = 8u << 20;       /* a list longer than this is not read */

static HANDLE s_thread;
static HWND s_hwnd;
static UINT s_msg;
static void* volatile s_request;   /* the request under way, for update_check_end to drop */
static UpdateRelease s_found;      /* the thread's answer, read on the launcher's thread at its message */

static std::string cache_path(void)
{
    const char* sp = ps3_settings_path();
    std::string p = sp ? sp : "";
    const size_t slash = p.find_last_of("/\\");
    return (slash == std::string::npos ? std::string() : p.substr(0, slash + 1)) + "update_check.txt";
}

struct Cache {
    long long checked;
    UpdateRelease latest;   /* tag[0] == 0: none */
    char dismissed[48];
};

static void cache_read(Cache* c)
{
    memset(c, 0, sizeof *c);
    FILE* f = fopen(cache_path().c_str(), "r");
    if (!f) return;
    char line[768];
    while (fgets(line, sizeof line, f)) {
        char a[160], b[300], sha[80];
        unsigned long long sz = 0;
        long long t;
        if (sscanf(line, "checked %lld", &t) == 1) c->checked = t;
        else if (sscanf(line, "latest %47s %255s", a, b) == 2) {
            snprintf(c->latest.tag, sizeof c->latest.tag, "%s", a);
            snprintf(c->latest.url, sizeof c->latest.url, "%s", b);
        } else if (sscanf(line, "asset %127s %llu %64s %255s", a, &sz, sha, b) == 4) {
            snprintf(c->latest.asset_name, sizeof c->latest.asset_name, "%s", a);
            c->latest.asset_size = sz;
            snprintf(c->latest.asset_sha256, sizeof c->latest.asset_sha256, "%s", sha);
            snprintf(c->latest.asset_url, sizeof c->latest.asset_url, "%s", b);
        } else if (sscanf(line, "dismissed %47s", a) == 1) snprintf(c->dismissed, sizeof c->dismissed, "%s", a);
    }
    fclose(f);
    if (!update_has_asset(&c->latest)) {
        c->latest.asset_name[0] = c->latest.asset_url[0] = c->latest.asset_sha256[0] = 0;
        c->latest.asset_size = 0;
    }
}

static void cache_write(const Cache& c)
{
    const std::string p = cache_path(), tmp = p + ".tmp";
    FILE* f = fopen(tmp.c_str(), "w");
    if (!f) return;
    fprintf(f, "checked %lld\n", c.checked);
    if (c.latest.tag[0]) {
        fprintf(f, "latest %s %s\n", c.latest.tag, c.latest.url);
        if (update_has_asset(&c.latest))
            fprintf(f, "asset %s %llu %s %s\n", c.latest.asset_name, c.latest.asset_size,
                    c.latest.asset_sha256, c.latest.asset_url);
    }
    if (c.dismissed[0]) fprintf(f, "dismissed %s\n", c.dismissed);
    const int ok = !ferror(f);
    if (fclose(f) || !ok || !MoveFileExA(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileA(tmp.c_str());
}

/* A release from the file still worth saying: newer than this one, with its page where it should be. */
static int still_newer(const UpdateRelease& r)
{
    ArVersion v, cur;
    return r.tag[0] && update_version_parse(r.tag, &v) && update_version_parse(AR_VERSION, &cur) &&
           update_version_cmp(v, cur) > 0 && !strncmp(r.url, UPDATE_PAGE_PREFIX, sizeof UPDATE_PAGE_PREFIX - 1);
}

static int read_file(const char* path, std::string& out)
{
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    char buf[65536];
    size_t got;
    while ((got = fread(buf, 1, sizeof buf, f)) > 0 && out.size() < k_most) out.append(buf, got);
    fclose(f);
    return out.size() < k_most;
}

static int fetch(std::string& out)
{
    wchar_t agent[64];
    swprintf(agent, 64, L"Ascension-R/%hs", AR_VERSION);
    HINTERNET ses = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) return 0;
    WinHttpSetTimeouts(ses, 5000, 5000, 5000, 5000);
    HINTERNET con = WinHttpConnect(ses, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", L"/repos/rigaz29/Ascension-R/releases?per_page=30", NULL,
                                             WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                        : NULL;
    int ok = 0;
    if (req) {
        InterlockedExchangePointer(&s_request, req);
        DWORD status = 0, size = sizeof status;
        if (WinHttpSendRequest(req, L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n",
                               (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(req, NULL) &&
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                &status, &size, WINHTTP_NO_HEADER_INDEX) &&
            status == 200) {
            ok = 1;
            for (;;) {
                DWORD ready = 0, got = 0;
                if (!WinHttpQueryDataAvailable(req, &ready)) { ok = 0; break; }
                if (!ready) break;
                if (out.size() + ready > k_most) { ok = 0; break; }
                const size_t at = out.size();
                out.resize(at + ready);
                if (!WinHttpReadData(req, &out[at], ready, &got)) { ok = 0; break; }
                out.resize(at + got);
            }
        }
        if (InterlockedExchangePointer(&s_request, NULL)) WinHttpCloseHandle(req);
        else ok = 0;   /* dropped by update_check_end */
    }
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return ok;
}

static DWORD WINAPI check_thread(void*)
{
    std::string body;
    const char* feed = getenv("GOWA_UPDATE_FEED");
    const int got = feed && *feed ? read_file(feed, body) : fetch(body);
    UpdateRelease r = {};
    const int st = got ? update_pick(body.data(), body.size(), AR_VERSION, &r) : -1;
    s_found = r;
    PostMessageA(s_hwnd, s_msg, (WPARAM)(st + 1), 0);   /* 0 failed, 1 none newer, 2 found */
    return 0;
}

void update_check_begin(void* hwnd, unsigned msg, UpdateState* st)
{
    memset(st, 0, sizeof *st);
    Cache c;
    cache_read(&c);
    if (still_newer(c.latest)) {
        st->known = 1;
        st->rel = c.latest;
    }
    snprintf(st->dismissed, sizeof st->dismissed, "%s", c.dismissed);
    const char* feed = getenv("GOWA_UPDATE_FEED");
    const long long now = (long long)time(NULL);
    if (!(feed && *feed) && c.checked <= now && now - c.checked < k_every) return;   /* asked not long ago */
    if (s_thread) return;
    s_hwnd = (HWND)hwnd;
    s_msg = msg;
    s_thread = CreateThread(NULL, 0, check_thread, NULL, 0, NULL);
}

void update_check_done(UpdateState* st, unsigned long long wparam)
{
    if (s_thread) {
        WaitForSingleObject(s_thread, INFINITE);   /* it has posted: it is ending */
        CloseHandle(s_thread);
        s_thread = NULL;
    }
    const int status = (int)wparam - 1;
    if (status < 0) return;   /* no answer: asked again at the next start */
    st->known = status == 1;
    if (st->known) st->rel = s_found;
    Cache c;
    cache_read(&c);
    c.checked = (long long)time(NULL);
    if (st->known) c.latest = st->rel;
    else memset(&c.latest, 0, sizeof c.latest);
    snprintf(c.dismissed, sizeof c.dismissed, "%s", st->dismissed);
    cache_write(c);
}

void update_check_dismiss(UpdateState* st)
{
    snprintf(st->dismissed, sizeof st->dismissed, "%s", st->rel.tag);
    Cache c;
    cache_read(&c);
    snprintf(c.dismissed, sizeof c.dismissed, "%s", st->dismissed);
    cache_write(c);
}

void update_check_end(void)
{
    if (!s_thread) return;
    if (void* r = InterlockedExchangePointer(&s_request, NULL)) WinHttpCloseHandle(r);   /* its wait ends */
    WaitForSingleObject(s_thread, 3000);
    CloseHandle(s_thread);
    s_thread = NULL;
}

/* ---------------------------------------------------------------------------
 * Self-updater: download, verify SHA-256, stage, and apply via --apply-update
 * -----------------------------------------------------------------------*/
static struct {
    HANDLE thread;
    HWND hwnd;
    UINT msg;
    GameProgress p;
    volatile LONG running;
    int ready;
    UpdateRelease rel;
    std::wstring install_dir;
    std::wstring update_root;
    std::wstring src_dir;
    char result[480];
} s_dl;

static std::wstring wide_u8(const char* s)
{
    if (!s || !*s) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 1) return std::wstring();
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    w.resize((size_t)n - 1);
    return w;
}

static std::string utf8_w(const wchar_t* s)
{
    if (!s || !*s) return std::string();
    const int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, NULL, 0, NULL, NULL);
    if (n <= 1) return std::string();
    std::string u((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, -1, &u[0], n, NULL, NULL);
    u.resize((size_t)n - 1);
    return u;
}

static std::wstring strip_trail_sep(std::wstring p)
{
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    if (p.size() == 2 && p[1] == L':') p += L'\\';
    return p;
}

static std::wstring full_path(const std::wstring& p)
{
    DWORD n = GetFullPathNameW(p.c_str(), 0, NULL, NULL);
    if (!n) return std::wstring();
    std::wstring out((size_t)n, L'\0');
    DWORD got = GetFullPathNameW(p.c_str(), n, &out[0], NULL);
    if (!got || got >= n) return std::wstring();
    out.resize(got);
    return strip_trail_sep(out);
}

static bool path_is_inside(const std::wstring& child, const std::wstring& parent)
{
    const std::wstring c = full_path(child), p = full_path(parent);
    if (c.empty() || p.empty() || c.size() <= p.size()) return false;
    if (_wcsnicmp(c.c_str(), p.c_str(), p.size()) != 0) return false;
    return p.back() == L'\\' ? true : (c[p.size()] == L'\\' || c[p.size()] == L'/');
}

static bool path_exists_file(const std::wstring& p)
{
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static bool path_exists_dir(const std::wstring& p)
{
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static std::wstring self_dir(void)
{
    std::wstring exe(32768, L'\0');
    DWORD n = GetModuleFileNameW(NULL, &exe[0], (DWORD)exe.size());
    if (!n || n >= exe.size()) return std::wstring();
    exe.resize(n);
    const size_t slash = exe.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : strip_trail_sep(exe.substr(0, slash));
}

static bool dir_writable(const std::wstring& dir)
{
    wchar_t name[96];
    swprintf(name, 96, L"\\.update-write-test-%lu", (unsigned long)GetCurrentProcessId());
    const std::wstring probe = dir + name;
    HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

static bool make_dir_recursive(const std::wstring& dir)
{
    if (path_exists_dir(dir)) return true;
    if (CreateDirectoryW(dir.c_str(), NULL) || GetLastError() == ERROR_ALREADY_EXISTS) return true;
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash == std::wstring::npos || slash < 2) return false;
    if (!make_dir_recursive(dir.substr(0, slash))) return false;
    return CreateDirectoryW(dir.c_str(), NULL) || GetLastError() == ERROR_ALREADY_EXISTS;
}

static std::wstring unwrap_stage_dir(const std::wstring& stage)
{
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((stage + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, 0);
    if (h == INVALID_HANDLE_VALUE) return stage;
    int dirs = 0, files = 0;
    std::wstring only;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            dirs++;
            only = fd.cFileName;
        } else {
            files++;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (dirs == 1 && files == 0) return stage + L"\\" + only;
    return stage;
}

static unsigned long long file_size_bytes(const std::wstring& path)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a)) return 0;
    return ((unsigned long long)a.nFileSizeHigh << 32) | a.nFileSizeLow;
}

/* Windows CommandLineToArgvW-compatible quoting for arbitrary Unicode paths. */
static std::wstring quote_win_arg(const std::wstring& arg)
{
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
    std::wstring out;
    out.push_back(L'"');
    size_t backslashes = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') {
            backslashes++;
        } else if (c == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
            backslashes = 0;
        } else {
            out.append(backslashes, L'\\');
            out.push_back(c);
            backslashes = 0;
        }
    }
    out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

static int hex_ieq(const char* a, const char* b)
{
    for (int i = 0; i < 64; i++) {
        char ca = a[i], cb = b[i];
        if (ca >= 'A' && ca <= 'F') ca = (char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'F') cb = (char)(cb - 'A' + 'a');
        if (ca != cb) return 0;
    }
    return a[64] == 0 && b[64] == 0;
}

static DWORD WINAPI update_dl_thread(void*)
{
    std::string err;
    const std::wstring zip = s_dl.update_root + L"\\update.zip";
    const std::wstring stage = s_dl.update_root + L"\\stage";
    mods_remove_tree(s_dl.update_root, s_dl.install_dir);
    if (!make_dir_recursive(s_dl.update_root)) {
        err = "could not create temporary update folder";
    }
    if (err.empty()) {
        InterlockedExchange(&s_dl.p.phase, GP_DOWNLOAD);
        wchar_t werr[400] = L"";
        if (!game_download(wide_u8(s_dl.rel.asset_url).c_str(), zip.c_str(), L"Ascension-R", &s_dl.p, werr, 400)) {
            err = s_dl.p.stop ? "stopped" : (werr[0] ? utf8_w(werr) : "the download failed");
        }
    }
    if (err.empty()) {
        InterlockedExchange(&s_dl.p.phase, GP_VERIFY);
        if (s_dl.rel.asset_size > 0 && file_size_bytes(zip) != s_dl.rel.asset_size) {
            err = "the downloaded file size does not match GitHub's release";
        } else {
            char hex[65] = "";
            if (!game_file_sha256(zip.c_str(), hex) || !hex_ieq(hex, s_dl.rel.asset_sha256))
                err = "the downloaded file failed SHA-256 verification";
        }
    }
    if (err.empty() && s_dl.p.stop) err = "stopped";
    if (err.empty()) {
        InterlockedExchange(&s_dl.p.phase, GP_UNPACK);
        err = mods_unzip(zip, stage);
    }
    if (err.empty() && s_dl.p.stop) err = "stopped";
    if (err.empty()) {
        const std::wstring src = unwrap_stage_dir(stage);
        if (!path_exists_file(src + L"\\Ascension-R.exe")) {
            err = "the release zip does not contain Ascension-R.exe";
        } else {
            DeleteFileW(zip.c_str());
            s_dl.src_dir = src;
            s_dl.ready = 1;
        }
    }
    if (!err.empty()) {
        mods_remove_tree(s_dl.update_root, s_dl.install_dir);
    }
    snprintf(s_dl.result, sizeof s_dl.result, "%s", err.c_str());
    InterlockedExchange(&s_dl.running, 0);
    PostMessageA(s_dl.hwnd, s_dl.msg, (WPARAM)(s_dl.ready ? 1 : 0), 0);
    return 0;
}

int update_install_begin(void* hwnd, unsigned msg, const UpdateRelease* rel, char* err, size_t err_n)
{
    if (err && err_n) err[0] = 0;
    if (s_dl.running) {
        if (err && err_n) snprintf(err, err_n, "an update is already in progress");
        return 0;
    }
    if (!update_has_asset(rel)) {
        if (err && err_n) snprintf(err, err_n, "this release has no verified Windows zip asset");
        return 0;
    }
    const std::wstring dir = self_dir();
    if (dir.empty()) {
        if (err && err_n) snprintf(err, err_n, "could not determine install folder");
        return 0;
    }
    if (!dir_writable(dir)) {
        if (err && err_n) snprintf(err, err_n, "the install folder is not writable; download manually instead");
        return 0;
    }
    ULARGE_INTEGER avail = {};
    const unsigned long long min_free = 512ull << 20;
    const unsigned long long need = (rel->asset_size > min_free / 3) ? rel->asset_size * 3 : min_free;
    if (GetDiskFreeSpaceExW(dir.c_str(), &avail, NULL, NULL) && avail.QuadPart < need) {
        if (err && err_n) snprintf(err, err_n, "not enough free disk space in the install folder");
        return 0;
    }
    if (s_dl.thread) { CloseHandle(s_dl.thread); s_dl.thread = NULL; }
    memset((void*)&s_dl.p, 0, sizeof s_dl.p);
    s_dl.hwnd = (HWND)hwnd;
    s_dl.msg = msg;
    s_dl.ready = 0;
    s_dl.rel = *rel;
    s_dl.install_dir = dir;
    s_dl.update_root = dir + L"\\.update";
    s_dl.src_dir.clear();
    s_dl.result[0] = 0;
    InterlockedExchange(&s_dl.running, 1);
    s_dl.thread = CreateThread(NULL, 0, update_dl_thread, NULL, 0, NULL);
    if (!s_dl.thread) {
        InterlockedExchange(&s_dl.running, 0);
        if (err && err_n) snprintf(err, err_n, "could not start the update thread");
        return 0;
    }
    return 1;
}

void update_install_stop(void)
{
    if (s_dl.running) game_progress_stop(&s_dl.p);
}

void update_install_status(UpdateInstallInfo* out)
{
    memset(out, 0, sizeof *out);
    out->running = s_dl.running != 0;
    out->ready = s_dl.ready;
    out->phase = s_dl.p.phase;
    out->done = s_dl.p.done;
    out->total = s_dl.p.total;
    snprintf(out->tag, sizeof out->tag, "%s", s_dl.rel.tag);
}

int update_install_done(unsigned long long wparam, char* err, size_t err_n)
{
    if (err && err_n) err[0] = 0;
    if (s_dl.thread) {
        WaitForSingleObject(s_dl.thread, INFINITE);
        CloseHandle(s_dl.thread);
        s_dl.thread = NULL;
    }
    if (wparam == 1 && s_dl.ready) return 1;
    if (s_dl.p.stop) return -1;
    if (err && err_n)
        snprintf(err, err_n, "%s", s_dl.result[0] ? s_dl.result : "the update failed");
    return 0;
}

int update_install_launch(char* err, size_t err_n)
{
    if (err && err_n) err[0] = 0;
    if (!s_dl.ready || s_dl.src_dir.empty() || s_dl.install_dir.empty()) {
        if (err && err_n) snprintf(err, err_n, "no staged update is ready to apply");
        return 0;
    }
    const std::wstring helper = s_dl.src_dir + L"\\Ascension-R.exe";
    std::wstring cmd = quote_win_arg(helper) + L" --apply-update " + std::to_wstring(GetCurrentProcessId()) +
                       L" " + quote_win_arg(s_dl.src_dir) + L" " + quote_win_arg(s_dl.install_dir);
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(helper.c_str(), &cmd[0], NULL, NULL, FALSE, 0, NULL, s_dl.src_dir.c_str(), &si, &pi)) {
        if (err && err_n) snprintf(err, err_n, "could not start the updater (error %lu)", (unsigned long)GetLastError());
        return 0;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 1;
}

void update_install_end(int keep_staged)
{
    if (s_dl.thread) {
        game_progress_stop(&s_dl.p);
        WaitForSingleObject(s_dl.thread, 15000);
        CloseHandle(s_dl.thread);
        s_dl.thread = NULL;
    }
    if (!(keep_staged && s_dl.ready) && !s_dl.update_root.empty() && !s_dl.install_dir.empty()) {
        s_dl.ready = 0;
        mods_remove_tree(s_dl.update_root, s_dl.install_dir);
    }
}

static bool copy_file_retry(const std::wstring& src, const std::wstring& dst, DWORD* last_err)
{
    for (int attempt = 0; attempt < 16; attempt++) {
        if (CopyFileW(src.c_str(), dst.c_str(), FALSE)) return true;
        const DWORD e = GetLastError();
        if (last_err) *last_err = e;
        if (e == ERROR_ACCESS_DENIED) {
            const DWORD attr = GetFileAttributesW(dst.c_str());
            if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_READONLY))
                SetFileAttributesW(dst.c_str(), attr & ~FILE_ATTRIBUTE_READONLY);
        }
        if (e != ERROR_SHARING_VIOLATION && e != ERROR_LOCK_VIOLATION && e != ERROR_ACCESS_DENIED) return false;
        Sleep(250);
    }
    return false;
}

/* User-owned files and folders that may live beside Ascension-R.exe (portable mode or older layouts). */
static bool is_protected_user_entry(const wchar_t* name)
{
    static const wchar_t* const k_keep[] = {
        L"portable.txt",
        L"ascension-r.ini",
        L"gowa.ini",
        L"update_check.txt",
        L"gamedata",
        L"savedata",
        L"savedata_backup",
        L"save-backups",
        L"trophies",
        L"mods",
        L"logs",
        L"shaders",
        L"dlss",
        L"anr",
        L"online",
        L"vfs",
        L"GOWA.elf",
    };
    for (size_t i = 0; i < sizeof k_keep / sizeof k_keep[0]; i++)
        if (!_wcsicmp(name, k_keep[i])) return true;
    return false;
}

static bool copy_tree_update(const std::wstring& src, const std::wstring& dst, int root, std::wstring* err_file,
                             DWORD* last_err)
{
    if (!make_dir_recursive(dst)) {
        if (err_file) *err_file = dst;
        if (last_err) *last_err = GetLastError();
        return false;
    }
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((src + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, 0);
    if (h == INVALID_HANDLE_VALUE) {
        if (err_file) *err_file = src;
        if (last_err) *last_err = GetLastError();
        return false;
    }
    bool defer_exe = false;
    bool ok = true;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        if (root && is_protected_user_entry(fd.cFileName)) continue;
        const std::wstring sp = src + L"\\" + fd.cFileName;
        const std::wstring dp = dst + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
            if (!copy_tree_update(sp, dp, 0, err_file, last_err)) { ok = false; break; }
        } else {
            if (root && !_wcsicmp(fd.cFileName, L"Ascension-R.exe")) { defer_exe = true; continue; }
            if (!copy_file_retry(sp, dp, last_err)) {
                if (err_file) *err_file = dp;
                ok = false;
                break;
            }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (ok && defer_exe) {
        const std::wstring sp = src + L"\\Ascension-R.exe";
        const std::wstring dp = dst + L"\\Ascension-R.exe";
        const std::wstring tmp = dp + L".new";
        if (!copy_file_retry(sp, tmp, last_err)) {
            if (err_file) *err_file = tmp;
            return false;
        }
        bool moved = false;
        for (int attempt = 0; attempt < 16; attempt++) {
            if (MoveFileExW(tmp.c_str(), dp.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                moved = true;
                break;
            }
            if (last_err) *last_err = GetLastError();
            Sleep(250);
        }
        if (!moved) {
            DeleteFileW(tmp.c_str());
            if (err_file) *err_file = dp;
            return false;
        }
    }
    return ok;
}

int update_apply_cli(void)
{
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv || argc != 5 || wcscmp(argv[1], L"--apply-update") != 0) {
        if (argv) LocalFree(argv);
        return 2;
    }
    const DWORD pid = (DWORD)wcstoul(argv[2], NULL, 10);
    const std::wstring src = full_path(argv[3]);
    const std::wstring dst = full_path(argv[4]);
    LocalFree(argv);

    const std::wstring update_root = dst + L"\\.update";
    if (src.empty() || dst.empty() || !path_is_inside(src, update_root) ||
        !path_exists_file(src + L"\\Ascension-R.exe")) {
        MessageBoxW(NULL, L"The staged update folder is invalid.", L"Ascension-R", MB_OK | MB_ICONERROR);
        return 2;
    }
    if (pid) {
        HANDLE hp = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if (hp) {
            WaitForSingleObject(hp, 30000);
            CloseHandle(hp);
        }
    }
    std::wstring err_file;
    DWORD last_err = 0;
    if (!copy_tree_update(src, dst, 1, &err_file, &last_err)) {
        wchar_t msg[1024];
        swprintf(msg, 1024,
                 L"Ascension-R could not finish installing the update.\n\nFile: %ls\nError: %lu\n\n"
                 L"The downloaded files are still in:\n%ls",
                 err_file.c_str(), (unsigned long)last_err, src.c_str());
        MessageBoxW(NULL, msg, L"Ascension-R", MB_OK | MB_ICONERROR);
        return 1;
    }
    const std::wstring exe = dst + L"\\Ascension-R.exe";
    std::wstring cmd = quote_win_arg(exe) + L" --clean-update " + quote_win_arg(update_root);
    STARTUPINFOW si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(exe.c_str(), &cmd[0], NULL, NULL, FALSE, 0, NULL, dst.c_str(), &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    return 0;
}

void update_clean_cli(void)
{
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return;
    std::wstring target;
    for (int i = 1; i + 1 < argc; i++) {
        if (!wcscmp(argv[i], L"--clean-update")) {
            target = full_path(argv[i + 1]);
            break;
        }
    }
    LocalFree(argv);
    if (target.empty()) return;
    const std::wstring dir = self_dir();
    if (dir.empty()) return;
    const std::wstring expected = full_path(dir + L"\\.update");
    if (expected.empty() || _wcsicmp(target.c_str(), expected.c_str()) != 0) return;
    for (int attempt = 0; attempt < 20 && path_exists_dir(target); attempt++) {
        mods_remove_tree(target, dir);
        if (path_exists_dir(target)) Sleep(250);
    }
}
