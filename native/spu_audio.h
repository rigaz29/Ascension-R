/*
 * What the native routines of the audio mixer share (spu_audio_mp3.c, spu_audio_mix.c): the job
 * modules of SPURS workload 7. GOWA_AUDIO_NATIVE=0 leaves all of them to the lifted code;
 * GOWA_EDGE_VERIFY=1 checks every call against it (spu_edge_verify.h).
 */
#ifndef GOWA_SPU_AUDIO_H
#define GOWA_SPU_AUDIO_H

#include "spu_context.h"
#include "spu_helpers.h"
#include "spu_edge_simd.h"
#include "spu_edge_verify.h"
#include <stdlib.h>
#include <string.h>

#if defined(__AVX2__) && defined(__FMA__)

static int au_on(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("GOWA_AUDIO_NATIVE"); on = !e || atoi(e) != 0; }
    return on;
}

/* The float passes run without a check in every operation. An overflow or an operand with exponent 255
 * (a number to the SPU, not to the host) shows in MXCSR's flags or as a result out of range, and the
 * lifted code then does the call; nothing may have been stored by then. */
EC_INL int au_flags(unsigned csr)
{
    const unsigned fl = ec_fl_read();
    ec_fl_set(csr);
    return (fl & EC_FLAGS_BAD) != 0;
}

static int au_apart(uint32_t a0, uint32_t a1, uint32_t b0, uint32_t b1) { return a1 <= b0 || b1 <= a0; }

/* the quadwords at a and b, their words in host order (rev: and in reverse) */
EC_INL __m256 au_ld2(const uint8_t* a, const uint8_t* b, __m256i order)
{
    const __m256i v = _mm256_inserti128_si256(_mm256_castsi128_si256(_mm_loadu_si128((const __m128i*)a)),
                                              _mm_loadu_si128((const __m128i*)b), 1);
    return _mm256_castsi256_ps(_mm256_shuffle_epi8(v, order));
}

/* 0 when a lane is not below FLT_MAX in magnitude */
EC_INL __m256i au_fin(__m256 v)
{
    return _mm256_cmpgt_epi32(_mm256_set1_epi32(0x7F7FFFFF),
                              _mm256_and_si256(_mm256_castps_si256(v), _mm256_set1_epi32(0x7FFFFFFF)));
}

EC_INL uint32_t au_get32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
EC_INL void au_put32(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
EC_INL int au_get16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return (int16_t)__builtin_bswap16(v); }

/* the +0 rule for a stored result */
EC_INL __m256i au_bytes(__m256 v)
{
    return _mm256_shuffle_epi8(_mm256_castps_si256(ec_pz(v)), _mm256_setr_epi8(
        3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12));
}
EC_INL __m256i au_ld8i(const uint8_t* p)
{
    return _mm256_shuffle_epi8(_mm256_loadu_si256((const __m256i*)p), _mm256_setr_epi8(
        3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12));
}
EC_INL __m256 au_ld8(const uint8_t* p) { return _mm256_castsi256_ps(au_ld8i(p)); }
/* A routine at the entry of a lifted function (scripts/spu_native_hooks.json); 0 leaves the call to
 * the lifted code. mod: the module, addr: the function, native: the routine. */
#define AU_HOOK(mod, addr, native, ...)                                                          \
    void mod##_spu_func_000##addr(spu_context* ctx);                                             \
    int gowa_audio_##addr(spu_context* ctx);                                                     \
    static edge_vstat s_v_##addr = { .name = "audio 0x" #addr, __VA_ARGS__ };                    \
    static SPU_THREAD_LOCAL spu_context* t_##addr;                                               \
    int gowa_audio_##addr(spu_context* ctx)                                                      \
    {                                                                                            \
        if (!au_on() || t_##addr == ctx) return 0;                                               \
        if (edge_verify_on())                                                                    \
            return edge_verify(ctx, &s_v_##addr, native, mod##_spu_func_000##addr, &t_##addr);   \
        return native(ctx);                                                                      \
    }
#else
#define AU_HOOK(mod, addr, native, ...)                                                          \
    int gowa_audio_##addr(spu_context* ctx);                                                     \
    int gowa_audio_##addr(spu_context* ctx) { (void)ctx; return 0; }
#endif

#endif
