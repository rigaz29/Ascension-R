/*
 * A model's second copy, left out by its occlusion counts (docs/notes/2026-12-21-late-occlusion-copies.md).
 *
 * A job with descriptor word 22 set reads an RSX report (16 bytes: time stamp, count, 0) first and draws nothing when
 * the count is 0. The count is in the report by then on the console; here it comes a frame or two later, and the
 * report reads "visible" until it does. For most jobs that only costs some drawing. It shows in the Sparta illusion
 * (chapter 16): the title has two whole copies of Kratos in one place, the second in the glow of the restore
 * material, and the second's counts are all 0. Drawn every time, it made him white.
 *
 * A lit job whose output has attribute 20 (the restore and decay materials) hands its report over with the
 * mesh's vertex stream and what the stream holds, the same for the copies (cellGcm_zpass_expect). The report reads 0
 * only when this copy's last counts were 0 and another copy's were not, or when that was so 30 times before and this
 * copy was not seen since (docs/notes/2026-12-22-white-kratos-unlocked.md). Everything else keeps "visible".
 *
 * Kratos's eyes hang on a bone and are not skinned. What is not skinned is often a thing that stands in many places,
 * so it is not matched with others of its shape: it is left out only as a part of a copy that is known, by where its
 * stream lies (gcm_zx_in_layer; docs/notes/2026-12-24-light-shafts-and-eyes.md).
 *
 * GOWA_EDGE_COPY=0: off.
 */
#include "spu_context.h"
#include "spu_edge_job.h"
#include <stdlib.h>
#include <string.h>

static inline uint32_t ec_be32(const uint8_t* p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return __builtin_bswap32(v);
}

static int ec_attr20(const uint8_t* f, uint32_t size)
{
    for (uint32_t i = 0, o = 8; i < f[0] && o + 8 <= size; i++, o += 8)
        if (f[o + 3] == 20) return 1;
    return 0;
}

/* The stream's size and its first 512 bytes. Never 0. */
static uint32_t ec_shape(const uint8_t* p, uint32_t size)
{
    uint64_t h = size;
    for (uint32_t i = 0; i + 8 <= size && i < 512; i += 8) {
        uint64_t v;
        memcpy(&v, p + i, 8);
        h = (h ^ v) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 32;
    }
    return (uint32_t)h ? (uint32_t)h : 1u;
}

void edge_copy_job(const spu_context* ctx)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("GOWA_EDGE_COPY"); on = !(e && e[0] == '0'); }
    if (!on) return;
    const uint8_t* const ls = ctx->ls;
    const uint32_t kind = ec_be32(ls + 0xC00 + 4 * 19), report = ec_be32(ls + 0xC00 + 4 * 22) & ~15u;
    if (!report || (kind != 0x3204520C && kind != 0x3200520C)) return;            /* no report, not lit */
    /* The input set where the job takes it from, slot by slot: ej_read turns these jobs' segment header down. */
    uint32_t a = ec_be32(ls + 0x10918) == 0x11000 ? 0x1D000 : 0x11000, stream = 0;
    const uint8_t* const lst = ls + a + 0xC000 - 176;                             /* 22 of size, address */
    const uint32_t vtx = ec_be32(lst + 8 * 11 + 4), bytes = ec_be32(lst + 8 * 11) & 0x7FFFFFFF;
    const int skinned = (ec_be32(lst + 8 * 6) & 0x7FFFFFFF) != 0;
    if (!vtx) return;
    uint32_t size = 0;
    for (int i = 0; i <= 16; i++) {                                               /* to the output's format */
        a += (size + 15) & ~15u;
        size = ec_be32(lst + 8 * i) & 0x7FFFFFFF;
        if (size > 0x4000) return;
        if (i == 11) stream = a;
    }
    if (size < 16 || a + size > 0x29000 || !ec_attr20(ls + a, size)) return;
    uint32_t shape = ec_shape(ls + stream, bytes);
    if (!skinned) shape = (shape ^ vtx * 2654435761u) | 1u;                       /* its own: no other has it */
    cellGcm_zpass_expect(report, vtx, shape);
}
