/*
 * Ascension-R -- the photo camera (graphics.photo_camera, off by default; issue #79)
 *
 * F8, or R3 alone held for half a second, stops the game's world and hands the pad to a camera that flies: the left stick
 * moves it, the right one turns it, R2 and L2 take it up and down, R1 makes it faster, the D-pad zooms and rolls. The
 * same again, or Circle, goes back to the game where it was. Nothing of it is in a save.
 *
 * Three places of the title (scripts/ppu_hooks.json):
 *   0x002D055C  func_002D0258, once a frame, about to multiply the frame's step by the title's time scale (0x83B474)
 *               into the steps of its four time groups (0x9424AC): a scale of 0 stops them all. The frame's own step
 *               (0x9424A4) stays, for what divides by it: with that next to nothing the picture's effects break up.
 *   0x003B11BC  func_003B0F60, a camera that has just taken its place (+0x150: right, up, back, position) and the
 *               inverse (+0x10) from its lens. What it draws, culls and lights follows from those two.
 *   0x003B05A4  the field of view (ultrawide.cpp), for the zoom.
 * The pad comes through cellPad's filter (game_menu.cpp), so the title sees it at rest meanwhile.
 *
 * It starts in play only (gowa_in_play, and no menu open), and stops by itself when play does. The camera goes through walls, no further
 * from Kratos than PHOTO_REACH: the levels are built for the title's own camera, and past their rooms there is little.
 */
#include "ppu_recomp.h"
#include "rsx_d3d12_backend.h"
#include "../ps3recomp/libs/input/cellPad.h"
#include "ps3emu/ps3_settings.h"
#include "camera.h"
#include "game_menu.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

static const uint32_t TIME_SCALE = 0x0083B474;   /* of all the time groups */
static const uint32_t PAUSED = 0x0097602C;       /* 1 in the title's pause and items menus */
static const float PHOTO_REACH = 20.0f;          /* metres from Kratos, or as far as the title's camera was */
static const float PHOTO_SPEED = 3.0f;           /* metres a second; R1: FAST times that */
static const float PHOTO_FAST = 4.0f;
static const float PHOTO_TURN = 1.6f;            /* radians a second */

enum { B_L3 = 0x02, B_R3 = 0x04, B_UP = 0x10, B_RIGHT = 0x20, B_DOWN = 0x40, B_LEFT = 0x80,
       B_L2 = 0x0100, B_R2 = 0x0200, B_L1 = 0x0400, B_R1 = 0x0800, B_CIRCLE = 0x2000 };

static int s_enabled;
static volatile LONG s_off;       /* gowa_photo_off: not again until the next start */
static volatile LONG s_on;        /* the world is stopped and the camera is ours */
static volatile LONG s_want;      /* the pad asked to go in or out */
static volatile LONG s_buttons;   /* the pad's last report, while it is ours */
static volatile LONG s_sticks = (LONG)0x80808080;   /* lx, ly, rx, ry from the low byte up */

/* The title's thread only. */
static int s_placed;              /* the camera has a place: the title's own, at the first camera after going in */
static float s_pos[3], s_home[3], s_reach, s_yaw, s_pitch, s_roll, s_zoom = 1.0f;
static ULONGLONG s_moved;
static float s_scale;             /* the title's own time scale, for when it goes on */

static float read_f(uint32_t a) { const uint32_t u = vm_read32(a); float f; memcpy(&f, &u, 4); return f; }
static void write_f(uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); vm_write32(a, u); }

/* Every report of the pad, on the title's thread. Not 0: the title gets a pad at rest. */
extern "C" int gowa_photo_pad(const u16* button)
{
    if (!s_enabled) return 0;
    static ULONGLONG r3_since;
    static int r3_done, f8_down, until_released;
    const unsigned b = (button[CELL_PAD_BTN_OFFSET_DIGITAL1] & 0xFFu) | ((button[CELL_PAD_BTN_OFFSET_DIGITAL2] & 0xFFu) << 8);
    const ULONGLONG now = GetTickCount64();

    int ask = 0;
    if ((b & 0xFFFF) == B_R3) {
        if (!r3_since) { r3_since = now; r3_done = 0; }
        if (!r3_done && now - r3_since >= 500) { r3_done = 1; ask = 1; }
    } else {
        r3_since = 0;
    }
    DWORD pid = 0;
    const int f8 = (GetAsyncKeyState(VK_F8) & 0x8000) && GetWindowThreadProcessId(GetForegroundWindow(), &pid) &&
                   pid == GetCurrentProcessId();
    if (f8 && !f8_down) ask = 1;
    f8_down = f8;
    if (s_on && (b & B_CIRCLE)) ask = 1;
    if (ask) InterlockedExchange(&s_want, 1);

    if (s_on) {
        until_released = 1;
        InterlockedExchange(&s_buttons, (LONG)b);
        InterlockedExchange(&s_sticks, (LONG)((button[CELL_PAD_BTN_OFFSET_ANALOG_LEFT_X] & 0xFFu) |
                                              (button[CELL_PAD_BTN_OFFSET_ANALOG_LEFT_Y] & 0xFFu) << 8 |
                                              (button[CELL_PAD_BTN_OFFSET_ANALOG_RIGHT_X] & 0xFFu) << 16 |
                                              (button[CELL_PAD_BTN_OFFSET_ANALOG_RIGHT_Y] & 0xFFu) << 24));
        return 1;
    }
    /* Back in the game: what is still held was for the camera. */
    if (until_released && b) return 1;
    until_released = 0;
    return 0;
}

static float stick(int shift)
{
    const float v = ((float)((s_sticks >> shift) & 0xFF) - 128.0f) / 127.0f;
    const float a = fabsf(v);
    if (a < 0.2f) return 0.0f;
    const float k = (a > 1.0f ? 1.0f : a) - 0.2f;
    return (v < 0.0f ? -1.0f : 1.0f) * k * k / 0.64f;
}

/* The camera's axes: right, up and where it looks. */
static void axes(float right[3], float up[3], float ahead[3])
{
    const float cy = cosf(s_yaw), sy = sinf(s_yaw), cp = cosf(s_pitch), sp = sinf(s_pitch), cr = cosf(s_roll), sr = sinf(s_roll);
    const float a[3] = { sy * cp, sp, cy * cp }, r[3] = { -cy, 0.0f, sy };
    const float u[3] = { r[1] * a[2] - r[2] * a[1], r[2] * a[0] - r[0] * a[2], r[0] * a[1] - r[1] * a[0] };
    for (int i = 0; i < 3; i++) {
        ahead[i] = a[i];
        right[i] = r[i] * cr + u[i] * sr;
        up[i] = u[i] * cr - r[i] * sr;
    }
}

static void move_camera(void)
{
    const ULONGLONG now = GetTickCount64();
    float dt = (float)(now - s_moved) * 0.001f;
    s_moved = now;
    if (dt > 0.1f) dt = 0.1f;
    const LONG b = s_buttons;
    s_yaw -= stick(16) * PHOTO_TURN * s_zoom * dt;
    s_pitch -= stick(24) * PHOTO_TURN * s_zoom * dt;
    if (s_pitch > 1.5f) s_pitch = 1.5f;
    if (s_pitch < -1.5f) s_pitch = -1.5f;
    if (b & B_LEFT) s_roll -= 0.6f * dt;
    if (b & B_RIGHT) s_roll += 0.6f * dt;
    if (b & B_UP) s_zoom *= 1.0f - 0.9f * dt;
    if (b & B_DOWN) s_zoom *= 1.0f + 0.9f * dt;
    s_zoom = s_zoom < 0.2f ? 0.2f : s_zoom > 1.6f ? 1.6f : s_zoom;

    float right[3], up[3], ahead[3];
    axes(right, up, ahead);
    const float step = PHOTO_SPEED * ((b & B_R1) ? PHOTO_FAST : 1.0f) * dt;
    const float rise = (b & B_R2 ? 1.0f : 0.0f) - (b & B_L2 ? 1.0f : 0.0f);
    for (int i = 0; i < 3; i++) s_pos[i] += (right[i] * stick(0) - ahead[i] * stick(8)) * step;
    s_pos[1] += rise * step;
    float far2 = 0.0f;
    for (int i = 0; i < 3; i++) far2 += (s_pos[i] - s_home[i]) * (s_pos[i] - s_home[i]);
    if (far2 > s_reach * s_reach) {
        const float k = s_reach / sqrtf(far2);
        for (int i = 0; i < 3; i++) s_pos[i] = s_home[i] + (s_pos[i] - s_home[i]) * k;
    }
}

static void leave(void)
{
    InterlockedExchange(&s_on, 0);
    if (read_f(TIME_SCALE) == 0.0f) write_f(TIME_SCALE, s_scale);
    s_placed = 0;
    s_zoom = 1.0f;
}

/* The world stands still while the menu over the game is up (game_menu.cpp), in play and alone. */
static void menu_step(void)
{
    static int held;
    static float own;
    const int hold = gowa_menu_open() && !s_on && !s_off && !vm_read32(PAUSED) && gowa_in_play();
    const float scale = read_f(TIME_SCALE);
    if (hold) {
        if (!held) own = 1.0f;
        if (scale != 0.0f) own = scale;
        write_f(TIME_SCALE, 0.0f);
    } else if (held && !s_on && scale == 0.0f) {
        write_f(TIME_SCALE, own);
    }
    held = hold;
}

/* func_002D0258: once a frame, before the steps of the time groups. */
extern "C" void gowa_photo_step(ppu_context*, uint32_t)
{
    menu_step();
    if (!s_enabled && !s_on) return;
    const int asked = InterlockedExchange(&s_want, 0) != 0;
    if (s_on) {
        if (asked || s_off || !s_enabled || vm_read32(PAUSED) || !gowa_in_play()) {
            leave();
            rsx_d3d12_backend_toast("Photo camera off");
            return;
        }
        if (s_placed) move_camera();
    } else if (asked && !s_off) {
        if (vm_read32(PAUSED) || !gowa_in_play() || !gowa_hero_position(s_home)) return;
        s_moved = GetTickCount64();
        s_sticks = (LONG)0x80808080;
        s_buttons = 0;
        s_scale = 1.0f;
        InterlockedExchange(&s_on, 1);
        rsx_d3d12_backend_toast("Photo camera: F8 or R3 goes back");
    } else {
        return;
    }
    const float scale = read_f(TIME_SCALE);
    if (scale != 0.0f) s_scale = scale;
    write_f(TIME_SCALE, 0.0f);
}

/* graphics.skip_hidden. The view in play goes on from frame to frame or it cuts: the meshes left out by their last counts go by that
 * (cellGcm_zpass_hidden). Not in play, a cinematic for one, there is no word of it, and nothing is left out. */
extern "C" void cellGcm_zpass_view(int cut);
static void tell_view(uint32_t cam)
{
    static struct { uint32_t cam; float back[3], pos[3]; } seen[4];
    static int next, s_skip_hidden = -1;
    if (s_skip_hidden < 0) s_skip_hidden = ps3_settings_bool("graphics", "skip_hidden", "GOWA_SKIP_HIDDEN", 0);
    if (!s_skip_hidden || !gowa_in_play()) return;
    float back[3], pos[3];
    for (int i = 0; i < 3; i++) {
        back[i] = read_f(cam + 0x170 + 4 * i);
        pos[i] = read_f(cam + 0x180 + 4 * i);
    }
    int k = 0, cut = 1;
    while (k < 4 && seen[k].cam != cam) k++;
    if (k < 4) {
        float turn = 0.0f, way = 0.0f;
        for (int i = 0; i < 3; i++) {
            turn += back[i] * seen[k].back[i];
            way += (pos[i] - seen[k].pos[i]) * (pos[i] - seen[k].pos[i]);
        }
        cut = !(turn > 0.99f && way < 2.25f);   /* 8 degrees, 1.5 m */
    } else {
        k = next;
        next = (next + 1) & 3;
        seen[k].cam = cam;
    }
    for (int i = 0; i < 3; i++) { seen[k].back[i] = back[i]; seen[k].pos[i] = pos[i]; }
    cellGcm_zpass_view(cut);
}

/* func_003B0F60: r31 the camera, r26 the same for its first eye; v28 to v30 hold the rows of its axes. */
extern "C" void gowa_photo_place(ppu_context* ctx, uint32_t)
{
    const uint32_t cam = (uint32_t)ctx->gpr[31];
    if ((uint32_t)ctx->gpr[26] != cam || !gowa_is_play_camera(cam)) return;
    if (!s_on) {
        tell_view(cam);
        return;
    }
    float w[16];
    if (!s_placed) {   /* from where the title's own camera is */
        for (int i = 0; i < 16; i++) w[i] = read_f(cam + 0x150 + 4 * i);
        s_yaw = atan2f(-w[8], -w[10]);
        s_pitch = asinf(w[9] < -1.0f ? 1.0f : w[9] > 1.0f ? -1.0f : -w[9]);
        s_roll = 0.0f;
        float r[3], u[3], a[3];
        axes(r, u, a);
        s_roll = atan2f(w[0] * u[0] + w[1] * u[1] + w[2] * u[2], w[0] * r[0] + w[1] * r[1] + w[2] * r[2]);
        float far2 = 0.0f;
        for (int i = 0; i < 3; i++) {
            s_pos[i] = w[12 + i];
            far2 += (s_pos[i] - s_home[i]) * (s_pos[i] - s_home[i]);
        }
        s_reach = sqrtf(far2) > PHOTO_REACH ? sqrtf(far2) : PHOTO_REACH;
        s_placed = 1;
    }
    axes(w, w + 4, w + 8);
    for (int i = 0; i < 3; i++) { w[8 + i] = -w[8 + i]; w[12 + i] = s_pos[i]; }
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 3; c++) write_f(cam + 0x150 + 16 * r + 4 * c, w[4 * r + c]);
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) write_f(cam + 0x10 + 16 * r + 4 * c, w[4 * c + r]);
    for (int c = 0; c < 3; c++)
        write_f(cam + 0x40 + 4 * c, -(w[12] * w[4 * c] + w[13] * w[4 * c + 1] + w[14] * w[4 * c + 2]));
    for (int r = 0; r < 3; r++) vm_raw_ld16(&ctx->vr[28 + r], cam + 0x150 + 16 * r);
}

extern "C" float gowa_photo_zoom(void) { return s_on ? s_zoom : 1.0f; }

/* Not with other players: the world does not stop for them. */
extern "C" void gowa_photo_off(void) { InterlockedExchange(&s_off, 1); }

extern "C" int gowa_photo_on(void) { return s_on; }

extern "C" void gowa_photo_changed(void) { s_enabled = ps3_settings_bool("graphics", "photo_camera", NULL, 0); }

extern "C" void gowa_photo_start(void)
{
    s_enabled = ps3_settings_bool("graphics", "photo_camera", "GOWA_PHOTO_CAMERA", 0);
    if (s_enabled) fprintf(stderr, "[gowa] photo camera: F8, or R3 held\n");
}
