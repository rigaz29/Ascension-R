/*
 * Ascension-R -- the light shafts' brightness, from the counts of their own source (issue #99)
 *
 * The title draws a light shaft (fxGodRays) as bright as its source is seen: each frame func_0036C3C0 draws a square of
 * 64 x 64 at the source, counted by an occlusion report, and two frames later func_0036BA40 takes the count from the
 * same report (0x0036C014) and puts its low half at +0x10 of the shaft. 4096 is all of the square; at 0 the shaft is not
 * drawn.
 *
 * On the console the count is there after two frames. Here it often is not, and the report reads 0xFFFF then, "seen"
 * (cellGcmSys.c): the shaft was drawn at its full brightness whatever hid the source, and went out for a frame whenever
 * a count of 0 did come in time. So the counts are kept by shaft as they come (cellGcm_zpass_watch), and the title gets
 * the last one. A shaft that has none yet stays dark for RAY_WAIT frames at most, and is taken for seen after that.
 */
#include "ppu_recomp.h"
#include <stdint.h>

extern "C" void cellGcm_zpass_watch(uint32_t report_ea, uint32_t key);
extern "C" int cellGcm_zpass_watched(uint32_t key, uint32_t* count);

static const uint32_t RAY_WAIT = 30;

/* A light (its id at +0x40, and +0x44) in one of the views. Not 0. */
static uint32_t ray_key(uint32_t light, uint32_t view)
{
    const uint32_t k = vm_read32(light + 0x40) * 2654435761u ^ (vm_read32(light + 0x44) >> 16) * 65599u ^ (view & 0xFFu) << 24;
    return k ? k : 1u;
}

/* 0x0036C7F8: the square is drawn, r3 its report, r26 the shaft (+0x12 the view, +0x18 the light). 0x0036C014: r3 the
 * count just read, r18 the light, the low byte of r21 the view. */
extern "C" void gowa_ray_seen(ppu_context* ctx, uint32_t addr)
{
    if (addr == 0x0036C7F8u) {
        const uint32_t ray = (uint32_t)ctx->gpr[26];
        cellGcm_zpass_watch((uint32_t)ctx->gpr[3], ray_key(vm_read32(ray + 0x18), vm_read32(ray + 0x10)));
        return;
    }
    static uint32_t s_key[16], s_waits[16];
    const uint32_t key = ray_key((uint32_t)ctx->gpr[18], (uint32_t)ctx->gpr[21]), i = key >> 28;
    uint32_t count = 0;
    const int has = cellGcm_zpass_watched(key, &count);
    if (has) {
        ctx->gpr[3] = count > 0xFFFFu ? 0xFFFFu : count;
        s_waits[i] = 0;
        return;
    }
    if (s_key[i] != key) {
        s_key[i] = key;
        s_waits[i] = 0;
    }
    ctx->gpr[3] = ++s_waits[i] > RAY_WAIT ? 0xFFFFu : 0u;
}
