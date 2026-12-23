/*
 * The button icons of the device in use (button_icons.h).
 */
#include "button_icons.h"

#include <windows.h>
#include <objidl.h>
#include <algorithm>
using std::max;
using std::min;
#include <gdiplus.h>
#include <atomic>
#include <memory>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <thread>
#include <unordered_map>
#include "libs/input/cellPad.h"
#include "ps3emu/ps3_settings.h"

#pragma comment(lib, "gdiplus.lib")

namespace gp = Gdiplus;

namespace {

enum Btn { TRIANGLE, SQUARE, CROSS, CIRCLE, L1, R1, L2, R2, L3, R3, SELECT, START, LSTICK, RSTICK, DPAD, STRIP, CARD };
/* The colours of its label: a menu's, gold (a full meter), dark (an empty one), or a quick time event's orange. */
enum Look { PLAIN, GOLD, EMPTY, ORANGE };

struct Icon {
    uint64_t id;
    Btn btn;
    Look look;
    bool bare;       /* the label alone, no button under it */
    uint32_t w, h;   /* the game's texture; drawn at twice that */
};
/* The game's button textures, by their ids (rsx_tex_id): the same in every release and update the port takes. */
const Icon k_icons[] = {
    { 0x660940394f9aee54ull, TRIANGLE, PLAIN, false, 64, 64 },
    { 0x2133aab0625680afull, SQUARE, PLAIN, false, 64, 64 },
    { 0xd8c17e20cbbe71acull, CROSS, PLAIN, false, 64, 64 },
    { 0x1f52688dc50e2bfbull, CIRCLE, PLAIN, false, 64, 64 },
    { 0xe596ffeb6968b86aull, L1, PLAIN, false, 64, 64 },
    { 0x26143cc6061ea49eull, R1, PLAIN, false, 64, 64 },
    { 0xe2e3deb0784ea88dull, L2, PLAIN, false, 64, 64 },
    { 0xb229a708d0436181ull, R2, PLAIN, false, 64, 64 },
    { 0xb405d31b01ca0b38ull, L3, PLAIN, false, 64, 64 },
    { 0x6dc962d4c288e6f9ull, R3, PLAIN, false, 64, 64 },
    { 0xa4f295497b5454b7ull, SELECT, PLAIN, false, 64, 32 },
    { 0x69be4283a6d5c8e1ull, START, PLAIN, false, 64, 32 },
    { 0x5f62e413f3c25894ull, LSTICK, PLAIN, false, 64, 64 },
    { 0xb302fb89a2e0bcc4ull, LSTICK, PLAIN, false, 64, 64 },
    { 0x3be9c32e2e1d73e2ull, RSTICK, PLAIN, false, 64, 64 },
    { 0x7851daf3695b1ed6ull, DPAD, PLAIN, false, 64, 64 },
    { 0x8f187aa16bbd416dull, L1, ORANGE, false, 64, 64 },
    { 0x2646839df6a800d6ull, R1, ORANGE, false, 64, 64 },
    { 0x46166b2ce37ebed4ull, L2, ORANGE, false, 64, 64 },
    { 0x4d5ab41d836e0bb8ull, L2, ORANGE, false, 64, 64 },
    { 0x9cd9550e89488f93ull, R2, ORANGE, false, 64, 64 },
    { 0xa530a3fc6e0454acull, L3, ORANGE, false, 64, 64 },
    { 0x6bfef96d0c788ed2ull, R3, ORANGE, false, 64, 64 },
    { 0x859a4f8e12cd8c7bull, L2, ORANGE, true, 64, 32 },
    { 0x996226f40c24d3adull, CIRCLE, GOLD, false, 64, 64 },
    { 0x3ec6aa81d1111a19ull, TRIANGLE, GOLD, false, 64, 64 },
    { 0xa6c7453b3b3d2386ull, SQUARE, GOLD, false, 64, 64 },
    { 0xfa3ffa9f8caea53aull, SQUARE, GOLD, false, 32, 32 },
    { 0xe5f443b7f5433191ull, CIRCLE, EMPTY, false, 64, 64 },
    { 0xe5ac2af38c7a61adull, TRIANGLE, EMPTY, false, 64, 64 },
    { 0xf60b48a35a63aca3ull, SQUARE, EMPTY, false, 64, 64 },
    { 0xa9e9688bf4c5a776ull, STRIP, PLAIN, false, 512, 128 },   /* four stones: Circle, Cross, Triangle, Square */
    { 0x65329469dfd28bfdull, CARD, PLAIN, false, 512, 256 },    /* the controller of the controls screen */
};

const Icon* find(uint64_t id)
{
    for (const Icon& i : k_icons) if (i.id == id) return &i;
    return NULL;
}

/* ---- labels ---- */

/* A key's name short enough for a key's top. */
std::wstring key_label(int vk)
{
    static const struct { const char* name; const wchar_t* s; } k[] = {
        { "LShift", L"Shift" }, { "RShift", L"Shift" }, { "LCtrl", L"Ctrl" }, { "RCtrl", L"Ctrl" },
        { "Backspace", L"Bksp" }, { "Escape", L"Esc" }, { "Insert", L"Ins" }, { "Delete", L"Del" },
        { "PageUp", L"PgUp" }, { "PageDown", L"PgDn" }, { "NumPlus", L"Num+" }, { "NumMinus", L"Num-" },
        { "NumMultiply", L"Num*" }, { "NumDivide", L"Num/" }, { "NumDot", L"Num." }, { "Comma", L"," },
        { "Period", L"." }, { "Minus", L"-" }, { "Equals", L"=" }, { "Semicolon", L";" }, { "Slash", L"/" },
        { "Grave", L"`" }, { "LBracket", L"[" }, { "Backslash", L"\\" }, { "RBracket", L"]" }, { "Quote", L"'" },
        { "MouseLeft", L"LMB" }, { "MouseRight", L"RMB" }, { "MouseMiddle", L"MMB" },
    };
    const char* n = vk ? ps3_pad_key_name(vk) : NULL;
    if (!n) return L"";
    for (const auto& e : k) if (!strcmp(e.name, n)) return e.s;
    return std::wstring(n, n + strlen(n));
}

struct Label {
    std::wstring text;
    int vk = 0;            /* the keyboard's: an arrow key and a mouse button are drawn, not written */
    gp::Color color;       /* in the PLAIN look */
};

const char* const k_line[] = { "triangle", "square", "cross", "circle", "l1", "r1", "l2", "r2", "l3", "r3", "select",
                               "start" };

Label label_of(int set, Btn b)
{
    static const wchar_t* const xbox[] = { L"Y", L"X", L"A", L"B", L"LB", L"RB", L"LT", L"RT", L"LS", L"RS" };
    static const wchar_t* const nin[] = { L"X", L"Y", L"B", L"A", L"L", L"R", L"ZL", L"ZR", L"L", L"R" };
    static const gp::Color col[] = { gp::Color(246, 192, 28), gp::Color(44, 128, 222), gp::Color(96, 186, 56),
                                     gp::Color(228, 52, 46) };
    Label l;
    l.color = gp::Color(238, 238, 238);
    if (set == ICONS_KEYBOARD) {
        if (b <= START) l.vk = ps3_pad_key_of(k_line[b]);
        l.text = key_label(l.vk);
    } else if (b <= R3) {
        l.text = set == ICONS_XBOX ? xbox[b] : nin[b];
        if (set == ICONS_XBOX && b <= CIRCLE) l.color = col[b];
    }
    return l;
}

/* ---- drawing ---- */

typedef std::unique_ptr<gp::GraphicsPath> Path;

struct Canvas {
    gp::Bitmap bmp;
    gp::Graphics g;
    Canvas(int w, int h) : bmp(w, h, PixelFormat32bppARGB), g(&bmp)
    {
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(gp::PixelOffsetModeHighQuality);
        g.SetInterpolationMode(gp::InterpolationModeHighQualityBicubic);
        g.Clear(gp::Color(0, 0, 0, 0));
    }
    void out(IconPicture* p)
    {
        p->w = bmp.GetWidth();
        p->h = bmp.GetHeight();
        p->rgba.assign((size_t)p->w * p->h * 4, 0);
        g.Flush(gp::FlushIntentionSync);
        gp::Rect r(0, 0, (INT)p->w, (INT)p->h);
        gp::BitmapData d;
        if (bmp.LockBits(&r, gp::ImageLockModeRead, PixelFormat32bppARGB, &d) != gp::Ok) return;
        for (uint32_t y = 0; y < p->h; y++) {
            const uint8_t* s = (const uint8_t*)d.Scan0 + (ptrdiff_t)y * d.Stride;
            uint8_t* t = p->rgba.data() + (size_t)y * p->w * 4;
            for (uint32_t x = 0; x < p->w; x++, s += 4, t += 4) { t[0] = s[2]; t[1] = s[1]; t[2] = s[0]; t[3] = s[3]; }
        }
        bmp.UnlockBits(&d);
    }
};

Path rounded(float x, float y, float w, float h, float r)
{
    Path p(new gp::GraphicsPath);
    const float d = r * 2;
    p->AddArc(x, y, d, d, 180, 90);
    p->AddArc(x + w - d, y, d, d, 270, 90);
    p->AddArc(x + w - d, y + h - d, d, d, 0, 90);
    p->AddArc(x, y + h - d, d, d, 90, 90);
    p->CloseFigure();
    return p;
}

/* The dark body every button has, as the game's: lighter at the top, a grey rim. */
void body(gp::Graphics& g, const gp::GraphicsPath& p, float rim)
{
    gp::RectF b;
    p.GetBounds(&b);
    b.Inflate(1, 1);
    gp::LinearGradientBrush fill(b, gp::Color(78, 78, 82), gp::Color(18, 18, 20), gp::LinearGradientModeVertical);
    g.FillPath(&fill, &p);
    gp::Pen pen(gp::Color(118, 118, 124), rim);
    g.DrawPath(&pen, &p);
}

void disc(gp::Graphics& g, float cx, float cy, float r)
{
    gp::GraphicsPath p;
    p.AddEllipse(cx - r, cy - r, r * 2, r * 2);
    body(g, p, r * 0.05f);
    const gp::RectF hi(cx - r * 0.64f, cy - r * 0.88f, r * 1.28f, r * 0.68f);
    gp::LinearGradientBrush glow(hi, gp::Color(70, 255, 255, 255), gp::Color(0, 255, 255, 255),
                                 gp::LinearGradientModeVertical);
    g.FillEllipse(&glow, hi);
}

/* A label's outline, centred on (cx, cy) in w x h: a letter or a sign at height size, a word made to fit. */
Path outline(const Label& l, float cx, float cy, float w, float size)
{
    Path p(new gp::GraphicsPath);
    if (l.vk == VK_UP || l.vk == VK_DOWN || l.vk == VK_LEFT || l.vk == VK_RIGHT) {
        const float a = size * 0.36f, s = size * 0.13f;
        const gp::PointF up[] = { { 0, -a }, { a, 0 }, { s, 0 }, { s, a }, { -s, a }, { -s, 0 }, { -a, 0 } };
        p->AddPolygon(up, 7);
        gp::Matrix m;
        m.Translate(cx, cy);
        m.Rotate(l.vk == VK_UP ? 0.f : l.vk == VK_RIGHT ? 90.f : l.vk == VK_DOWN ? 180.f : 270.f);
        p->Transform(&m);
        return p;
    }
    if (l.text.empty()) return p;
    gp::FontFamily segoe(L"Segoe UI");
    const gp::FontFamily* f = segoe.IsAvailable() ? &segoe : gp::FontFamily::GenericSansSerif();
    p->AddString(l.text.c_str(), (INT)l.text.size(), f, gp::FontStyleBold, size, gp::PointF(0, 0),
                 gp::StringFormat::GenericTypographic());
    gp::RectF b;
    p->GetBounds(&b);
    const float k = b.Width > w ? w / b.Width : 1.f;
    /* A small sign (a comma, a minus) keeps its place in the line; everything else is centred by its own bounds. */
    const bool sign = l.text.size() == 1 && !iswalnum(l.text[0]);
    const float mid = sign ? size * 0.72f : b.Y + b.Height / 2;
    gp::Matrix m;
    m.Translate(cx, cy);
    m.Scale(k, k);
    m.Translate(-(b.X + b.Width / 2), -mid);
    p->Transform(&m);
    return p;
}

void letter(gp::Graphics& g, const gp::GraphicsPath& p, const Label& l, Look look, float size)
{
    gp::RectF b;
    p.GetBounds(&b);
    if (b.Width <= 0 || b.Height <= 0) return;
    b.Inflate(1, 1);
    if (look == EMPTY) {   /* cut into the button: dark, a light line below */
        gp::Pen low(gp::Color(70, 255, 255, 255), size * 0.04f);
        gp::Matrix m;
        m.Translate(0, size * 0.025f);
        Path q(p.Clone());
        q->Transform(&m);
        g.DrawPath(&low, q.get());
        gp::SolidBrush dark(gp::Color(10, 10, 11));
        g.FillPath(&dark, &p);
        return;
    }
    gp::Pen edge(gp::Color(look == PLAIN ? 200 : 235, 0, 0, 0), size * 0.08f);
    edge.SetLineJoin(gp::LineJoinRound);
    g.DrawPath(&edge, &p);
    if (look == PLAIN) {
        gp::SolidBrush fill(l.color);
        g.FillPath(&fill, &p);
        return;
    }
    gp::LinearGradientBrush fill(b, look == GOLD ? gp::Color(255, 238, 60) : gp::Color(255, 206, 70),
                                 look == GOLD ? gp::Color(250, 170, 10) : gp::Color(240, 104, 12),
                                 gp::LinearGradientModeVertical);
    g.FillPath(&fill, &p);
}

/* A mouse with the button to press lit, in w x h around (cx, cy). */
bool mouse(gp::Graphics& g, int vk, Look look, float cx, float cy, float h)
{
    if (vk != VK_LBUTTON && vk != VK_RBUTTON && vk != VK_MBUTTON) return false;
    const float w = h * 0.68f, x = cx - w / 2, y = cy - h / 2;
    Path p = rounded(x, y, w, h, w * 0.46f);
    body(g, *p, h * 0.03f);
    const gp::Color lit = look == EMPTY ? gp::Color(10, 10, 11) : look == GOLD ? gp::Color(255, 206, 34)
                        : look == ORANGE ? gp::Color(248, 146, 36) : gp::Color(238, 238, 238);
    gp::SolidBrush on(lit);
    if (vk != VK_MBUTTON) {
        gp::Region half(gp::RectF(vk == VK_LBUTTON ? x : cx, y, w / 2, h * 0.42f));
        half.Intersect(p.get());
        g.FillRegion(&on, &half);
    }
    gp::Pen line(gp::Color(150, 150, 156), h * 0.025f);
    g.DrawLine(&line, x, y + h * 0.42f, x + w, y + h * 0.42f);
    g.DrawLine(&line, cx, y, cx, y + h * 0.42f);
    Path wheel = rounded(cx - h * 0.045f, y + h * 0.12f, h * 0.09f, h * 0.2f, h * 0.044f);
    gp::SolidBrush off(gp::Color(30, 30, 32));
    g.FillPath(vk == VK_MBUTTON ? &on : &off, wheel.get());
    g.DrawPath(&line, wheel.get());
    g.DrawPath(&line, p.get());
    return true;
}

/* A key, w x h at (x, y), its label on the raised top. */
void key(gp::Graphics& g, const Label& l, Look look, float x, float y, float w, float h)
{
    body(g, *rounded(x, y, w, h, h * 0.18f), h * 0.03f);
    const float m = h * 0.09f;
    Path top = rounded(x + m, y + m * 0.6f, w - 2 * m, h - m * 2.4f, h * 0.13f);
    gp::RectF b;
    top->GetBounds(&b);
    b.Inflate(1, 1);
    gp::LinearGradientBrush fill(b, gp::Color(96, 96, 102), gp::Color(50, 50, 54), gp::LinearGradientModeVertical);
    g.FillPath(&fill, top.get());
    const float size = h * (l.text.size() <= 1 || l.vk == VK_UP || l.vk == VK_DOWN || l.vk == VK_LEFT ||
                            l.vk == VK_RIGHT ? 0.62f : 0.6f);
    letter(g, *outline(l, x + w / 2, y + h * 0.44f, w - 2.4f * m, size), l, look, size);
}

/* A stone lit from inside, as the quick time event's are; n makes each of the four its own. */
void stone(gp::Graphics& g, float cx, float cy, float r, int n)
{
    static const float edge[4][10] = {
        { .94f, .99f, .90f, .97f, .93f, .99f, .91f, .96f, .90f, .98f },
        { .97f, .90f, .98f, .93f, .99f, .91f, .97f, .92f, .99f, .92f },
        { .91f, .97f, .93f, .99f, .90f, .96f, .99f, .92f, .97f, .94f },
        { .99f, .92f, .96f, .91f, .98f, .94f, .90f, .99f, .93f, .96f },
    };
    gp::PointF pt[10];
    for (int i = 0; i < 10; i++) {
        const float a = (float)(i * 6.2831853 / 10 + n * 0.3), d = r * edge[n & 3][i];
        pt[i] = gp::PointF(cx + d * cosf(a), cy + d * sinf(a));
    }
    gp::GraphicsPath p;
    p.AddClosedCurve(pt, 10, 0.45f);
    gp::PathGradientBrush fill(&p);
    gp::Color c[3] = { gp::Color(112, 44, 14), gp::Color(226, 92, 14), gp::Color(255, 186, 40) };
    gp::REAL at[3] = { 0.f, 0.38f, 1.f };
    fill.SetInterpolationColors(c, at, 3);
    fill.SetCenterPoint(gp::PointF(cx, cy + r * 0.1f));
    g.FillPath(&fill, &p);
    gp::Pen rim(gp::Color(230, 58, 24, 10), r * 0.05f);
    g.DrawPath(&rim, &p);
}

/* View and Menu, minus and plus: signs, in a pill w x h. */
void small_button(gp::Graphics& g, int set, Btn b, float w, float h)
{
    const gp::Color white(236, 236, 236);
    gp::SolidBrush on(white);
    if (set == ICONS_NINTENDO) {
        disc(g, w / 2, h / 2, h * 0.47f);
        const float a = h * 0.24f, t = h * 0.055f;
        g.FillRectangle(&on, w / 2 - a, h / 2 - t, a * 2, t * 2);
        if (b == START) g.FillRectangle(&on, w / 2 - t, h / 2 - a, t * 2, a * 2);
        return;
    }
    body(g, *rounded(2, 2, w - 4, h - 4, (h - 4) * 0.499f), h * 0.045f);
    if (b == START) {
        for (int i = -1; i <= 1; i++) g.FillRectangle(&on, w / 2 - h * 0.27f, h / 2 + i * h * 0.17f - h * 0.04f, h * 0.54f, h * 0.08f);
        return;
    }
    gp::Pen pen(white, h * 0.078f);
    pen.SetLineJoin(gp::LineJoinRound);
    g.DrawRectangle(&pen, w * 0.345f, h * 0.25f, w * 0.235f, h * 0.34f);
    g.FillRectangle(&on, w * 0.4375f, h * 0.42f, w * 0.235f, h * 0.34f);
}

bool draw(int set, const Icon& ic, IconPicture* out)
{
    const float w = ic.w * 2.f, h = ic.h * 2.f;
    if (ic.btn == CARD) return false;
    if (set != ICONS_KEYBOARD && (ic.btn == LSTICK || ic.btn == RSTICK || ic.btn == DPAD)) return false;
    if (set == ICONS_KEYBOARD && ic.btn == DPAD && ps3_pad_key_of("up") != VK_UP) return false;
    Canvas c((int)w, (int)h);
    gp::Graphics& g = c.g;
    if (ic.btn == STRIP) {
        /* The game shows its one stone turned to where the button is on the controller: Circle on the right as the
         * texture has it, Triangle at the top a quarter to the left, Cross at the bottom a quarter to the right, and
         * Square on the left mirrored (seen in the game, 2026-12-23). Each is drawn so that it comes out upright. */
        static const struct { Btn b; float turn; bool mirror; } cell[4] = {
            { CIRCLE, 0, false }, { CROSS, 270, false }, { TRIANGLE, 90, false }, { SQUARE, 0, true } };
        for (int i = 0; i < 4; i++) {
            const Label l = label_of(set, cell[i].b);
            if (l.text.empty()) return false;   /* a button on no key: the game's own strip */
            const float cx = h * (i + 0.5f), cy = h / 2;
            stone(g, cx, cy, h * 0.47f, i);
            Path p = outline(l, 0, 0, h * 0.62f, h * 0.62f);
            gp::Matrix m;
            m.Translate(cx, cy);
            m.Rotate(cell[i].turn);
            if (cell[i].mirror) m.Scale(-1, 1);
            p->Transform(&m);
            gp::Pen lit(gp::Color(150, 255, 214, 130), h * 0.03f);
            lit.SetLineJoin(gp::LineJoinRound);
            g.DrawPath(&lit, p.get());
            gp::SolidBrush dark(gp::Color(44, 22, 12));
            g.FillPath(&dark, p.get());
        }
        c.out(out);
        return true;
    }
    if (ic.btn == LSTICK || ic.btn == RSTICK) {   /* its four keys, as they are on a keyboard */
        const char* const side = ic.btn == LSTICK ? "lstick_" : "rstick_";
        static const struct { const char* name; float x, y; } at[4] = {
            { "up", 1, 0 }, { "left", 0, 1 }, { "down", 1, 1 }, { "right", 2, 1 } };
        const float s = w / 3;
        for (const auto& a : at) {
            Label l;
            l.vk = ps3_pad_key_of((std::string(side) + a.name).c_str());
            l.text = key_label(l.vk);
            l.color = gp::Color(238, 238, 238);
            if (l.text.empty()) return false;
            key(g, l, ic.look, a.x * s + 1, h / 2 + (a.y - 1) * s + 1, s - 2, s - 2);
        }
        c.out(out);
        return true;
    }
    if (set == ICONS_KEYBOARD) {
        Label l;
        if (ic.btn == DPAD) { l.vk = VK_UP; l.text = L"Up"; l.color = gp::Color(238, 238, 238); }
        else l = label_of(set, ic.btn);
        if (l.text.empty()) return false;
        if (ic.bare) letter(g, *outline(l, w / 2, h / 2, w * 0.9f, h * 0.9f), l, ic.look, h * 0.9f);
        else if (!mouse(g, l.vk, ic.look, w / 2, h / 2, h * 0.94f)) {
            const bool word = l.text.size() > 2 && l.vk != VK_UP && l.vk != VK_DOWN && l.vk != VK_LEFT && l.vk != VK_RIGHT;
            const float kh = ic.h < ic.w ? h - 4 : word ? h * 0.7f : h * 0.84f, kw = word ? w - 4 : kh;
            key(g, l, ic.look, (w - kw) / 2, (h - kh) / 2, kw, kh);
        }
        c.out(out);
        return true;
    }
    if (ic.btn == SELECT || ic.btn == START) {
        small_button(g, set, ic.btn, w, h);
        c.out(out);
        return true;
    }
    const Label l = label_of(set, ic.btn);
    if (ic.bare) letter(g, *outline(l, w / 2, h / 2, w * 0.9f, h * 0.9f), l, ic.look, h * 0.9f);
    else if (ic.btn <= CIRCLE || ic.btn == L3 || ic.btn == R3) {
        const bool stick = ic.btn == L3 || ic.btn == R3;
        disc(g, w / 2, h / 2, w * 0.484f);
        float cy = h * 0.508f, size = h * (stick ? 0.46f : 0.6f);
        if (stick) {   /* pressed down: a mark over the letters */
            gp::GraphicsPath ring;
            ring.AddEllipse(w * 0.1f, h * 0.1f, w * 0.8f, h * 0.8f);
            gp::Pen pen(gp::Color(120, 120, 126), w * 0.02f);
            g.DrawPath(&pen, &ring);
            const gp::PointF tri[3] = { { w * 0.41f, h * 0.17f }, { w * 0.59f, h * 0.17f }, { w * 0.5f, h * 0.27f } };
            gp::GraphicsPath t;
            t.AddPolygon(tri, 3);
            letter(g, t, l, ic.look, h * 0.3f);
            cy = h * 0.54f;
        }
        letter(g, *outline(l, w / 2, cy, w * 0.7f, size), l, ic.look, size);
    } else {   /* a bumper is flat, a trigger tall with a round top, as the game's L1 and R2 */
        float cy = h * 0.5f;
        if (ic.btn == L1 || ic.btn == R1) body(g, *rounded(2, h * 0.21f, w - 4, h * 0.58f, h * 0.09f), h * 0.02f);
        else {
            gp::GraphicsPath p;
            p.AddBezier(2.f, h * 0.27f, w * 0.2f, h * 0.02f, w * 0.8f, h * 0.02f, w - 2, h * 0.27f);
            p.AddArc(w - 2 - h * 0.18f, h - 3 - h * 0.18f, h * 0.18f, h * 0.18f, 0, 90);
            p.AddArc(2.f, h - 3 - h * 0.18f, h * 0.18f, h * 0.18f, 90, 90);
            p.CloseFigure();
            body(g, p, h * 0.02f);
            cy = h * 0.57f;
        }
        letter(g, *outline(l, w / 2, cy, w * 0.8f, h * 0.5f), l, ic.look, h * 0.5f);
    }
    c.out(out);
    return true;
}

/* ---- the sets ---- */

struct Sets {
    std::unordered_map<uint64_t, IconPicture> pic[ICONS_SETS];
    std::atomic<int> drawn{ 0 };
    std::atomic<int> now{ ICONS_OWN };
};
Sets& sets(void)
{
    static Sets* s = new Sets;   /* the watching thread outlives main's statics */
    return *s;
}

int set_of_kind(int kind)
{
    return kind == PS3_PAD_KIND_XBOX ? ICONS_XBOX : kind == PS3_PAD_KIND_NINTENDO ? ICONS_NINTENDO
         : kind == PS3_PAD_KIND_KEYBOARD ? ICONS_KEYBOARD : ICONS_OWN;
}

enum { FOLLOW = -1, CYCLE = -2 };

void watch(int want, void (*changed)(void))
{
    static const char* const name[] = { "PlayStation (the game's own)", "Xbox", "Nintendo", "keyboard" };
    Sets& s = sets();
    const ULONGLONG t0 = GetTickCount64();
    if (!icons_draw_all()) {
        printf("[icons] GDI+ did not start: the game's own button icons\n");
        return;
    }
    printf("[icons] button icons drawn in %llu ms; %s\n", GetTickCount64() - t0,
           want == FOLLOW ? "they follow the controller or keyboard in use" : want == CYCLE ? "each set in turn" : name[want]);
    int said = 0;
    for (;;) {
        const int set = want == FOLLOW ? set_of_kind(ps3_pad_kind())
                      : want == CYCLE ? (int)((GetTickCount64() - t0) / 4000 % ICONS_SETS) : want;
        if (s.now.exchange(set) != set) {
            if (want == FOLLOW && said++ < 40) printf("[icons] %s\n", name[set]);
            changed();
        }
        if (want >= 0) return;
        Sleep(50);
    }
}

}  // namespace

bool icons_draw_all(void)
{
    Sets& s = sets();
    if (s.drawn) return true;
    gp::GdiplusStartupInput in;
    ULONG_PTR tok = 0;
    if (gp::GdiplusStartup(&tok, &in, NULL) != gp::Ok) return false;   /* stays started: icons_over */
    for (int set = ICONS_XBOX; set < ICONS_SETS; set++)
        for (const Icon& i : k_icons) {
            IconPicture p;
            if (draw(set, i, &p)) s.pic[set].emplace(i.id, std::move(p));
        }
    s.drawn = 1;
    return true;
}

int icons_start(void (*changed)(void))
{
    const char* v = ps3_settings_str("input", "button_icons", "GOWA_BUTTON_ICONS", "auto");
    int want = FOLLOW;
    if (ps3_settings_ieq(v, "playstation")) return 0;
    if (ps3_settings_ieq(v, "xbox")) want = ICONS_XBOX;
    else if (ps3_settings_ieq(v, "nintendo")) want = ICONS_NINTENDO;
    else if (ps3_settings_ieq(v, "keyboard")) want = ICONS_KEYBOARD;
    else if (ps3_settings_ieq(v, "cycle")) want = CYCLE;
    else if (!ps3_settings_ieq(v, "auto"))
        printf("[icons] input.button_icons = %s is not auto, playstation, xbox, nintendo or keyboard; using auto\n", v);
    std::thread(watch, want, changed).detach();
    return 1;
}

bool icons_size(uint32_t w, uint32_t h)
{
    for (const Icon& i : k_icons) if (i.w == w && i.h == h) return true;
    return false;
}

bool icons_known(uint64_t id) { return find(id) != NULL; }

int icons_now(void) { return sets().now; }

int icons_kind(int set, uint64_t id)
{
    if (set <= ICONS_OWN || set >= ICONS_SETS || !sets().drawn) return 0;
    const Icon* i = find(id);
    if (!i) return 0;
    if (i->btn == CARD) return set == ICONS_KEYBOARD ? 0 : 2;
    return sets().pic[set].count(id) ? 1 : 0;
}

const IconPicture* icons_get(int set, uint64_t id)
{
    if (icons_kind(set, id) != 1) return NULL;
    return &sets().pic[set].find(id)->second;
}

bool icons_over(int set, uint64_t id, uint32_t w, uint32_t h, const uint8_t* base, IconPicture* out)
{
    const Icon* i = find(id);
    if (icons_kind(set, id) != 2 || !base || w != i->w || h != i->h) return false;
    gp::Bitmap own((INT)w, (INT)h, PixelFormat32bppARGB);
    gp::Rect r(0, 0, (INT)w, (INT)h);
    gp::BitmapData d;
    if (own.LockBits(&r, gp::ImageLockModeWrite, PixelFormat32bppARGB, &d) != gp::Ok) return false;
    for (uint32_t y = 0; y < h; y++) {
        uint8_t* t = (uint8_t*)d.Scan0 + (ptrdiff_t)y * d.Stride;
        const uint8_t* s = base + (size_t)y * w * 4;
        for (uint32_t x = 0; x < w; x++, s += 4, t += 4) { t[0] = s[2]; t[1] = s[1]; t[2] = s[0]; t[3] = s[3]; }
    }
    own.UnlockBits(&d);
    Canvas c((int)w * 2, (int)h * 2);
    gp::ImageAttributes edge;
    edge.SetWrapMode(gp::WrapModeTileFlipXY);   /* its edges as they are, not blended with nothing */
    c.g.DrawImage(&own, gp::RectF(0, 0, w * 2.f, h * 2.f), 0, 0, (float)w, (float)h, gp::UnitPixel, &edge);
    static const struct { Btn b; float x, y; } at[] = { { TRIANGLE, 728, 196 }, { SQUARE, 668, 256 }, { CIRCLE, 787, 256 },
                                                        { CROSS, 728, 315 } };
    for (const auto& a : at) {
        const Label l = label_of(set, a.b);
        gp::SolidBrush grey(gp::Color(142, 144, 150)), dark(gp::Color(16, 14, 14));
        c.g.FillEllipse(&dark, a.x - 26, a.y - 26, 52.f, 52.f);
        c.g.FillEllipse(&grey, a.x - 24.5f, a.y - 24.5f, 49.f, 49.f);
        Label k = l;
        if (set == ICONS_NINTENDO) k.color = gp::Color(24, 22, 22);
        Path p = outline(k, a.x, a.y, 40, 38);
        if (set == ICONS_NINTENDO) { gp::SolidBrush b(k.color); c.g.FillPath(&b, p.get()); }
        else letter(c.g, *p, k, PLAIN, 34);
    }
    c.out(out);
    return true;
}
