/*
 * Ascension-R -- the launcher's cheats. [cheats] damage_taken and damage_dealt scale what a hit takes,
 * 0 taken being infinite health and "kill" dealt one hit kill. max_orbs, infinite_magic,
 * infinite_rage and infinite_jumps: the meters of red orbs (tPowerUpMeter), magic
 * (tMagicMeterPlayer), items (tItemMeter) and rage (tRageMeter), and the flag of the jump in the air.
 * auto_qte: the button prompts won by themselves, the way the game's own Archimedes' Treatise does it (issue #96).
 * unlock_all: what beating the game opens, open from the start. beyond_titan: Titan made harder, 1 to 3.
 *
 * A creature keeps its health at +0x214 and its maximum at +0x218, and all its damage goes through
 * func_00087440 (r3 the creature, f1 the damage, negative to heal). What one creature does to
 * another comes from func_00156680 and func_00154460, both with the attacker in r31 at that call.
 * scripts/ppu_hooks.json has the lift call the functions here before those instructions.
 *
 * What a creature is shows in its controller, at +0x1304: goPlayer for Kratos, goAI for enemies,
 * goPassiveAI and goNeoIO for the level's props, which a script may need alive (health 10000 and
 * 1 in the first fight).
 *
 * Multiplayer: the hooks are the engine's, so they would work in a match against other players too.
 * Once the game goes online for multiplayer (online.cpp's gowa_sam_ssl, at its matchmaker's
 * connect) every cheat is off for the rest of the session: gowa_cheats_off. The next start reads the
 * settings again.
 */
#include "ppu_recomp.h"
#include "ps3emu/ps3_settings.h"
#include "camera.h"
#include "rsx_d3d12_backend.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static const uint32_t GO_PLAYER = 0x006925D0, GO_PASSIVE_AI = 0x0069EA78, GO_NEO_IO = 0x0069E920;
static const uint32_t CREATURE_HEALTH = 0x214, CREATURE_MAX_HEALTH = 0x218, CREATURE_CONTROLLER = 0x1304;

static double s_taken = 1.0;   /* what a hit on Kratos takes, of what it would */
static double s_dealt = 1.0;   /* what his hits on enemies take; below 0, all their health */
static int s_max_orbs, s_infinite_magic, s_infinite_rage, s_infinite_jumps;
static int s_auto_qte;
static int s_unlock_all;
static int s_beyond_titan;     /* 0, or how far past Titan, 1 to 3 */
static double s_orbs_gain = 1.0;   /* what red orbs Kratos picks up count for, of what they would (issue #49) */
static volatile LONG s_off;    /* gowa_cheats_off: none from now on, whatever the settings say */

/* Objects live on the title's heap. Anything else in an attacker's register is not a creature. */
static int on_heap(uint64_t addr)
{
    return addr >= 0x70000000u && addr < 0x80000000u;
}

/* The vtable of a creature's controller, 0 if it has none. */
static uint32_t controller_class(uint64_t creature)
{
    if (!on_heap(creature)) return 0;
    const uint32_t controller = vm_read32(creature + CREATURE_CONTROLLER);
    return on_heap(controller) ? vm_read32(controller) : 0;
}

/* Kratos or somebody who fights: not a door, a chest or another thing the levels move, which are creatures too. */
extern "C" int gowa_fighter(uint32_t creature)
{
    const uint32_t cls = controller_class(creature);
    return cls && cls != GO_PASSIVE_AI && cls != GO_NEO_IO;
}

static double read_float(uint64_t addr)
{
    const uint32_t u = vm_read32(addr);
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}


/* Where Kratos is, for the foot of the stats panel. In a level two of the title's globals point at his creature, whose
 * world matrix ends in his position at +0x40. Between levels they may point at nothing: only memory that is there is read. */
static const uint32_t PLAYER_GLOBALS[] = { 0x009BC3D0, 0x009C1830 };
static const uint32_t CREATURE_POSITION = 0x40;

/* Not VirtualQuery: it goes through the whole region after the address, half a millisecond in the guest's heap, and
 * gowa_in_play asks for each camera of a frame. */
static int is_there(uint32_t addr, uint32_t bytes)
{
    const uint64_t end = (uint64_t)addr + bytes;
    for (uint64_t at = addr; at < end; at = (at | 0xFFFu) + 1u) {
        uint8_t v;
        SIZE_T n = 0;
        if (!ReadProcessMemory(GetCurrentProcess(), vm_base + at, &v, 1, &n) || n != 1) return 0;
    }
    return 1;
}

extern "C" uint32_t gowa_hero(void)
{
    for (uint32_t g : PLAYER_GLOBALS) {
        if (!is_there(g, 4)) continue;
        const uint32_t p = vm_read32(g);
        if (!on_heap(p) || !is_there(p, CREATURE_CONTROLLER + 4)) continue;
        const uint32_t controller = vm_read32(p + CREATURE_CONTROLLER);
        if (!on_heap(controller) || !is_there(controller, 4) || vm_read32(controller) != GO_PLAYER) continue;
        return p;
    }
    return 0;
}

extern "C" int gowa_hero_position(float at[3])
{
    const uint32_t p = gowa_hero();
    if (!p) return 0;
    for (int i = 0; i < 3; i++) at[i] = (float)read_float(p + CREATURE_POSITION + 4 * i);
    return 1;
}

static int position_line(char* out, int max)
{
    float at[3];
    if (!gowa_hero_position(at)) return snprintf(out, (size_t)max, "X -   Y -   Z -");
    return snprintf(out, (size_t)max, "X %.1f   Y %.1f   Z %.1f", at[0], at[1], at[2]);
}

/* The items won for beating the game each have a byte from 0x8DD3E0 on, set by func_0009EE58 from the ones that are
 * on. This one is Archimedes' Treatise's, "wins all Context Sensitive Attacks": SCR_TimedPress and SCR_RepeatPress
 * read it as they wait for the button, SCR_MashModifier through func_002A1660. The game clears it at a level's start,
 * so gowa_cheats_frame puts it back. Once the Treatise is won, func_0009EE58 also writes it every frame, as off in a
 * plain New Game: gowa_cheat_unlock keeps it from that one (issue #134). */
static const uint32_t AUTO_QTE = 0x008DD3F6;

/* A harder Titan. What a difficulty changes is a row of numbers in the title's tuning data, 36 bytes for each of the four,
 * which its code multiplies with (docs/notes/2027-01-01-difficulty.md). Titan's row gets its own numbers times these; the
 * waits between the enemies' attacks are 0 there already. No other difficulty reads that row, and multiplayer plays Normal's. */
static const uint32_t TUNING = 0x0083AC2C, DIFFICULTIES = 0x184, DIFFICULTY_ROW = 36, TITAN = 3;
static const struct { int sub; uint32_t at; float times[3]; } k_beyond[] = {
    { 1, 0x00, { 1.0f, 0.8f, 2.0f / 3.0f } },      /* what Kratos's hits take: 0.75 there */
    { 1, 0x04, { 1.5f, 2.0f, 3.0f } },             /* what hits on him take: 5 */
    { 1, 0x18, { 0.8f, 0.4f, 0.0f } },             /* the health, magic and rage orbs he gets: 0.25 */
    { 1, 0x1C, { 0.8f, 0.4f, 0.0f } },
    { 1, 0x20, { 0.8f, 0.4f, 0.0f } },
    { 1, 0x24, { 1.0f, 0.8f, 2.0f / 3.0f } },      /* red orbs: 0.75 */
    { 0, 0x10, { 1.0f, 4.0f / 3.0f, 5.0f / 3.0f } },   /* how many enemies go for him at once: 3 */
    { 0, 0x14, { 1.0f, 4.0f / 3.0f, 5.0f / 3.0f } },   /* and how many of their attacks may run, of two kinds: 3 */
    { 0, 0x18, { 1.0f, 4.0f / 3.0f, 5.0f / 3.0f } },
};
enum { BEYOND_N = sizeof k_beyond / sizeof k_beyond[0] };

static uint32_t float_bits(float f)
{
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    return u;
}

static void beyond_titan(void)
{
    static uint32_t s_row, s_own[BEYOND_N], s_put[BEYOND_N];   /* the row the numbers went into, the title's and ours */
    static int s_level;
    if (!s_beyond_titan && !s_level) return;
    const uint32_t tuning = vm_read32(TUNING);
    uint32_t row = 0, sub = 0;
    if (on_heap(tuning) && is_there(tuning + DIFFICULTIES, 8) && vm_read32(tuning + DIFFICULTIES + 4) == TITAN + 1) {
        row = vm_read32(tuning + DIFFICULTIES) + TITAN * DIFFICULTY_ROW;
        if (on_heap(row) && is_there(row, DIFFICULTY_ROW)) sub = vm_read32(row);
    }
    if (!on_heap(sub) || !is_there(sub, 40)) return;           /* not loaded yet */
    /* Each number by itself: one that is not what was put there is the title's own, loaded again, and the title may be
     * halfway through loading them. */
    const int same = row == s_row && s_level;
    uint32_t own[BEYOND_N];
    float f[BEYOND_N];
    for (int i = 0; i < BEYOND_N; i++) {
        const uint32_t now = vm_read32((k_beyond[i].sub ? sub : row) + k_beyond[i].at);
        own[i] = same && now == s_put[i] ? s_own[i] : now;
        memcpy(&f[i], &own[i], sizeof f[i]);
        if (!(f[i] >= 0.0f && f[i] <= 100.0f)) return;         /* not the table */
    }
    for (int i = 0; i < BEYOND_N; i++) {
        const uint32_t at = (k_beyond[i].sub ? sub : row) + k_beyond[i].at;
        s_own[i] = own[i];
        s_put[i] = s_beyond_titan ? float_bits(f[i] * k_beyond[i].times[s_beyond_titan - 1]) : own[i];
        if (vm_read32(at) != s_put[i]) vm_write32(at, s_put[i]);
    }
    s_row = row;
    s_level = s_beyond_titan;
}

/* Once a vblank, from the main loop. */
extern "C" void gowa_cheats_frame(void)
{
    beyond_titan();
    if (s_auto_qte && !vm_read8(AUTO_QTE)) vm_write8(AUTO_QTE, 1);
}

extern "C" int gowa_cheats_locked(void) { return s_off != 0; }

/* Every cheat off until the game is started again (multiplayer: a fight against other players is a fair one). */
extern "C" void gowa_cheats_off(const char* why)
{
    gowa_photo_off();
    if (InterlockedExchange(&s_off, 1)) return;
    const int any = s_taken != 1.0 || s_dealt != 1.0 || s_max_orbs || s_infinite_magic || s_infinite_rage ||
                    s_infinite_jumps || s_auto_qte || s_unlock_all || s_beyond_titan || s_orbs_gain != 1.0;
    s_taken = s_dealt = s_orbs_gain = 1.0;
    s_max_orbs = s_infinite_magic = s_infinite_rage = s_infinite_jumps = s_unlock_all = s_beyond_titan = 0;
    if (s_auto_qte) {
        s_auto_qte = 0;
        vm_write8(AUTO_QTE, 0);
    }
    if (any) fprintf(stderr, "[cheats] off until the game is started again: %s\n", why);
}

extern "C" void gowa_cheats_apply(void)
{
    rsx_d3d12_backend_overlay_line(position_line);
    if (s_off) return;
    const double taken = atof(ps3_settings_str("cheats", "damage_taken", "GOWA_CHEAT_DAMAGE_TAKEN", "1"));
    s_taken = taken < 0.0 ? 0.0 : taken > 1.0 ? 1.0 : taken;
    const char* dealt = ps3_settings_str("cheats", "damage_dealt", "GOWA_CHEAT_DAMAGE_DEALT", "1");
    if (ps3_settings_ieq(dealt, "kill")) s_dealt = -1.0;
    else s_dealt = atof(dealt) < 1.0 ? 1.0 : atof(dealt) > 100.0 ? 100.0 : atof(dealt);
    s_max_orbs = ps3_settings_bool("cheats", "max_orbs", "GOWA_CHEAT_MAX_ORBS", 0);
    const double gain = atof(ps3_settings_str("cheats", "orbs_gain", "GOWA_CHEAT_ORBS_GAIN", "1"));
    s_orbs_gain = gain < 1.0 ? 1.0 : gain > 100.0 ? 100.0 : gain;
    s_infinite_magic = ps3_settings_bool("cheats", "infinite_magic", "GOWA_CHEAT_INFINITE_MAGIC", 0);
    s_infinite_rage = ps3_settings_bool("cheats", "infinite_rage", "GOWA_CHEAT_INFINITE_RAGE", 0);
    s_infinite_jumps = ps3_settings_bool("cheats", "infinite_jumps", "GOWA_CHEAT_INFINITE_JUMPS", 0);
    const int qte = ps3_settings_bool("cheats", "auto_qte", "GOWA_CHEAT_AUTO_QTE", 0);
    const int undo = s_auto_qte && !qte;   /* turned off in the menu over the game */
    s_auto_qte = qte;
    if (undo) vm_write8(AUTO_QTE, 0);
    s_unlock_all = ps3_settings_bool("cheats", "unlock_all", "GOWA_CHEAT_UNLOCK_ALL", 0);
    const int beyond = atoi(ps3_settings_str("cheats", "beyond_titan", "GOWA_CHEAT_BEYOND_TITAN", "0"));   /* "off": 0 */
    s_beyond_titan = beyond < 0 ? 0 : beyond > 3 ? 3 : beyond;
    if (s_taken == 0.0) fprintf(stderr, "[cheats] infinite health\n");
    else if (s_taken != 1.0) fprintf(stderr, "[cheats] damage to Kratos x%.2f\n", s_taken);
    if (s_dealt < 0.0) fprintf(stderr, "[cheats] one hit kill\n");
    else if (s_dealt != 1.0) fprintf(stderr, "[cheats] Kratos's damage x%.2f\n", s_dealt);
    if (s_infinite_rage) fprintf(stderr, "[cheats] infinite rage\n");
    if (s_max_orbs) fprintf(stderr, "[cheats] max red orbs\n");
    else if (s_orbs_gain != 1.0) fprintf(stderr, "[cheats] red orbs picked up x%g\n", s_orbs_gain);
    if (s_infinite_magic) fprintf(stderr, "[cheats] infinite magic and items\n");
    if (s_infinite_jumps) fprintf(stderr, "[cheats] infinite double jumps\n");
    if (s_auto_qte) fprintf(stderr, "[cheats] automatic button prompts\n");
    if (s_unlock_all) fprintf(stderr, "[cheats] what beating the game opens is open\n");
    if (s_beyond_titan) fprintf(stderr, "[cheats] harder than Titan: level %d\n", s_beyond_titan);
}

extern "C" void gowa_cheat_damage(ppu_context* ctx, uint32_t)
{
    if (s_taken != 1.0 && ctx->fpr[1] > 0.0 && controller_class(ctx->gpr[3]) == GO_PLAYER) ctx->fpr[1] *= s_taken;
}

extern "C" void gowa_cheat_hit(ppu_context* ctx, uint32_t)
{
    const uint64_t victim = ctx->gpr[3];
    if (s_dealt == 1.0 || ctx->fpr[1] <= 0.0 || controller_class(ctx->gpr[31]) != GO_PLAYER) return;
    const uint32_t cls = controller_class(victim);
    if (!cls || cls == GO_PLAYER || cls == GO_PASSIVE_AI || cls == GO_NEO_IO) return;
    if (s_dealt < 0.0) ctx->fpr[1] = read_float(victim + CREATURE_HEALTH) + read_float(victim + CREATURE_MAX_HEALTH) + 1.0;
    else ctx->fpr[1] *= s_dealt;
}

/* A meter setting its value, with the value in f31 and in f1 the maximum it is about to be clamped
 * to: the maximum goes in. Every set fills it, the one at a level's start included. */
extern "C" void gowa_cheat_orbs(ppu_context* ctx, uint32_t)
{
    if (s_max_orbs) ctx->fpr[31] = ctx->fpr[1];
}

/* A meter adding to its value (func_005AC070, any meter: get, add, set through its vtable), just before the add:
 * r3 the meter, f1 its value now, f31 what comes in. Red orbs picked up come here (7.5, 1.5 or 2 a time in the
 * first fight); a level's start and a loaded profile set the meter straight (func_00247F20 from 0x5AC484 and 0xA2720),
 * not through this add, so what a save holds is never multiplied. The red orbs' meter is the one whose set,
 * vtable +0x0C, is func_00247F20; only what comes in is scaled, never what is spent. */
extern "C" void gowa_cheat_orb_gain(ppu_context* ctx, uint32_t)
{
    if (s_orbs_gain == 1.0 || ctx->fpr[31] <= 0.0 || !on_heap(ctx->gpr[3])) return;
    const uint32_t vt = vm_read32(ctx->gpr[3]);
    if (!vt || vt >= 0x10000000u) return;
    const uint32_t opd = vm_read32(vt + 0x0C);
    if (!opd || opd >= 0x10000000u || vm_read32(opd) != 0x00247F20u) return;
    ctx->fpr[31] *= s_orbs_gain;
}

extern "C" void gowa_cheat_magic(ppu_context* ctx, uint32_t)
{
    if (s_infinite_magic) ctx->fpr[31] = ctx->fpr[1];
}

extern "C" void gowa_cheat_rage(ppu_context* ctx, uint32_t)
{
    if (s_infinite_rage) ctx->fpr[31] = ctx->fpr[1];
}

/* The test of the jump in the air already had: the flags word read into a register, its bit 0x4
 * cleared there for Kratos, so the game never sees it set. The word itself is left alone. */
extern "C" void gowa_cheat_jump(ppu_context* ctx, uint32_t addr)
{
    if (!s_infinite_jumps) return;
    const int flags = addr == 0x000B62DCu ? 4 : 3;
    const int creature = addr == 0x00270F6Cu ? 23 : 31;
    if (controller_class(ctx->gpr[creature]) != GO_PLAYER) return;
    ctx->gpr[flags] &= ~(uint64_t)4u;
}

/* What beating the game opens. The game keeps two words of it in its system save: at 0x861E78 a bit for each difficulty
 * beaten, 0 to 3, and at 0x861E80 one for each artefact, 0 to 10. The words stay as they are: only the answers to the
 * menus' questions and to the artefacts' effects change, so the save never holds the cheat and turning it off takes it
 * all back. Three readers are left with the true words: the save itself, func_000A1908 as an artefact is picked up (it
 * skips one that is had, and the trophy for all of them comes from there) and the end of the game, which asks whether
 * it was beaten before. */
extern "C" void gowa_cheat_unlock(ppu_context* ctx, uint32_t addr)
{
    if (s_auto_qte && addr == 0x0009EECCu) {   /* not had, so its byte is left as gowa_cheats_frame sets it */
        ctx->gpr[5] = (ctx->gpr[5] | (s_unlock_all ? 0x7FFu : 0u)) & ~0x80ull;
        return;
    }
    if (!s_unlock_all) return;
    switch (addr) {
    case 0x0022A668u: ctx->gpr[4] |= 0xF; break;      /* the scripts' "treasure": the difficulties beaten */
    case 0x0022A6BCu: ctx->gpr[3] = 3; break;         /* "difficultyBeaten": the hardest one, -1 for none */
    case 0x005AA618u: ctx->gpr[5] |= 0x7FF; break;    /* "urnsAcquired": the artefacts had */
    case 0x0009EECCu: ctx->gpr[5] |= 0x7FF; break;    /* the same, as the ones that are on take effect */
    }
}
