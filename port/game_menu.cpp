/*
 * Ascension-R -- the menu over the running game (system.game_menu, on by default)
 *
 * F1, or the pad's buttons of system.menu_buttons (menu_buttons.h), opens it: the settings of the launcher that can change while the game runs,
 * on four tabs. A change takes effect at once and is kept in the settings file, so the launcher shows it the next time.
 * What the renderer or the title takes only at its start (the internal resolution, frame generation, Unlock FPS, mods)
 * is not here, nor is a setting this session cannot change (rsx_d3d12_backend_live).
 *
 * In play the world stands still meanwhile (photo_camera.cpp, gowa_photo_step), but not with other players. The pad
 * comes through cellPad's filter, on the title's thread, and the keys from the window's, so the keyboard works while
 * a level loads too, when the title does not read the pad. The panel is drawn here with GDI, on a thread of its own,
 * and handed to the renderer as a picture; so is who is online, while the game looks for a match, and the chat. Names,
 * values and descriptions are the launcher's (gowa_option).
 */
#include "../ps3recomp/libs/input/cellPad.h"
#include "../ps3recomp/libs/video/rsx_d3d12_backend.h"
#include "ps3emu/ps3_settings.h"
#include "camera.h"
#include "chat_box.h"
#include "chat_words.h"
#include "game_menu.h"
#include "menu_buttons.h"
#include "i18n.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <imm.h>

extern "C" const wchar_t* rsx_ui_font_w(void);   /* rsx_dxc.h */

extern "C" int gowa_title_patch_on(const char* id);
extern "C" int gowa_online_mode(void);                       /* multiplayer.cpp: 3, Auto */
extern "C" void gowa_online_players(char* out, size_t n);
extern "C" int gowa_online_chat_new(void);                   /* chat.txt was written since the last call */
extern "C" size_t gowa_online_chat(char* out, size_t n);
extern "C" int gowa_online_chat_send(const char* text, int match, const char* who);

enum { B_UP = 0x10, B_RIGHT = 0x20, B_DOWN = 0x40, B_LEFT = 0x80, B_L1 = 0x0400, B_R1 = 0x0800,
       B_CIRCLE = 0x2000, B_CROSS = 0x4000 };
enum { A_NONE, A_UP, A_DOWN, A_LEFT, A_RIGHT, A_NEXT, A_BACK, A_TAB_LEFT, A_TAB_RIGHT, A_TOGGLE };
enum { M_CHEATS, M_GRAPHICS, M_DISPLAY, M_CONTROLS, M_CHAT, M_N };

static const char* const k_tabs[M_N] = { "Cheats", "Graphics", "Display", "Controls", "Chat" };

struct Item {
    int tab;
    const char *section, *key;
    int most;   /* the first so many values only: the rest need a start; 0 all */
};
static const Item k_items[] = {
    { M_CHEATS, "cheats", "damage_taken" },     { M_CHEATS, "cheats", "damage_dealt" },
    { M_CHEATS, "cheats", "infinite_magic" },   { M_CHEATS, "cheats", "infinite_rage" },
    { M_CHEATS, "cheats", "infinite_jumps" },   { M_CHEATS, "cheats", "auto_qte" },
    { M_CHEATS, "cheats", "orbs_gain" },        { M_CHEATS, "cheats", "max_orbs" },
    { M_CHEATS, "cheats", "beyond_titan" },
    { M_GRAPHICS, "graphics", "fov" },          { M_GRAPHICS, "graphics", "photo_camera" },
    { M_GRAPHICS, "graphics", "camera_shake" }, { M_GRAPHICS, "graphics", "cloth" },
    { M_GRAPHICS, "graphics", "scaling", 3 },   { M_GRAPHICS, "graphics", "sharpening" },
    { M_GRAPHICS, "graphics", "cas" },          { M_GRAPHICS, "graphics", "antialiasing" },
    { M_GRAPHICS, "graphics", "anisotropy" },   { M_GRAPHICS, "graphics", "brightness" },
    { M_GRAPHICS, "graphics", "vibrance" },     { M_GRAPHICS, "graphics", "contrast" },
    { M_GRAPHICS, "graphics", "vignette" },     { M_GRAPHICS, "graphics", "deband" },
    { M_DISPLAY, "display", "show_fps" },       { M_DISPLAY, "display", "frame_cap", 3 },
    { M_DISPLAY, "display", "hud_health" },     { M_DISPLAY, "display", "hud_rage" },
    { M_DISPLAY, "display", "hud_combo" },
    { M_DISPLAY, "display", "vsync" },          { M_DISPLAY, "display", "shader_hint" },
    { M_DISPLAY, "trophies", "notices" },       { M_DISPLAY, "system", "mute_background" },
    { M_DISPLAY, "online", "chat_game" },       { M_DISPLAY, "online", "chat_size" },
    { M_DISPLAY, "online", "chat_stay" },
    { M_CONTROLS, "input", "vibration" },       { M_CONTROLS, "input", "deadzone" },
};
enum { N_ITEMS = sizeof k_items / sizeof k_items[0] };

static int s_enabled, s_buttons, s_chat;    /* s_chat: on Auto, with online.chat on */
static HANDLE s_wake;                /* the panel is to be drawn again */
static CRITICAL_SECTION s_lock;      /* over what follows, to s_say */
static int s_tab, s_row[M_N];
static int s_tab_before;             /* the tab before the multiplayer brought up the chat's */
static ULONGLONG s_dirty;            /* a change not yet in the file: since when */
static ChatBox s_box;                /* what is being written */
struct Say { std::string text; int match; std::string who; };       /* who: for that player alone */
static std::vector<Say> s_say;       /* to go to the node, by the painter: its file is not the game's threads' to wait for */
static volatile LONG s_mp;           /* our game is in its multiplayer: the menu there, a search, a match */
static volatile LONG s_typing;       /* the box is up */
static volatile LONG s_typing_at;    /* since when (GetTickCount) */
static volatile LONG s_typing_menu;  /* the menu opened it: the key for that may still be down */
static std::string s_to;             /* whom what is written goes to alone, by key; "": everyone, or our match */
static std::vector<ChatPlayer> s_people;        /* who can be written to alone */
static volatile LONG s_to_match;     /* what is written goes to our match alone, as the box says */
static volatile LONG s_back;         /* how many of the newest messages are scrolled past, in the box or the menu's tab */
static volatile LONG s_open;
static volatile LONG s_key_at;       /* when the window last had a key of the menu's (GetTickCount) */

extern "C" int gowa_menu_open(void) { return s_open; }

/* As the game says it (online.cpp). The node hears of the game only once that looks for a match. */
static volatile LONG s_lobby;
extern "C" void gowa_menu_multiplayer(int on) { InterlockedExchange(&s_lobby, on); }

/* The chat is here: in the multiplayer, with online.chat_game on. */
static int chat_here(void) { return s_mp && ps3_settings_bool("online", "chat_game", NULL, 1); }

/* This session can change it as it runs. */
static int available(const Item& it)
{
    if (!strcmp(it.section, "online")) return s_chat;
    if (!strcmp(it.section, "display") && !strcmp(it.key, "frame_cap"))
        return !gowa_title_patch_on("unlock_fps") && !rsx_d3d12_backend_generating();
    if (!strcmp(it.key, "fov") || !strcmp(it.key, "photo_camera") || !strcmp(it.key, "camera_shake") ||
        !strcmp(it.key, "cloth")) return 1;
    if (!strncmp(it.key, "hud_", 4)) return 1;
    if (!strcmp(it.section, "graphics") || !strcmp(it.section, "display")) return rsx_d3d12_backend_live(it.section, it.key);
    return 1;
}

static int locked(const Item& it) { return it.tab == M_CHEATS && gowa_cheats_locked(); }

static int rows(int tab, int out[N_ITEMS])
{
    if (tab == M_CHAT) return 1 + N_CHAT_WORDS;     /* a message of one's own, and the quick ones */
    int n = 0;
    for (int i = 0; i < N_ITEMS; i++)
        if (k_items[i].tab == tab && available(k_items[i])) out[n++] = i;
    return n;
}

/* Which of the option's values it has now, -1 for one that is not among them. */
static int value_of(const Item& it, const gowa_option_info& o)
{
    if (!o.names) return ps3_settings_bool(it.section, it.key, NULL, !strcmp(o.def, "on"));
    const char* v = ps3_settings_str(it.section, it.key, NULL, o.def);
    for (int i = 0; i < o.n; i++)
        if (ps3_settings_ieq(o.values[i], v)) return i;
    double d;
    char c;
    if (sscanf(v, "%lf%c", &d, &c) == 1)   /* 0.240 for 0.24 */
        for (int i = 0; i < o.n; i++) {
            double k;
            if (sscanf(o.values[i], "%lf%c", &k, &c) == 1 && fabs(k - d) < 1e-6) return i;
        }
    return -1;
}

static void apply(const Item& it)
{
    if (!strcmp(it.section, "cheats")) gowa_cheats_apply();
    else if (!strcmp(it.section, "input")) ps3_pad_settings_changed();
    else if (!strcmp(it.key, "fov")) gowa_fov_changed();
    else if (!strcmp(it.key, "photo_camera")) gowa_photo_changed();
    else if (!strcmp(it.key, "camera_shake")) gowa_shake_changed();
    else if (!strcmp(it.key, "cloth")) gowa_cloth_changed();
    else if (!strncmp(it.key, "hud_", 4)) gowa_hud_changed();
    else if (!strcmp(it.key, "frame_cap")) gowa_frame_cap_changed();
    else if (strcmp(it.section, "trophies") && strcmp(it.section, "online")) rsx_d3d12_backend_settings_changed();
}

static void change(const Item& it, int by, int round)
{
    gowa_option_info o;
    if (locked(it) || !gowa_option(it.section, it.key, &o)) return;
    const int n = it.most ? it.most : o.n;
    const int was = value_of(it, o);
    int i = was < 0 || was >= n ? 0 : was + by;
    if (i < 0) i = round ? n - 1 : 0;
    if (i >= n) i = round ? 0 : n - 1;
    if (i == was) return;
    ps3_settings_change(it.section, it.key, o.values[i]);
    apply(it);
    s_dirty = GetTickCount64();
}

static void typing(int on, int from_menu)
{
    EnterCriticalSection(&s_lock);
    if (s_box.text.empty()) s_to.clear();       /* what is half written stays for whom it was */
    LeaveCriticalSection(&s_lock);
    InterlockedExchange(&s_typing_at, (LONG)GetTickCount());
    InterlockedExchange(&s_typing_menu, from_menu);
    InterlockedExchange(&s_typing, on);
    InterlockedExchange(&s_back, 0);
    ps3_pad_hold_keyboard(on);                  /* its keys are letters: a controller plays on */
}

/* by messages further back, or towards the newest again. The painter knows where the oldest is. */
static void chat_scroll(int by)
{
    const LONG to = s_back + by;
    InterlockedExchange(&s_back, to < 0 ? 0 : to);
}

/* A row of the chat's tab: write, or say that. Back to the game either way. */
static void chat_row(int row)
{
    if (!row) typing(1, 1);
    else s_say.push_back({ k_chat_words[row - 1], (int)s_to_match, "" });
    InterlockedExchange(&s_open, 0);
}

static void act(int a)
{
    EnterCriticalSection(&s_lock);
    if (s_tab == M_CHAT && !chat_here()) s_tab = s_tab_before;
    if (a == A_TOGGLE || (a == A_BACK && s_open)) {
        if (s_open || !gowa_photo_on()) {
            if (!s_open && s_typing) typing(0, 0);      /* the menu instead; what was written stays */
            InterlockedExchange(&s_back, 0);
            InterlockedExchange(&s_open, !s_open);
        }
    } else if (s_open) {
        int r[N_ITEMS];
        const int n = rows(s_tab, r);
        int& row = s_row[s_tab];
        if (row >= n) row = n ? n - 1 : 0;
        switch (a) {
        case A_UP: row = row ? row - 1 : n ? n - 1 : 0; break;
        case A_DOWN: row = row + 1 < n ? row + 1 : 0; break;
        case A_LEFT: case A_RIGHT:
            if (s_tab == M_CHAT) chat_scroll(a == A_LEFT ? 1 : -1);
            else if (n) change(k_items[r[row]], a == A_LEFT ? -1 : 1, 0);
            break;
        case A_NEXT:
            if (s_tab == M_CHAT) chat_row(row);
            else if (n) change(k_items[r[row]], 1, 1);
            break;
        case A_TAB_LEFT: s_tab = (s_tab + M_N - 1) % M_N; break;
        case A_TAB_RIGHT: s_tab = (s_tab + 1) % M_N; break;
        }
        if (s_tab == M_CHAT && !chat_here()) s_tab = a == A_TAB_LEFT ? M_CHAT - 1 : 0;
    }
    LeaveCriticalSection(&s_lock);
    SetEvent(s_wake);
}

/* ---------------------------------------------------------------------------
 * The pad and the keys
 * -----------------------------------------------------------------------*/
/* Every report of the pad, on the title's thread. Not 0: the title gets a pad at rest. */
static int menu_pad(const u16* button)
{
    static MenuButtons buttons;
    static ULONGLONG next;
    static int held, until_released;
    static unsigned last;
    const unsigned b = (button[CELL_PAD_BTN_OFFSET_DIGITAL1] & 0xFFu) | ((button[CELL_PAD_BTN_OFFSET_DIGITAL2] & 0xFFu) << 8);
    const ULONGLONG now = GetTickCount64();
    const int x = (int)(button[CELL_PAD_BTN_OFFSET_ANALOG_LEFT_X] & 0xFFu) - 128;
    const int y = (int)(button[CELL_PAD_BTN_OFFSET_ANALOG_LEFT_Y] & 0xFFu) - 128;
    if (s_enabled && menu_buttons(&buttons, s_buttons, b, x, y, now)) act(A_TOGGLE);
    if (!s_open) {   /* back in the game: what is still held was for the menu */
        last = b;
        held = A_NONE;
        if (until_released && b) return 1;
        until_released = 0;
        return 0;
    }
    if (!until_released) {   /* and what was held as it opened was for the game */
        until_released = 1;
        last = b;
    }
    const unsigned pressed = b & ~last;
    last = b;
    /* A key of the keyboard may be a button of the pad's as well: once is enough. */
    if (GetTickCount() - (DWORD)s_key_at < 700) { held = A_NONE; return 1; }

    const int circle = ps3_settings_ieq(ps3_settings_str("input", "enter_button", NULL, "cross"), "circle");
    if (pressed & (circle ? B_CROSS : B_CIRCLE)) { act(A_BACK); return 1; }
    if (pressed & (circle ? B_CIRCLE : B_CROSS)) act(A_NEXT);
    if (pressed & B_L1) act(A_TAB_LEFT);
    if (pressed & B_R1) act(A_TAB_RIGHT);

    const int sx = x > 70 ? 1 : x < -70 ? -1 : 0, sy = y > 70 ? 1 : y < -70 ? -1 : 0;
    const int way = b & B_UP ? A_UP : b & B_DOWN ? A_DOWN : b & B_LEFT ? A_LEFT : b & B_RIGHT ? A_RIGHT
                  : sy && abs(y) >= abs(x) ? (sy < 0 ? A_UP : A_DOWN) : sx ? (sx < 0 ? A_LEFT : A_RIGHT) : A_NONE;
    if (way != held) {
        held = way;
        next = now + 400;
        if (way) act(way);
    } else if (way && now >= next) {
        next = now + 110;
        act(way);
    }
    return 1;
}

static int pad_filter(const u16* button)
{
    if (!gowa_photo_on() && menu_pad(button)) return 1;
    return gowa_photo_pad(button);
}

/* The input method's own window (Chinese, Japanese, Korean) to where the box is. On the window's thread. */
static void chat_ime(void)
{
    const HWND w = GetFocus();
    RECT r;
    HIMC c = w && GetClientRect(w, &r) ? ImmGetContext(w) : NULL;
    if (!c) return;
    COMPOSITIONFORM f;
    memset(&f, 0, sizeof f);
    f.dwStyle = CFS_POINT;
    f.ptCurrentPos.x = r.bottom / 16;
    f.ptCurrentPos.y = r.bottom * 59 / 100;
    ImmSetCompositionWindow(c, &f);
    ImmReleaseContext(w, c);
}

/* A key while a message is written, or the one that begins it. Not 0: it was the chat's. */
static int chat_key(int vk)
{
    if (!s_typing) {
        if (vk != VK_F2 || s_open || gowa_photo_on() || !chat_here()) return 0;
        typing(1, 0);
        SetEvent(s_wake);
        return 1;
    }
    int took = 1;
    EnterCriticalSection(&s_lock);
    switch (vk) {
    case VK_F9: case VK_F11: case VK_F12: took = 0; break;
    case VK_F1: took = 0; break;                        /* the menu instead */
    case VK_F2: typing(0, 0); break;                    /* back to playing; what was written stays */
    case VK_ESCAPE: s_box.clear(); typing(0, 0); break;
    case VK_RETURN: {
        if (s_box.text.empty() && s_typing_menu && GetTickCount() - (DWORD)s_typing_at < 700) break;    /* still down */
        char b[4 * ChatBox::MOST];
        const int n = WideCharToMultiByte(CP_UTF8, 0, s_box.text.c_str(), (int)s_box.text.size(), b, sizeof b, NULL, NULL);
        if (n > 0) s_say.push_back({ std::string(b, (size_t)n), (int)s_to_match, s_to });
        s_box.clear();
        typing(0, 0);
        break;
    }
    case VK_TAB: s_to = chat_next(s_people, s_to); break;
    case VK_UP: chat_scroll(1); break;
    case VK_DOWN: chat_scroll(-1); break;
    case VK_PRIOR: chat_scroll(5); break;
    case VK_NEXT: chat_scroll(-5); break;
    case VK_LEFT: s_box.left(); break;
    case VK_RIGHT: s_box.right(); break;
    case VK_HOME: s_box.home(); break;
    case VK_END: s_box.end(); break;
    case VK_DELETE: s_box.erase(); break;
    case VK_PROCESSKEY: chat_ime(); break;
    }
    LeaveCriticalSection(&s_lock);
    SetEvent(s_wake);
    return took;
}

/* A letter typed in the window, on its thread. */
static void chat_char(unsigned c)
{
    if (!s_typing || (s_typing_menu && GetTickCount() - (DWORD)s_typing_at < 300)) return;
    EnterCriticalSection(&s_lock);
    if (c == 8) s_box.back();
    else if (c == 0x7F) s_box.back_word();              /* Ctrl+Backspace */
    else if (c == 0x16) {                               /* Ctrl+V */
        if (OpenClipboard(NULL)) {
            HANDLE h = GetClipboardData(CF_UNICODETEXT);
            if (const wchar_t* s = h ? (const wchar_t*)GlobalLock(h) : NULL) {
                s_box.paste(std::wstring(s, wcsnlen(s, ChatBox::MOST)).c_str());
                GlobalUnlock(h);
            }
            CloseClipboard();
        }
    } else s_box.put((wchar_t)c);
    LeaveCriticalSection(&s_lock);
    SetEvent(s_wake);
}

/* A key pressed in the window, on its thread. Not 0: it was the menu's, or the chat's. */
static int menu_key(int vk)
{
    if (s_chat && chat_key(vk)) return 1;
    if (!s_enabled) return 0;
    int a = A_NONE;
    if (vk == VK_F1) a = A_TOGGLE;
    else if (s_open)
        switch (vk) {
        case VK_UP: a = A_UP; break;
        case VK_DOWN: a = A_DOWN; break;
        case VK_LEFT: a = A_LEFT; break;
        case VK_RIGHT: a = A_RIGHT; break;
        case VK_RETURN: a = A_NEXT; break;
        case VK_ESCAPE: a = A_BACK; break;
        case VK_PRIOR: a = A_TAB_LEFT; break;
        case VK_NEXT: a = A_TAB_RIGHT; break;
        }
    if (!a) return 0;
    InterlockedExchange(&s_key_at, (LONG)GetTickCount());
    act(a);
    return 1;
}

/* ---------------------------------------------------------------------------
 * The panel
 * -----------------------------------------------------------------------*/
enum : uint32_t { C_BG = 0x120A1C, C_ROW = 0x2C1C42, C_LINE = 0x3B2556, C_TEXT = 0xF4EAD6, C_MUTED = 0xBBA9C8,
                  C_DIM = 0x7C6A8C, C_GOLD = 0xFFCC6A, C_CYAN = 0x7FDCEB, C_WARN = 0xFFA766,
                  C_ONE = 0xE3A6FF };      /* between two players */

struct Canvas {
    HDC dc = NULL;
    HBITMAP bmp = NULL;
    uint32_t* px = NULL;   /* 0x00RRGGBB */
    int w = 0, h = 0;
    std::vector<uint32_t> out;
};

/* Drawn at twice its size and brought down by the average of four: GDI fits small letters to whole pixels, which spaces
 * them unevenly. */
enum { FINE = 2 };
static float s_u;          /* the drawing's pixels to a unit: the window's height is 720 */
static int U(float v) { return (int)lroundf(v * s_u); }

static std::wstring wide(const char* s)
{
    wchar_t b[1024];
    const int n = MultiByteToWideChar(CP_UTF8, 0, s ? s : "", -1, b, 1024);
    return n > 0 ? std::wstring(b, (size_t)n - 1) : std::wstring();
}

/* How much of the pixel (x, y) a box with round corners covers. */
static float cover(int x, int y, const RECT& r, float rad)
{
    const float px = (float)x + 0.5f, py = (float)y + 0.5f;
    const float dx = fmaxf(fmaxf((float)r.left + rad - px, px - ((float)r.right - rad)), 0.0f);
    const float dy = fmaxf(fmaxf((float)r.top + rad - py, py - ((float)r.bottom - rad)), 0.0f);
    const float c = rad + 0.5f - sqrtf(dx * dx + dy * dy);
    return c < 0.0f ? 0.0f : c > 1.0f ? 1.0f : c;
}

static void box(Canvas& c, RECT r, uint32_t rgb, float rad)
{
    GdiFlush();
    for (int y = r.top < 0 ? 0 : r.top; y < r.bottom && y < c.h; y++)
        for (int x = r.left < 0 ? 0 : r.left; x < r.right && x < c.w; x++) {
            const float a = cover(x, y, r, rad);
            uint32_t& p = c.px[(size_t)y * c.w + x];
            uint32_t v = 0;
            for (int s = 0; s < 24; s += 8)
                v |= (uint32_t)lroundf((float)((p >> s) & 255) * (1.0f - a) + (float)((rgb >> s) & 255) * a) << s;
            p = v;
        }
}

static HFONT font(float size, int weight)
{
    return CreateFontW(-U(size), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, rsx_ui_font_w());
}

static int text_w(Canvas& c, HFONT f, const std::wstring& s)
{
    SelectObject(c.dc, f);
    SIZE z = { 0, 0 };
    GetTextExtentPoint32W(c.dc, s.c_str(), (int)s.size(), &z);
    return z.cx;
}

static void text(Canvas& c, HFONT f, const std::wstring& s, RECT r, uint32_t rgb, UINT how)
{
    SelectObject(c.dc, f);
    SetBkMode(c.dc, TRANSPARENT);
    SetTextColor(c.dc, RGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255));
    DrawTextW(c.dc, s.c_str(), (int)s.size(), &r, how | DT_NOPREFIX);
}

/* The drawing's size: the renderer's units first (scale). 0: no memory for it. */
static int canvas(Canvas& c, int w, int h)
{
    if (w != c.w || h != c.h) {
        if (c.bmp) { DeleteDC(c.dc); DeleteObject(c.bmp); }
        BITMAPINFO bi;
        memset(&bi, 0, sizeof bi);
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        c.dc = CreateCompatibleDC(NULL);
        c.bmp = CreateDIBSection(c.dc, &bi, DIB_RGB_COLORS, (void**)&c.px, NULL, 0);
        if (!c.bmp) { DeleteDC(c.dc); c.w = c.h = 0; return 0; }
        SelectObject(c.dc, c.bmp);
        c.w = w;
        c.h = h;
        c.out.resize((size_t)(w / FINE) * (h / FINE));
    }
    return 1;
}

/* most: the menu stops growing there; what lies over the game goes on to 4K, where it was small (issue #122). */
static int scale(float most = 1.8f)
{
    const u32 vh = rsx_d3d12_backend_view_height();
    if (!vh) return 0;
    s_u = (float)vh / 720.0f;
    if (s_u < 0.75f) s_u = 0.75f;
    if (s_u > most) s_u = most;
    s_u *= FINE;
    return (int)vh;
}

/* To the renderer: the n boxes at at, with round corners, and what is outside of them left clear. solid: how much of the
 * ground hides the picture, what is written on it always does. */
static void hand_over(Canvas& c, const RECT* at, int n, float solid)
{
    GdiFlush();
    const int w = c.w, ow = c.w / FINE, oh = c.h / FINE;
    for (int y = 0; y < oh; y++)
        for (int q = 0; q < ow; q++) {
            float in = 0.0f;
            for (int i = 0; i < n; i++) {
                const RECT r = { at[i].left / FINE, at[i].top / FINE, at[i].right / FINE, at[i].bottom / FINE };
                if (y >= r.top && y < r.bottom && q < r.right) in = fmaxf(in, cover(q, y, r, 12.0f * s_u / FINE));
            }
            if (in <= 0.0f) { c.out[(size_t)y * ow + q] = 0; continue; }
            uint32_t sum[3] = { 0, 0, 0 };
            for (int k = 0; k < FINE * FINE; k++) {
                const uint32_t p = c.px[(size_t)(y * FINE + k / FINE) * w + q * FINE + k % FINE];
                for (int s = 0; s < 3; s++) sum[s] += (p >> (16 - 8 * s)) & 255;
            }
            float ink = 0.0f;       /* how far from the ground's colour: the text and its edges */
            for (int s = 0; s < 3; s++) {
                const float d = ((float)sum[s] / (FINE * FINE) - (float)((C_BG >> (16 - 8 * s)) & 255)) / 150.0f;
                if (d > ink) ink = d < 1.0f ? d : 1.0f;
            }
            const float a = in * (solid + (0.94f - solid) * ink), k = a / (FINE * FINE);
            c.out[(size_t)y * ow + q] = (uint32_t)(a * 255.0f + 0.5f) << 24 | (uint32_t)((float)sum[2] * k) << 16 |
                                        (uint32_t)((float)sum[1] * k) << 8 | (uint32_t)((float)sum[0] * k);
        }
    rsx_d3d12_backend_panel(c.out.data(), (u32)ow, (u32)oh);
}

/* The chat as the painter last read it. */
struct Line {
    ChatLine is;
    std::wstring name, text;    /* as shown */
    ULONGLONG at;               /* when it came in; 0: before we looked */
};
static std::vector<Line> s_lines;
static int s_readers, s_in_match = -1;

static size_t text_fit(Canvas& c, const wchar_t* p, size_t n, int w)
{
    int k = 0;
    SIZE z;
    return w > 0 && GetTextExtentExPointW(c.dc, p, (int)n, w, &k, NULL, &z) ? (size_t)k : 0;
}

/* Who gets what is written now. */
static std::wstring chat_to(const std::string* one = NULL)      /* one: that player's name, "" when gone */
{
    wchar_t b[160];
    if (one) swprintf(b, 160, wide(T(one->empty() ? "This player is not online" : "Only %ls can read it")).c_str(), wide(one->c_str()).c_str());
    else if (s_in_match >= 0) swprintf(b, 160, wide(T("Only for your match: %d can read it")).c_str(), s_in_match);
    else swprintf(b, 160, wide(T("For everyone online: %d can read it")).c_str(), s_readers);
    return b;
}

/* A message: "name: " and the text in rows, the first beside the name. */
struct Rows {
    const Line* l;
    std::vector<std::wstring> row;
    int beside;
};
static Rows chat_lay(Canvas& c, HFONT fb, HFONT fr, const Line& l, int width, size_t most)
{
    Rows r = { &l, {}, text_w(c, fb, l.name + L": ") };
    SelectObject(c.dc, fr);
    const std::vector<size_t> at = chat_rows(l.text, r.beside, width, [&](const wchar_t* p, size_t n, int w) { return text_fit(c, p, n, w); });
    for (size_t i = 0; i < at.size() && i < most; i++)
        r.row.push_back(l.text.substr(at[i], (i + 1 < at.size() && i + 1 < most ? at[i + 1] : l.text.size()) - at[i]));
    return r;
}

/* In a match only what is said there shows, and outside of one all of it, what was said in the last match too (issue
 * #122: a thank-you went away with the match). A private one shows in both. */
static bool belongs(const Line& l) { return l.is.priv || l.is.match || s_in_match < 0; }

/* The lines that belong here into most rows, the newest of them (past the skip ones scrolled by, which it brings back
 * into range) at the bottom; y is where the last one ends. Those whose time is over (until) are left out. The height
 * taken, 0 when there is none; widest: how far to the right; older: there are more above. */
static int chat_lines(Canvas& c, HFONT fb, HFONT fr, int x, int right, int y, int pitch, int most, ULONGLONG (*until)(const Line&),
                      ULONGLONG now, int draw, LONG* skip = NULL, int* widest = NULL, bool* older = NULL)
{
    std::vector<Rows> all;
    std::vector<int> n;
    int sum = 0;
    for (size_t i = s_lines.size(); i-- > 0 && ((skip && *skip) || sum <= most);) {
        const Line& l = s_lines[i];
        if (!belongs(l) || (until && until(l) <= now)) continue;
        all.push_back(chat_lay(c, fb, fr, l, right - x, 99));
        n.push_back((int)all.back().row.size());
        sum += n.back();
    }
    const ChatView v = chat_view(n, most, skip ? (size_t)*skip : 0);
    if (skip) *skip = (LONG)v.first;
    if (older) *older = v.end < n.size();
    int used = 0;
    for (size_t i = v.first; i < v.end; i++) {
        const Line& l = *all[i].l;
        const Rows r = n[i] > most ? chat_lay(c, fb, fr, l, right - x, (size_t)most) : all[i];
        const int rows = (int)r.row.size();
        used += rows;
        for (int k = 0; widest && k < rows; k++) {
            const int e = x + (k ? 0 : r.beside) + text_w(c, fr, r.row[k]);
            if (e > *widest) *widest = e;
        }
        if (!draw) continue;
        const uint32_t tone = (l.is.mine && !l.is.got) || (l.is.match && s_in_match < 0) ? C_MUTED : C_TEXT;
        for (int k = 0; k < rows; k++) {
            const int t = y - (used - k) * pitch, x0 = k ? x : x + r.beside;
            if (!k) text(c, fb, l.name + L":", { x, t, right, t + pitch }, l.is.priv ? C_ONE : l.is.mine ? C_GOLD : l.is.other ? C_WARN : C_CYAN, DT_SINGLELINE | DT_VCENTER);
            text(c, fr, r.row[k], { x0, t, right, t + pitch }, tone, DT_SINGLELINE | DT_VCENTER | (k + 1 == rows ? DT_END_ELLIPSIS : 0));
        }
    }
    return used * pitch;
}

/* What the window's keys and the pad asked for, and what is there to scroll by. They may have moved on meanwhile. */
static void scrolled(LONG was, LONG is) { if (is != was) InterlockedCompareExchange(&s_back, is, was); }

/* Beside the first and the last row, in the margin: there is more that way. */
static void chat_more(Canvas& c, HFONT f, int x, int right, int top, int end, int pitch, bool older, bool newer)
{
    const UINT how = DT_SINGLELINE | DT_VCENTER | DT_CENTER;
    if (older) text(c, f, L"\u25B4", { x, top, right, top + pitch }, C_GOLD, how);
    if (newer) text(c, f, L"\u25BE", { x, end - pitch, right, end }, C_GOLD, how);
}

/* The menu's tab: what can be said at a press, and under it what was said last. */
static void paint_chat_tab(Canvas& c, HFONT fr, HFONT fb, HFONT fs, HFONT fm, int m, int w)
{
    for (int i = 0; i <= N_CHAT_WORDS; i++) {
        const int y0 = U(94 + 28.0f * (float)i), y1 = y0 + U(26), chosen = i == s_row[M_CHAT];
        if (chosen) box(c, { m - U(10), y0, w - m + U(10), y1 }, C_ROW, 6.0f * s_u);
        text(c, i ? fr : fb, wide(T(i ? k_chat_words[i - 1] : "Write a message")), { m, y0, w - m, y1 }, chosen ? C_GOLD : C_TEXT,
             DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        if (!i) text(c, fb, L"F2", { m, y0, w - m, y1 }, C_DIM, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
    }
    box(c, { m, U(356), w - m, U(357) }, C_LINE, 0);
    text(c, fs, chat_to(), { m, U(362), w - m - U(40), U(384) }, (s_in_match >= 0 ? s_in_match : s_readers) ? C_MUTED : C_WARN,
         DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    const LONG was = s_back;
    LONG skip = was;
    bool older = false;
    const int lines = chat_lines(c, fb, fr, m, w - m, U(572), U(20), 9, NULL, 0, 1, &skip, NULL, &older);
    scrolled(was, skip);
    if (older || skip) {        /* Left and Right go through them */
        text(c, fm, L"\u2039", { w - m - U(30), U(362), w - m - U(16), U(384) }, older ? C_GOLD : C_DIM, DT_SINGLELINE | DT_VCENTER);
        text(c, fm, L"\u203A", { w - m - U(14), U(362), w - m, U(384) }, skip ? C_GOLD : C_DIM, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
    }
    if (!lines)
        text(c, fs, wide(T("Nothing was written yet. Say hello!")), { m, U(388), w - m, U(410) }, C_DIM, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
}

static void paint(Canvas& c)
{
    if (!scale()) return;
    const int w = U(500) & ~(FINE - 1), h = U(612) & ~(FINE - 1);
    if (!canvas(c, w, h)) return;
    for (int i = 0; i < w * h; i++) c.px[i] = C_BG;

    HFONT ft = font(19, FW_SEMIBOLD), fr = font(15, FW_NORMAL), fb = font(15, FW_SEMIBOLD), fs = font(12.5f, FW_NORMAL);
    const HGDIOBJ was = SelectObject(c.dc, fr);
    const int m = U(24);
    const UINT one = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS;

    EnterCriticalSection(&s_lock);
    text(c, ft, L"Ascension-R", { m, U(14), w - m, U(44) }, C_GOLD, one);
    text(c, fs, L"L1  R1    PgUp  PgDn", { m, U(14), w - m, U(44) }, C_DIM, one | DT_RIGHT);

    if (s_tab == M_CHAT && !chat_here()) s_tab = s_tab_before;
    int x = m;
    for (int t = 0; t < (chat_here() ? M_N : M_CHAT); t++) {
        const std::wstring s = wide(T(k_tabs[t]));
        const int tw = text_w(c, fb, s);
        text(c, fb, s, { x, U(50), x + tw + 4, U(76) }, t == s_tab ? C_TEXT : C_DIM, DT_SINGLELINE | DT_VCENTER);
        if (t == s_tab) box(c, { x, U(78), x + tw, U(81) }, C_GOLD, s_u);
        x += tw + U(26);
    }
    box(c, { m, U(84), w - m, U(85) }, C_LINE, 0);

    int r[N_ITEMS];
    const int n = s_tab == M_CHAT ? 0 : rows(s_tab, r);
    if (s_tab == M_CHAT) paint_chat_tab(c, fr, fb, fs, ft, m, w);
    else if (s_row[s_tab] >= n) s_row[s_tab] = n ? n - 1 : 0;
    const Item* on = NULL;
    const float pitch = n > 10 ? 362.0f / (float)n : 36.0f;   /* down to the line above the option's text */
    for (int i = 0; i < n; i++) {
        const Item& it = k_items[r[i]];
        gowa_option_info o;
        if (!gowa_option(it.section, it.key, &o)) continue;
        const int chosen = i == s_row[s_tab], off = locked(it);
        const int y0 = U(94 + pitch * (float)i), y1 = y0 + U(pitch - 2.0f);
        if (chosen) {
            on = &it;
            box(c, { m - U(10), y0, w - m + U(10), y1 }, C_ROW, 6.0f * s_u);
        }
        const int v = value_of(it, o);
        const std::wstring vs = wide(v < 0 ? ps3_settings_str(it.section, it.key, NULL, o.def)
                                           : o.names ? T(o.names[v]) : v ? T("On") : T("Off"));
        const int last = (it.most ? it.most : o.n) - 1;
        const int arrow = U(16), vw = text_w(c, fb, vs);
        int right = w - m;
        if (chosen && !off) {
            text(c, fb, L"\u203A", { right - arrow, y0, right, y1 }, v < last ? C_GOLD : C_DIM, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
            text(c, fb, L"\u2039", { right - 2 * arrow - vw, y0, right - arrow - vw, y1 }, v > 0 ? C_GOLD : C_DIM, DT_SINGLELINE | DT_VCENTER);
        }
        right -= arrow;
        text(c, fb, vs, { right - vw - 2, y0, right, y1 }, off ? C_DIM : chosen ? C_GOLD : C_TEXT, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
        text(c, fr, wide(T(o.label)), { m, y0, right - vw - arrow, y1 }, off ? C_DIM : C_TEXT, one);
    }

    if (s_tab != M_CHAT) box(c, { m, U(460), w - m, U(461) }, C_LINE, 0);
    gowa_option_info o;
    if (on && gowa_option(on->section, on->key, &o)) {
        const char* d = locked(*on) ? T("Cheats are off since the game went online for multiplayer. They come back at the next start.")
                                    : o.desc ? T(o.desc) : "";
        text(c, fs, wide(d), { m, U(468), w - m, U(574) }, C_MUTED, DT_WORDBREAK | DT_END_ELLIPSIS | DT_EDITCONTROL);
    }
    text(c, fs, wide(s_buttons == MENU_BY_L3 ? T("Changes are kept. F1, Esc or L3 held goes back to the game.")
                     : s_buttons == MENU_BY_NONE ? T("Changes are kept. F1 or Esc goes back to the game.")
                                                 : T("Changes are kept. F1, Esc or L3 + Select goes back to the game.")), { m, U(580), w - m, U(604) }, C_DIM, one);
    LeaveCriticalSection(&s_lock);

    const RECT all = { 0, 0, c.w, c.h };
    hand_over(c, &all, 1, 0.94f);
    SelectObject(c.dc, was);
    DeleteObject(ft); DeleteObject(fr); DeleteObject(fb); DeleteObject(fs);
}

/* ---------------------------------------------------------------------------
 * Who is online, while the game looks for a match (issue #122)
 *
 * Its search says nothing of how many there are to find; the launcher does, behind the game. The node writes what our
 * game does and the players it knows of (gowa_online_players). Those with other multiplayer data are counted apart:
 * the game never puts them in a match with ours.
 * -----------------------------------------------------------------------*/
struct Search {
    int quick, mode, least, most;
    char name[20];
};

struct Online {
    int mp;                                         /* our game is in its multiplayer */
    int searching, known, online, looking, other;   /* known: the node's first look is over, or it found somebody */
    int ours, n;                                    /* our search has reached the node; the other players' in who */
    Search who[4];
};

/* What a search is for (mp_sam.py KNOWN_MODES), in our words: the game's names for its modes are in its own language. */
static std::string search_text(const Search& s)
{
    if (s.quick) return T("Quick Play, any mode");
    const char* mode = s.mode == 1 || s.mode == 2 ? T("Teams") : s.mode == 3 || s.mode == 4 ? T("Free for all") :
                       s.mode == 5 ? T("Capture the flag") : s.mode == 6 ? T("Two against the gods") :
                       s.mode == 10 ? T("One on one") : T("Another mode");
    if (s.mode == 6 || s.mode == 10) return mode;
    char n[16], b[160];
    snprintf(n, sizeof n, s.least == s.most ? "%d" : "%d-%d", s.least, s.most);
    snprintf(b, sizeof b, T("%s, %s players"), mode, n);
    return b;
}

static Online online_of(const char* p)
{
    Online o = {};
    while (*p) {
        const char* e = strchr(p, '\n');
        const std::string line(p, e ? (size_t)(e - p) : strlen(p));
        std::string f[6];
        size_t at = 0;
        for (int k = 0; k < 6 && at != std::string::npos; k++) {
            const size_t t = line.find('\t', at);
            f[k] = line.substr(at, t == std::string::npos ? t : t - at);
            at = t == std::string::npos ? t : t + 1;
        }
        if (f[0] == "me") {
            o.known = f[1] != "?";
            o.searching = f[2] == "searching";
            o.mp = o.searching || f[2] == "lobby" || f[2] == "playing";
        } else if (f[0] == "search") {
            Search s = { f[1] == "quick", atoi(f[2].c_str()), atoi(f[3].c_str()), atoi(f[4].c_str()), {} };
            snprintf(s.name, sizeof s.name, "%s", f[5].c_str());
            if (!s.name[0]) o.ours = 1;
            else if (o.n++ < 4) o.who[o.n - 1] = s;
        } else if (f[0] == "player") {
            o.known = 1;
            if (f[4] == "other") o.other++;
            else o.online++, o.looking += f[1] == "searching";
        }
        if (!e) break;
        p = e + 1;
    }
    return o;
}

static int note_lines(const Online& o, std::wstring line[9])
{
    int n = 0;
    wchar_t b[160];
    const auto add = [&](const char* format, int count) {
        swprintf(b, 160, wide(format).c_str(), count);
        line[n++] = b;
    };
    const auto row_of = [&](const char* who, const Search& s) {
        line[n++] = wide((std::string(who) + ": " + search_text(s)).c_str());
    };
    if (!o.known) {
        line[n++] = wide(T("Looking for players"));
    } else {
        add(T("Players online: %d, with you"), o.online + 1);
        add(T("Looking for a match: %d"), (o.looking > o.n ? o.looking : o.n) + o.ours);
    }
    for (int i = 0; i < o.n && i < 4; i++) row_of(o.who[i].name, o.who[i]);
    if (o.n > 4) add(T("and %d more"), o.n - 4);
    if (o.known && o.other && !o.online) add(T("With other multiplayer data: %d"), o.other);
    return n;
}

/* ---------------------------------------------------------------------------
 * Over the game, at the left edge: the chat's last lines and the box to write in, and under them who is online. The
 * lobby has its menu above and its hint below that place, a match its weapons at the top.
 * -----------------------------------------------------------------------*/
static ULONGLONG shown_until(const Line& l)
{
    if (!l.at) return 0;
    const ULONGLONG ms = 9000 + 40 * (ULONGLONG)l.text.size();
    return l.at + (ms > 16000 ? 16000 : ms);
}

/* online.chat_stay: every message that came while this game ran, whatever its time. */
static ULONGLONG shown_always(const Line& l) { return l.at ? ~0ull : 0; }
static ULONGLONG (*chat_until(void))(const Line&)
{
    return ps3_settings_bool("online", "chat_stay", NULL, 0) ? shown_always : shown_until;
}

enum { PANEL_H = 1200 };    /* the renderer takes no higher picture */

/* The picture's middle is the window's (rsx_d3d12_backend_panel), so it goes as far up as down. 0: there is nothing. */
static int paint_over(Canvas& c, const Online* o, int hint)
{
    const int vh = scale(3.0f);
    if (!vh) return 0;
    const ULONGLONG now = GetTickCount64();
    /* online.chat_size: the chat's own units, V. The note on who is online keeps its size. */
    const float big = ps3_settings_ieq(ps3_settings_str("online", "chat_size", NULL, "small"), "large") ? 1.4f : 1.0f;
    const auto V = [&](float v) { return U(v * big); };
    HFONT fb = font(15, FW_SEMIBOLD), fo = font(13.5f, FW_NORMAL), fr = font(13.5f * big, FW_NORMAL),
          fn = font(13.5f * big, FW_SEMIBOLD), fs = font(11.5f * big, FW_NORMAL),
          fm = font(20 * big, FW_NORMAL);
    const auto done = [&](int r) { for (HFONT f : { fb, fo, fr, fn, fs, fm }) DeleteObject(f); return r; };
    const auto until = chat_until();
    if (!c.dc && !canvas(c, U(100) & ~(FINE - 1), U(100) & ~(FINE - 1))) return done(0);     /* a dc to measure with */
    const HGDIOBJ was = SelectObject(c.dc, fr);
    const int m = U(14), row = U(21), say = V(19), pad = U(8), full = vh * FINE;

    std::wstring line[9];
    const int n = o ? note_lines(*o, line) : 0;
    int nw = 0;
    for (int i = 0; i < n; i++) {
        const int k = text_w(c, i ? fo : fb, line[i]);
        if (k > nw) nw = k;
    }
    const int half = (PANEL_H / 2 - 2) * FINE;      /* so far from the middle the picture may go */
    const int note = n ? 2 * U(9) + n * row : 0;
    int note_y = full * 2 / 3 - note / 2;           /* from the window's top */
    if (note_y + note > full / 2 + half) note_y = full / 2 + half - note;

    EnterCriticalSection(&s_lock);
    const int writing = s_typing;
    const ChatBox b = s_box;
    const bool to_one = !s_to.empty(), some = !s_people.empty();
    std::string one;
    for (const ChatPlayer& p : s_people)
        if (to_one && p.key == s_to) one = p.name;
    LeaveCriticalSection(&s_lock);
    int cw = V(300);
    const int wide_in = cw - 2 * m;
    std::vector<size_t> at;
    int first = 0, rows_in = 0, on = 0, box_h = 0;
    if (writing) {
        SelectObject(c.dc, fr);
        at = chat_rows(b.text, 0, wide_in - V(12), [&](const wchar_t* p, size_t k, int w) { return text_fit(c, p, k, w); });
        while (on + 1 < (int)at.size() && at[on + 1] <= b.caret) on++;
        first = on > 2 ? on - 2 : 0;
        rows_in = (int)at.size() - first < 3 ? (int)at.size() - first : 3;
        box_h = V(18) + rows_in * say + V(8);
    }
    int end = full * 59 / 100;
    if (note && note_y - U(8) < end) end = note_y - U(8);
    int most = writing ? 8 : 6;                     /* or as many rows as there is room for */
    int top = full / 2 - half;
    if (top < U(8)) top = U(8);
    const int room = (end - top - 2 * pad - box_h - V(18)) / say;
    if (room < most) most = room < 1 ? 1 : room;
    int widest = 0;
    bool older = false;
    const LONG was_back = writing ? s_back : 0;
    LONG skip = was_back;
    const int lines_h = chat_lines(c, fn, fr, m, cw - m, 0, say, most, writing ? NULL : until, now, 0, &skip, &widest, &older);
    if (writing) scrolled(was_back, skip);
    if (!writing && widest + U(3) + m < cw) cw = widest + U(3) + m;      /* as wide as what it holds */
    const int hint_h = lines_h && !writing && hint ? V(16) : 0;
    const int chat = lines_h || writing ? 2 * pad + lines_h + box_h + (lines_h && writing ? V(4) : 0) + hint_h : 0;
    if (!note && !chat) { SelectObject(c.dc, was); return done(0); }

    /* As far from the middle as the farther edge. */
    int far_off = 0;
    const auto reach = [&](int y) { const int d = abs(y - full / 2); if (d > far_off) far_off = d; };
    if (note) reach(note_y), reach(note_y + note);
    if (chat) reach(end - chat), reach(end);
    SelectObject(c.dc, was);
    const int h = (2 * far_off + 2 * FINE) & ~(2 * FINE - 1), w = note && nw + 2 * m > (chat ? cw : 0) ? nw + 2 * m : cw;
    if (!canvas(c, (w + FINE) & ~(FINE - 1), h)) return done(0);
    for (int i = 0; i < c.w * c.h; i++) c.px[i] = C_BG;
    const HGDIOBJ old = SelectObject(c.dc, fr);
    const int up = full / 2 - h / 2;      /* the picture's top */
    RECT part[2];
    int parts = 0;
    const UINT how = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS;
    if (note) {
        const int y = note_y - up;
        for (int i = 0; i < n; i++)
            text(c, i ? fo : fb, line[i], { m, y + U(9) + i * row, nw + 2 * m - m / 2, y + U(9) + (i + 1) * row },
                 i ? C_TEXT : C_GOLD, DT_SINGLELINE | DT_VCENTER);
        part[parts++] = { 0, y, nw + 2 * m, y + note };
    }
    if (chat) {
        const int y = end - chat - up;
        chat_lines(c, fn, fr, m, cw - m, y + pad + lines_h, say, most, writing ? NULL : until, now, 1, &skip);
        if (writing) chat_more(c, fm, cw - m, cw, y + pad, y + pad + lines_h, say, older, skip > 0);
        if (hint_h) text(c, fs, wide(T("F2 to write")), { m, y + pad + lines_h, cw - m, y + chat - pad / 2 }, C_DIM, how);
        if (writing) {
            int t = y + chat - pad - box_h;
            const int can = to_one ? !one.empty() : s_in_match >= 0 ? s_in_match : s_readers;
            text(c, fs, chat_to(to_one ? &one : NULL), { m, t - V(2), cw - m, t + V(16) }, !can ? C_WARN : to_one ? C_ONE : C_MUTED, how);
            t += V(18);
            box(c, { m - V(4), t, cw - m + V(4), t + rows_in * say + V(8) }, C_ROW, 5.0f * s_u);
            t += V(4);
            const int x = m + V(4);
            for (int i = 0; i < rows_in; i++) {
                const size_t p = at[first + i], q = first + i + 1 < (int)at.size() ? at[first + i + 1] : b.text.size();
                text(c, fr, b.text.substr(p, q - p), { x, t + i * say, cw - m + V(4), t + (i + 1) * say }, C_TEXT, DT_SINGLELINE | DT_VCENTER);
            }
            if (b.text.empty()) text(c, fr, wide(T(some ? "Enter sends, Tab: to one player" : "Enter sends, Esc closes")), { x + V(4), t, cw - m, t + say }, C_DIM, how);
            if ((now / 530) & 1) {} else {
                const int cx = x + text_w(c, fr, b.text.substr(at[on], b.caret - at[on])), cy = t + (on - first) * say;
                box(c, { cx, cy + V(2), cx + V(1.5f), cy + say - V(2) }, C_GOLD, 0);
            }
        }
        part[parts++] = { 0, y, cw, y + chat };
    }
    hand_over(c, part, parts, writing ? 0.7f : 0.5f);       /* the game's own words are under it */
    SelectObject(c.dc, old);
    return done(chat ? 2 : 1);
}

/* chat.txt into s_lines. What was there before the game came to its multiplayer is no news. 1: something changed. */
static int chat_read(void)
{
    static char b[1 << 18];
    static int last = -1;
    if (!gowa_online_chat_new()) return 0;
    const size_t n = gowa_online_chat(b, sizeof b);
    const ChatFile f = chat_file(std::string(b, n));
    if (!f.on) return 0;
    std::vector<Line> now;
    const ULONGLONG t = GetTickCount64();
    int most = 0;
    for (const ChatLine& l : f.lines) {
        char name[120];
        snprintf(name, sizeof name, l.priv ? T(l.mine ? "To %s alone" : "%s, to you alone") : "%s", l.name.c_str());
        Line k = { l, wide(name), wide(chat_words(l.text.c_str())), last >= 0 && l.n > last ? t : 0 };
        for (const Line& o : s_lines)
            if (o.is.n == l.n) k.at = o.at;
        if (l.n > most) most = l.n;
        now.push_back(k);
    }
    int fresh = 0;
    for (const Line& l : now) fresh += last >= 0 && l.is.n > last && (l.is.priv || l.is.match || f.match < 0);
    last = most;
    s_lines.swap(now);
    EnterCriticalSection(&s_lock);
    s_people = f.who;
    LeaveCriticalSection(&s_lock);
    s_readers = f.readers;
    s_in_match = f.match;
    InterlockedExchange(&s_to_match, f.match >= 0);
    if (fresh && s_back) InterlockedAdd(&s_back, fresh);    /* what is being read stays where it is */
    return 1;
}

/* Our game came to its multiplayer, or left it: the menu opens on the chat there, for the cheats of its first tab are
 * off with other players. */
static void multiplayer(int on)
{
    EnterCriticalSection(&s_lock);
    if (InterlockedExchange(&s_mp, on) != on && !s_open) {
        if (on && s_tab != M_CHAT) {
            s_tab_before = s_tab;
            if (chat_here()) s_tab = M_CHAT;
        } else if (!on && s_tab == M_CHAT) {
            s_tab = s_tab_before;
        }
    }
    if (s_typing && !chat_here()) typing(0, 0);
    LeaveCriticalSection(&s_lock);
}

static DWORD WINAPI painter(LPVOID)
{
    enum { NOTHING, MENU, OVER };
    Canvas c;
    int shown = NOTHING;
    u32 vh = 0;
    Online was = {};
    const int online = gowa_online_mode() == 3;
    int lines = 0, blink = 0, hints = 0, hint = 0, wrote = 0;     /* lines: how many were up, and are new */
    for (;;) {
        const DWORD why = WaitForSingleObject(s_wake, s_open || s_dirty || s_typing ? 250 : s_mp ? 250 : online ? 1000 : INFINITE);
        const u32 now_vh = rsx_d3d12_backend_view_height();
        Online now = {};
        int news = 0;
        if (online) {
            char t[8192];
            gowa_online_players(t, sizeof t);
            now = online_of(t);
        }
        if (s_chat) {
            multiplayer(now.mp || s_lobby);
            news = chat_read();
            std::vector<Say> out;
            EnterCriticalSection(&s_lock);
            out.swap(s_say);
            LeaveCriticalSection(&s_lock);
            for (const Say& s : out) wrote |= gowa_online_chat_send(s.text.c_str(), s.match, s.who.c_str());
        }
        if (s_open) {
            if (why == WAIT_OBJECT_0 || now_vh != vh || shown != MENU || (news && s_tab == M_CHAT)) paint(c);
            shown = MENU;
        } else {
            const int here = s_chat && chat_here();
            const ULONGLONG t = GetTickCount64();
            int up = 0, young = 0;
            if (here)
                for (const Line& l : s_lines) {
                    up += belongs(l) && chat_until()(l) > t;
                    young += belongs(l) && shown_until(l) > t;
                }
            const int beat = s_typing ? (int)((t / 530) & 1) : 0;
            if (now.searching || (here && (up || s_typing))) {
                const int first = !lines && young;
                if (shown != OVER || now_vh != vh || memcmp(&now, &was, sizeof now) || up + young != lines || beat != blink ||
                    (here && (news || s_typing)) || why == WAIT_OBJECT_0) {
                    if (first) hint = hints++ < 3;
                    if (!paint_over(c, now.searching ? &now : NULL, !wrote && hint && young) && shown != NOTHING)
                        rsx_d3d12_backend_panel(NULL, 0, 0);
                }
                shown = OVER;
            } else if (shown != NOTHING) {
                rsx_d3d12_backend_panel(NULL, 0, 0);
                shown = NOTHING;
            }
            was = now;
            lines = up + young;
            blink = beat;
        }
        vh = now_vh;
        EnterCriticalSection(&s_lock);
        const int save = s_dirty && (!s_open || GetTickCount64() - s_dirty >= 1500);
        if (save) s_dirty = 0;
        LeaveCriticalSection(&s_lock);
        if (save && ps3_settings_keep() != 0)
            fprintf(stderr, "[menu] the settings file could not be written: the changes last until the game closes\n");
    }
}

extern "C" void gowa_menu_start(void)
{
    gowa_photo_start();
    gowa_shake_start();
    gowa_cloth_start();
    gowa_hud_start();
    s_enabled = ps3_settings_bool("system", "game_menu", "GOWA_GAME_MENU", 1);
    const char* by = ps3_settings_str("system", "menu_buttons", "GOWA_MENU_BUTTONS", "l3");
    s_buttons = ps3_settings_ieq(by, "l3_select") ? MENU_BY_L3_SELECT : ps3_settings_ieq(by, "off") ? MENU_BY_NONE : MENU_BY_L3;
    s_chat = gowa_online_mode() == 3 && ps3_settings_bool("online", "chat", NULL, 1);
    ps3_pad_set_filter(pad_filter);
    if (!s_enabled && gowa_online_mode() != 3) return;
    i18n_set(ps3_settings_str("launcher", "language", "GOWA_LAUNCHER_LANG", "auto"));
    InitializeCriticalSection(&s_lock);
    s_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    HANDLE h = s_wake ? CreateThread(NULL, 0, painter, NULL, 0, NULL) : NULL;
    if (!h) { s_enabled = s_chat = 0; return; }
    CloseHandle(h);
    if (s_chat) rsx_d3d12_backend_char_hook(chat_char);
    if (s_enabled || s_chat) rsx_d3d12_backend_key_hook(menu_key);
    if (!s_enabled) return;       /* the rest is for who is online, and the chat */
    fprintf(stderr, "[gowa] menu over the game: F1%s\n", s_buttons == MENU_BY_L3 ? ", or L3 held" :
            s_buttons == MENU_BY_L3_SELECT ? ", or L3 + Select" : "");
}
