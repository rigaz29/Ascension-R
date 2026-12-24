/*
 * Ascension-R -- a level unloaded while Kratos still blends out of its last move (issues #101, #78)
 *
 * When a level goes, func_000A28C0 has each player let go of it: func_002A7F6C(move state, level) drops the animation
 * tracks whose data is the level's and answers 0 when it dropped any. The player's animations are then all stopped and
 * the move is reset, which gives the standing one.
 *
 * A move that has just started shares the player with the one before it for 0.2 s of game time, the old one's tracks
 * fading out. In the Sparta house at the end of The Fury Citadel the cinematic puts Kratos, unseen, in a move that
 * holds him where he is, and the level he came from goes a few frames later. With the blend over by then he stays. At
 * a high frame rate, or with a fast load, the door's move is still fading: the level takes it, the hold is stopped
 * with it, he stands with gravity on a floor that has just gone, and dies of the fall in the middle of the scene.
 *
 * So: when all the tracks that were fading in are still there after the level's have gone, the new move does not need
 * the level, and the answer becomes 1, the one of a blend that is over. The fading tracks go all the same.
 *
 * GOWA_KEEP_MOVE=0: the game's own way.
 */
#include "ppu_recomp.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_TRACKS = 64, BEFORE = 0x000A2954 };

/* The tracks fading in. The state's parts are a list from +0x40, linked at +4; a part's tracks a list from +0x14,
 * linked at +4, each with its fade, a weight per second, at +0x0C: above 0 in, below 0 out, 0 when it is over.
 * -1 when there are more than fit. */
static int fading_in(uint32_t state, uint32_t* out)
{
    int n = 0, steps = 0;
    for (uint32_t p = vm_read32(state + 0x40); p && p != state + 0x40; p = vm_read32(p)) {
        const uint32_t head = p - 4 + 0x14;
        for (uint32_t t = vm_read32(head); t && t != head; t = vm_read32(t)) {
            if (++steps > 4096) return -1;
            const uint32_t bits = vm_read32(t - 4 + 0x0C);
            float fade;
            memcpy(&fade, &bits, sizeof fade);
            if (!(fade > 0.0f)) continue;
            if (n == MAX_TRACKS) return -1;
            out[n++] = t;
        }
        if (++steps > 4096) return -1;
    }
    return n;
}

/* func_000A28C0, around its call of func_002A7F6C: before it r3 the move state, after it r3 the answer; r30 the
 * player. One thread, the game's main one, unloads levels. */
extern "C" void gowa_level_unload(ppu_context* ctx, uint32_t at)
{
    static uint32_t s_state, s_before[MAX_TRACKS];
    static int s_count, s_keep = -1;
    if (s_keep < 0) {
        const char* v = getenv("GOWA_KEEP_MOVE");
        s_keep = !(v && !strcmp(v, "0"));
    }
    if (!s_keep) return;
    if (at == BEFORE) {
        s_state = (uint32_t)ctx->gpr[3];
        s_count = s_state ? fading_in(s_state, s_before) : 0;
        return;
    }
    if ((uint32_t)ctx->gpr[3] || s_count <= 0) return;
    uint32_t now[MAX_TRACKS];
    const int n = fading_in(s_state, now);
    for (int i = 0; i < s_count; i++) {
        int found = 0;
        for (int j = 0; j < n && !found; j++) found = now[j] == s_before[i];
        if (!found) return;
    }
    ctx->gpr[3] = 1;
    fprintf(stderr, "[level] a level went while the player 0x%08X blended out of its move: the new move stays\n",
            (uint32_t)ctx->gpr[30]);
}
