/*
 * Ascension-R -- ANR FG from Apex Compute's own releases, for the launcher's Frame generation choice (anr_get.h)
 *
 * Only when the player says so (the launcher asks first). One release, the one the port is tested with, through
 * game_download, checked against the SHA-256 kept here; the launcher unpacks it and checks Apex Compute's signature on
 * the DLL. Not the newest there is: 0.2.1 makes the same frames for twice the GPU time on an RX 6700 XT, and its zips
 * have other names, which left a launcher that looked for the newest one with nothing to take
 * (docs/notes/2027-01-02-anr-0.2.1.md). ANR comes with no licence: the project keeps nothing of it and fetches it, for a
 * player who asks, only from Apex Compute's own releases.
 */
#include "anr_get.h"
#include "game_find.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>
#include <stdio.h>
#include <string.h>

#pragma comment(lib, "wintrust.lib")
#pragma comment(lib, "crypt32.lib")

static std::string lower(std::string s)
{
    for (char& c : s) if (c >= 'A' && c <= 'F') c = (char)(c - 'A' + 'a');
    return s;
}

AnrRelease anr_release(void)
{
    AnrRelease r;
    r.tag = "FG-V.B20";
    r.name = "anr-fg-V.B20-addon.zip";
    r.url = L"https://github.com/apex-compute/ANR/releases/download/FG-V.B20/anr-fg-V.B20-addon.zip";
    r.size = 4130422;
    r.sha256 = "750885d982b0e58e815004da698999f3b85f20c84a28c33cc15ae54e555f70ae";
    return r;
}

std::string anr_fetch(const AnrRelease& r, const std::wstring& file, GameProgress* p)
{
    wchar_t err[400] = L"";
    if (!game_download(r.url.c_str(), file.c_str(), L"ANR FG", p, err, 400)) {
        DeleteFileW(file.c_str());
        char e[800];
        WideCharToMultiByte(CP_UTF8, 0, err, -1, e, sizeof e, NULL, NULL);
        return e[0] ? std::string(e) : std::string("the download failed");
    }
    char hex[65];
    if (!game_file_sha256(file.c_str(), hex) || lower(hex) != r.sha256) {
        DeleteFileW(file.c_str());
        return "the download is not the file expected (its SHA-256 differs)";
    }
    return std::string();
}

bool anr_signer(const std::wstring& path, std::wstring* who)
{
    who->clear();
    WINTRUST_FILE_INFO fi = {};
    fi.cbStruct = sizeof fi;
    fi.pcwszFilePath = path.c_str();
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    WINTRUST_DATA wd = {};
    wd.cbStruct = sizeof wd;
    wd.dwUIChoice = WTD_UI_NONE;
    wd.fdwRevocationChecks = WTD_REVOKE_NONE;
    wd.dwUnionChoice = WTD_CHOICE_FILE;
    wd.pFile = &fi;
    wd.dwStateAction = WTD_STATEACTION_VERIFY;
    wd.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | WTD_REVOCATION_CHECK_NONE;
    const LONG r = WinVerifyTrust((HWND)INVALID_HANDLE_VALUE, &action, &wd);
    if (r == ERROR_SUCCESS) {
        CRYPT_PROVIDER_DATA* pd = WTHelperProvDataFromStateData(wd.hWVTStateData);
        CRYPT_PROVIDER_SGNR* sg = pd ? WTHelperGetProvSignerFromChain(pd, 0, FALSE, 0) : NULL;
        CRYPT_PROVIDER_CERT* pc = sg ? WTHelperGetProvCertFromChain(sg, 0) : NULL;
        wchar_t name[160] = L"";
        if (pc && pc->pCert) CertGetNameStringW(pc->pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, NULL, name, 160);
        *who = name;
    }
    wd.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust((HWND)INVALID_HANDLE_VALUE, &action, &wd);
    return r == ERROR_SUCCESS && !who->empty();
}

std::string anr_version_of(const std::string& s)
{
    const auto digit = [&](size_t i) { return i < s.size() && s[i] >= '0' && s[i] <= '9'; };
    size_t at = s.find("V."), end;
    if (at != std::string::npos) {
        end = at + 2;
        while (digit(end) || (end < s.size() && ((s[end] >= 'A' && s[end] <= 'Z') || s[end] == '.'))) end++;
    } else {
        /* 0.2.0 and later: three numbers. */
        for (at = 0; at < s.size() && !digit(at); at++) {}
        for (end = at; digit(end) || (end < s.size() && s[end] == '.'); end++) {}
        if (s.substr(at, end - at).find('.') == std::string::npos) return std::string();
    }
    while (end > at && s[end - 1] == '.') end--;
    return end > at + 1 ? s.substr(at, end - at) : std::string();
}
