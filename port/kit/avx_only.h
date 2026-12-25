/*
 * Ascension-R -- the lifted code on a CPU with AVX but without AVX2 and FMA3 (Intel's 2nd and 3rd generation, AMD FX)
 *
 * The SPU helpers, the native EDGE routines and the lifted PPU code are written for AVX2 and FMA3. For a CPU without them
 * gowa.py (module_flags, --cpu avx) builds the same sources with -mavx and this header forced in first: each intrinsic
 * they use that AVX does not have gets a stand-in with the same result, bit for bit (tests/test_avx_only.py). The sources
 * do not know: __AVX2__ and __FMA__ are defined, and so the same paths are compiled.
 *
 * An intrinsic with no stand-in here does not compile under -mavx, so none is missed.
 *
 * AVX_ONLY_TOWARD_ZERO: the lifted SPU code, which runs with MXCSR at round toward zero.
 * docs/notes/2026-12-23-avx-only.md
 */
#pragma once
#include <immintrin.h>
#include <math.h>
#if defined(__cplusplus) && __has_include(<cmath>)
#include <cmath>    /* before fma has another name here */
#endif
#include <stdint.h>
#include <string.h>

#define PI_ static inline __attribute__((always_inline, unused))
#define PLO(v) _mm256_castsi256_si128(v)
#define PHI(v) _mm256_extractf128_si256(v, 1)
#define PJ(l, h) _mm256_insertf128_si256(_mm256_castsi128_si256(l), (h), 1)
#define P2(n, f) PI_ __m256i p_mm256_##n(__m256i a, __m256i b) { return PJ(f(PLO(a), PLO(b)), f(PHI(a), PHI(b))); }
#define PB(n, f) PI_ __m256i p_mm256_##n(__m256i a, __m256i b) { return _mm256_castps_si256(f(_mm256_castsi256_ps(a), _mm256_castsi256_ps(b))); }
PB(and_si256, _mm256_and_ps) PB(or_si256, _mm256_or_ps) PB(xor_si256, _mm256_xor_ps) PB(andnot_si256, _mm256_andnot_ps)
P2(add_epi32, _mm_add_epi32) P2(sub_epi32, _mm_sub_epi32) P2(add_epi64, _mm_add_epi64) P2(sub_epi64, _mm_sub_epi64)
P2(cmpeq_epi8, _mm_cmpeq_epi8) P2(cmpeq_epi32, _mm_cmpeq_epi32) P2(cmpeq_epi64, _mm_cmpeq_epi64)
P2(cmpgt_epi32, _mm_cmpgt_epi32) P2(cmpgt_epi64, _mm_cmpgt_epi64) P2(shuffle_epi8, _mm_shuffle_epi8)
P2(max_epu32, _mm_max_epu32) P2(min_epu32, _mm_min_epu32) P2(packs_epi32, _mm_packs_epi32)
P2(mullo_epi32, _mm_mullo_epi32) P2(mul_epu32, _mm_mul_epu32)
PB(unpacklo_epi32, _mm256_unpacklo_ps) PB(unpackhi_epi32, _mm256_unpackhi_ps)
P2(unpacklo_epi64, _mm_unpacklo_epi64) P2(unpackhi_epi64, _mm_unpackhi_epi64)
PI_ __m256i p_mm256_blendv_epi8(__m256i a, __m256i b, __m256i m) { return PJ(_mm_blendv_epi8(PLO(a), PLO(b), PLO(m)), _mm_blendv_epi8(PHI(a), PHI(b), PHI(m))); }
PI_ __m256i p_mm256_abs_epi32(__m256i a) { return PJ(_mm_abs_epi32(PLO(a)), _mm_abs_epi32(PHI(a))); }
PI_ int p_mm256_movemask_epi8(__m256i a)
{
    return (int)((unsigned)_mm_movemask_epi8(PLO(a)) | ((unsigned)_mm_movemask_epi8(PHI(a)) << 16));
}
PI_ __m256i p_mm256_sll_epi32(__m256i a, __m128i n) { return PJ(_mm_sll_epi32(PLO(a), n), _mm_sll_epi32(PHI(a), n)); }
PI_ __m256i p_mm256_srl_epi32(__m256i a, __m128i n) { return PJ(_mm_srl_epi32(PLO(a), n), _mm_srl_epi32(PHI(a), n)); }
PI_ __m256i p_mm256_slli_epi16(__m256i a, int n) { return PJ(_mm_slli_epi16(PLO(a), n), _mm_slli_epi16(PHI(a), n)); }
PI_ __m256i p_mm256_srli_epi16(__m256i a, int n) { return PJ(_mm_srli_epi16(PLO(a), n), _mm_srli_epi16(PHI(a), n)); }
PI_ __m256i p_mm256_slli_epi32(__m256i a, int n) { return PJ(_mm_slli_epi32(PLO(a), n), _mm_slli_epi32(PHI(a), n)); }
PI_ __m256i p_mm256_srli_epi32(__m256i a, int n) { return PJ(_mm_srli_epi32(PLO(a), n), _mm_srli_epi32(PHI(a), n)); }
PI_ __m256i p_mm256_srai_epi32(__m256i a, int n) { return PJ(_mm_srai_epi32(PLO(a), n), _mm_srai_epi32(PHI(a), n)); }
PI_ __m256i p_mm256_slli_epi64(__m256i a, int n) { return PJ(_mm_slli_epi64(PLO(a), n), _mm_slli_epi64(PHI(a), n)); }
PI_ __m256i p_mm256_srli_epi64(__m256i a, int n) { return PJ(_mm_srli_epi64(PLO(a), n), _mm_srli_epi64(PHI(a), n)); }
#define p_mm256_slli_si256(a, n) __extension__({ const __m256i a_ = (a); PJ(_mm_slli_si128(PLO(a_), n), _mm_slli_si128(PHI(a_), n)); })
#define p_mm256_srli_si256(a, n) __extension__({ const __m256i a_ = (a); PJ(_mm_srli_si128(PLO(a_), n), _mm_srli_si128(PHI(a_), n)); })
#define p_mm256_alignr_epi8(a, b, n) __extension__({ const __m256i a_ = (a), b_ = (b); PJ(_mm_alignr_epi8(PLO(a_), PLO(b_), n), _mm_alignr_epi8(PHI(a_), PHI(b_), n)); })
#define p_mm256_shuffle_epi32(a, n) _mm256_castps_si256(_mm256_permute_ps(_mm256_castsi256_ps(a), n))
#define p_mm256_blend_epi32(a, b, n) _mm256_castps_si256(_mm256_blend_ps(_mm256_castsi256_ps(a), _mm256_castsi256_ps(b), n))
#define p_mm_blend_epi32(a, b, n) _mm_castps_si128(_mm_blend_ps(_mm_castsi128_ps(a), _mm_castsi128_ps(b), n))
#define p_mm256_extracti128_si256(a, n) _mm256_extractf128_si256(a, n)
#define p_mm256_inserti128_si256(a, b, n) _mm256_insertf128_si256(a, b, n)
#define p_mm256_permute2x128_si256(a, b, n) _mm256_permute2f128_si256(a, b, n)
/* two quadwords from any: the pair of 64-bit lanes for each half, from the half or halves they lie in */
#define p_mm256_permute4x64_epi64(a, n) __extension__({ const __m256d a_ = _mm256_castsi256_pd(a); \
    const __m256d l_ = _mm256_permute2f128_pd(a_, a_, 0x00), h_ = _mm256_permute2f128_pd(a_, a_, 0x11); \
    _mm256_castpd_si256(_mm256_blend_pd(_mm256_permute_pd(l_, ((n) & 1) | (((n) >> 1) & 2) | (((n) >> 2) & 4) | (((n) >> 3) & 8)), \
                                        _mm256_permute_pd(h_, ((n) & 1) | (((n) >> 1) & 2) | (((n) >> 2) & 4) | (((n) >> 3) & 8)), \
                                        (((n) >> 1) & 1) | (((n) >> 2) & 2) | (((n) >> 3) & 4) | (((n) >> 4) & 8))); })
#define p_mm256_broadcastsi128_si256(a) __extension__({ const __m128i a_ = (a); PJ(a_, a_); })
PI_ __m256i p_mm256_cvtepu16_epi32(__m128i a) { return PJ(_mm_cvtepu16_epi32(a), _mm_cvtepu16_epi32(_mm_srli_si128(a, 8))); }
PI_ __m256i p_mm256_cvtepu32_epi64(__m128i a) { return PJ(_mm_cvtepu32_epi64(a), _mm_cvtepu32_epi64(_mm_srli_si128(a, 8))); }
/* any lane from any: permutevar8x32 by vpermilps on both halves of the vector, chosen by the index's bit 2 */
PI_ __m256 p_mm256_permutevar8x32_ps(__m256 a, __m256i ix)
{
    const __m256 lo = _mm256_permute2f128_ps(a, a, 0x00), hi = _mm256_permute2f128_ps(a, a, 0x11);
    return _mm256_blendv_ps(_mm256_permutevar_ps(lo, ix), _mm256_permutevar_ps(hi, ix), _mm256_castsi256_ps(p_mm256_slli_epi32(ix, 29)));
}
PI_ __m256i p_mm256_permutevar8x32_epi32(__m256i a, __m256i ix) { return _mm256_castps_si256(p_mm256_permutevar8x32_ps(_mm256_castsi256_ps(a), ix)); }
/* a lane shifted by its own count: left as a multiplication by 2^n, right one lane at a time */
PI_ __m128i p_mm_sllv_epi32(__m128i a, __m128i n)
{
    const __m128i ok = _mm_cmpeq_epi32(_mm_min_epu32(n, _mm_set1_epi32(31)), n);
    const __m128 p = _mm_castsi128_ps(_mm_add_epi32(_mm_slli_epi32(_mm_and_si128(n, _mm_set1_epi32(31)), 23), _mm_set1_epi32(0x3F800000)));
    /* 2^31 is out of cvttps's range and gives 0x80000000, which is 2^31 */
    return _mm_and_si128(_mm_mullo_epi32(a, _mm_cvttps_epi32(p)), ok);
}
#define PSV(n, op) PI_ __m128i p_mm_##n(__m128i a, __m128i c) { \
    const __m128i z = _mm_setzero_si128(); \
    const __m128i c0 = _mm_unpacklo_epi32(c, z), c2 = _mm_unpackhi_epi32(c, z); \
    const __m128i r0 = op(a, c0), r1 = op(a, _mm_srli_si128(c0, 8)), r2 = op(a, c2), r3 = op(a, _mm_srli_si128(c2, 8)); \
    return _mm_blend_epi16(_mm_blend_epi16(r0, r1, 0x0C), _mm_blend_epi16(r2, r3, 0xC0), 0xF0); }
PSV(srlv_epi32, _mm_srl_epi32) PSV(srav_epi32, _mm_sra_epi32)
P2(sllv_epi32, p_mm_sllv_epi32) P2(srlv_epi32, p_mm_srlv_epi32) P2(srav_epi32, p_mm_srav_epi32)
PI_ __m256i p_gather(const int* b, __m256i ix, int scale)
{
    int32_t i[8]; int32_t r[8]; _mm256_storeu_si256((__m256i*)i, ix);
    for (int k = 0; k < 8; k++) memcpy(&r[k], (const char*)b + (int64_t)i[k] * scale, 4);
    return _mm256_loadu_si256((const __m256i*)r);
}
#define p_mm256_i32gather_epi32(b, ix, s) p_gather((const int*)(b), ix, s)

/* a * b + c rounded once. The product of two singles is exact in double. Toward zero, the sum cut at 53 bits and then at
 * 24 is the sum cut at 24. To nearest, rounding twice goes wrong only where the first result is halfway between two
 * singles, or is below their normal range: those lanes are done again with the first rounding to odd. */
PI_ double p_odd(double z, double lost)   /* z, rounded to nearest with `lost` left over, as rounded to odd */
{
    uint64_t u;
    memcpy(&u, &z, 8);
    if (lost != 0 && !(u & 1)) u += (lost > 0) == (z > 0) ? 1 : (uint64_t)-1;
    memcpy(&z, &u, 8);
    return z;
}
__attribute__((noinline, cold, unused)) static __m128 p_fmadd_ps_again(__m128 a, __m128 b, __m128 c)
{
    float x[4], y[4], z[4];
    _mm_storeu_ps(x, a); _mm_storeu_ps(y, b); _mm_storeu_ps(z, c);
    for (int i = 0; i < 4; i++) {
        const double p = (double)x[i] * y[i], q = z[i], s = p + q, t = s - p;
        x[i] = (float)(s - s == 0 ? p_odd(s, (p - (s - t)) + (q - t)) : s);
    }
    return _mm_loadu_ps(x);
}
PI_ __m128 p_mm_fmadd_ps(__m128 a, __m128 b, __m128 c)
{
    const __m256d s = _mm256_add_pd(_mm256_mul_pd(_mm256_cvtps_pd(a), _mm256_cvtps_pd(b)), _mm256_cvtps_pd(c));
#ifndef AVX_ONLY_TOWARD_ZERO
    const __m128 s0 = _mm_castpd_ps(_mm256_castpd256_pd128(s)), s1 = _mm_castpd_ps(_mm256_extractf128_pd(s, 1));
    const __m128i lo = _mm_castps_si128(_mm_shuffle_ps(s0, s1, 0x88)), hi = _mm_castps_si128(_mm_shuffle_ps(s0, s1, 0xDD));
    const __m128i half = _mm_cmpeq_epi32(_mm_and_si128(lo, _mm_set1_epi32(0x1FFFFFFF)), _mm_set1_epi32(0x10000000));
    const __m128i e = _mm_and_si128(hi, _mm_set1_epi32(0x7FF00000));   /* 0x381: a single's lowest normal exponent */
    const __m128i low = _mm_and_si128(_mm_cmpgt_epi32(_mm_set1_epi32(0x38100000), e), _mm_cmpgt_epi32(e, _mm_setzero_si128()));
    const __m128i again = _mm_or_si128(half, low);
    if (__builtin_expect(!_mm_testz_si128(again, again), 0)) return p_fmadd_ps_again(a, b, c);
#endif
    return _mm256_cvtpd_ps(s);
}
PI_ __m128 p_mm_fmsub_ps(__m128 a, __m128 b, __m128 c) { return p_mm_fmadd_ps(a, b, _mm_xor_ps(c, _mm_set1_ps(-0.0f))); }
PI_ __m128 p_mm_fnmadd_ps(__m128 a, __m128 b, __m128 c) { return p_mm_fmadd_ps(_mm_xor_ps(a, _mm_set1_ps(-0.0f)), b, c); }
PI_ __m256 p_mm256_fmadd_ps(__m256 a, __m256 b, __m256 c)
{
    return _mm256_insertf128_ps(_mm256_castps128_ps256(
        p_mm_fmadd_ps(_mm256_castps256_ps128(a), _mm256_castps256_ps128(b), _mm256_castps256_ps128(c))),
        p_mm_fmadd_ps(_mm256_extractf128_ps(a, 1), _mm256_extractf128_ps(b, 1), _mm256_extractf128_ps(c, 1)), 1);
}
PI_ __m256 p_mm256_fmsub_ps(__m256 a, __m256 b, __m256 c) { return p_mm256_fmadd_ps(a, b, _mm256_xor_ps(c, _mm256_set1_ps(-0.0f))); }
PI_ __m256 p_mm256_fnmadd_ps(__m256 a, __m256 b, __m256 c) { return p_mm256_fmadd_ps(_mm256_xor_ps(a, _mm256_set1_ps(-0.0f)), b, c); }
PI_ float p_fmaf(float a, float b, float c) { return _mm_cvtss_f32(p_mm_fmadd_ps(_mm_set_ss(a), _mm_set_ss(b), _mm_set_ss(c))); }
/* Only spu_helpers.h's redo has it, on singles widened to double: the product is exact. */
PI_ __m256d p_mm256_fmadd_pd(__m256d a, __m256d b, __m256d c) { return _mm256_add_pd(_mm256_mul_pd(a, b), c); }

/* fma(), for the PPU's fmadd family, to nearest. In whole numbers, for any operands. */
__attribute__((noinline, cold, unused)) static double p_fma_any(double a, double b, double c)
{
    const uint64_t F = 0xFFFFFFFFFFFFFull;
    uint64_t u[3];
    memcpy(&u[0], &a, 8); memcpy(&u[1], &b, 8); memcpy(&u[2], &c, 8);
    int e[3];
    uint64_t m[3];
    for (int i = 0; i < 3; i++) {
        e[i] = (int)(u[i] >> 52) & 0x7FF;
        if (e[i] == 0x7FF) {   /* inf or NaN: nothing is rounded. A finite product too large for a double is not inf */
            if (i == 2 && c == c) return c;
            return a * b + c;
        }
        m[i] = (u[i] & F) | (e[i] ? F + 1 : 0);
        if (!e[i]) e[i] = 1;
    }
    if (!m[0] || !m[1]) return a * b + c;   /* the product is exact */
    if (!m[2]) return a * b;                /* + c would lose the sign of a product rounded to -0 */
    unsigned __int128 p = (unsigned __int128)m[0] * m[1], q = m[2];
    int ep = e[0] + e[1] - 1075, eq = e[2];   /* value = p * 2^(ep - 1075) */
    unsigned sp = (unsigned)((u[0] ^ u[1]) >> 63), sq = (unsigned)(u[2] >> 63);
#define TOP(v) ((uint64_t)((v) >> 64) ? 127 - __builtin_clzll((uint64_t)((v) >> 64)) : 63 - __builtin_clzll((uint64_t)(v)))
    int k = 125 - TOP(p); p <<= k; ep -= k;   /* both with their top bit at 125 */
    k = 125 - TOP(q); q <<= k; eq -= k;
    if (eq > ep || (eq == ep && q > p)) {
        const unsigned __int128 t = p; p = q; q = t;
        const int te = ep; ep = eq; eq = te;
        const unsigned ts = sp; sp = sq; sq = ts;
    }
    k = ep - eq;   /* the smaller one moved down to it, what falls off kept in the last bit */
    if (k > 126) q = 1;
    else if (k) q = (q >> k) | ((q << (128 - k)) != 0);
    p = sp == sq ? p + q : p - q;
    if (!p) return 0.0;
    int cut = TOP(p) - 52;                /* the bits below a double's last one */
    if (ep + cut < 1) cut = 1 - ep;       /* a denormal's last one is higher up */
    if (cut > 127) return sp ? -0.0 : 0.0;
    uint64_t r;
    if (cut <= 0) {
        r = (uint64_t)(p << -cut);
    } else {
        const unsigned __int128 rest = p & (((unsigned __int128)1 << cut) - 1), half = (unsigned __int128)1 << (cut - 1);
        r = (uint64_t)(p >> cut);
        r += rest > half || (rest == half && (r & 1));
    }
#undef TOP
    /* r carries into the exponent by itself, a denormal's into the first normal one's too */
    const int er = ep + cut;
    r = er > 2046 ? 0x7FFull << 52 : r + ((uint64_t)(er - 1) << 52);
    if (r > 0x7FFull << 52) r = 0x7FFull << 52;
    r |= (uint64_t)sp << 63;
    memcpy(&a, &r, 8);
    return a;
}
/* The usual operands: Boldo and Melquiond, "Emulation of a FMA and correctly rounded sums" (2008): the exact product and
 * the sums as pairs of doubles, the low part rounded to odd. Exponents far from both ends, so nothing in it is lost.
 * spu_helpers.h also has fma(1.0, b, c), toward zero: one sum, right in any rounding. */
PI_ double p_fma(double a, double b, double c)
{
    if (__builtin_constant_p(a == 1.0) && a == 1.0) return b + c;
    uint64_t ua, ub, uc;
    memcpy(&ua, &a, 8); memcpy(&ub, &b, 8); memcpy(&uc, &c, 8);
    const unsigned ea = (unsigned)(ua >> 52) & 0x7FF, eb = (unsigned)(ub >> 52) & 0x7FF, ec = (unsigned)(uc >> 52) & 0x7FF;
    if (__builtin_expect(ea - 623u > 800u || eb - 623u > 800u || ec - 300u > 1446u, 0)) return p_fma_any(a, b, c);
    const double split = 134217729.0, p = a * b;
    const double ta = split * a, ah = ta - (ta - a), al = a - ah, tb = split * b, bh = tb - (tb - b), bl = b - bh;
    const double pe = ((ah * bh - p) + ah * bl + al * bh) + al * bl;              /* a * b = p + pe */
    const double t = c + pe, tt = t - c, te = (c - (t - tt)) + (pe - tt);         /* c + pe = t + te */
    const double v = p + t, vv = v - p, ve = (p - (v - vv)) + (t - vv);           /* p + t = v + ve */
    const double z = te + ve, zz = z - te;
    return v + p_odd(z, (te - (z - zz)) + (ve - zz));
}

#ifndef AVX_ONLY_NO_NAMES   /* the test compares the stand-ins with the CPU's own */
#ifndef __AVX2__
#define __AVX2__ 1
#endif
#ifndef __FMA__
#define __FMA__ 1
#endif
#undef _mm256_abs_epi32
#define _mm256_abs_epi32 p_mm256_abs_epi32
#undef _mm256_add_epi32
#define _mm256_add_epi32 p_mm256_add_epi32
#undef _mm256_add_epi64
#define _mm256_add_epi64 p_mm256_add_epi64
#undef _mm256_alignr_epi8
#define _mm256_alignr_epi8 p_mm256_alignr_epi8
#undef _mm256_and_si256
#define _mm256_and_si256 p_mm256_and_si256
#undef _mm256_andnot_si256
#define _mm256_andnot_si256 p_mm256_andnot_si256
#undef _mm_blend_epi32
#define _mm_blend_epi32 p_mm_blend_epi32
#undef _mm256_blend_epi32
#define _mm256_blend_epi32 p_mm256_blend_epi32
#undef _mm256_blendv_epi8
#define _mm256_blendv_epi8 p_mm256_blendv_epi8
#undef _mm256_broadcastsi128_si256
#define _mm256_broadcastsi128_si256 p_mm256_broadcastsi128_si256
#undef _mm256_cmpeq_epi32
#define _mm256_cmpeq_epi32 p_mm256_cmpeq_epi32
#undef _mm256_cmpeq_epi64
#define _mm256_cmpeq_epi64 p_mm256_cmpeq_epi64
#undef _mm256_cmpeq_epi8
#define _mm256_cmpeq_epi8 p_mm256_cmpeq_epi8
#undef _mm256_cmpgt_epi32
#define _mm256_cmpgt_epi32 p_mm256_cmpgt_epi32
#undef _mm256_cmpgt_epi64
#define _mm256_cmpgt_epi64 p_mm256_cmpgt_epi64
#undef _mm256_cvtepu16_epi32
#define _mm256_cvtepu16_epi32 p_mm256_cvtepu16_epi32
#undef _mm256_cvtepu32_epi64
#define _mm256_cvtepu32_epi64 p_mm256_cvtepu32_epi64
#undef _mm256_extracti128_si256
#define _mm256_extracti128_si256 p_mm256_extracti128_si256
#undef _mm256_fmadd_pd
#define _mm256_fmadd_pd p_mm256_fmadd_pd
#undef _mm256_fmadd_ps
#define _mm256_fmadd_ps p_mm256_fmadd_ps
#undef _mm256_fmsub_ps
#define _mm256_fmsub_ps p_mm256_fmsub_ps
#undef _mm256_fnmadd_ps
#define _mm256_fnmadd_ps p_mm256_fnmadd_ps
#undef _mm256_i32gather_epi32
#define _mm256_i32gather_epi32 p_mm256_i32gather_epi32
#undef _mm256_inserti128_si256
#define _mm256_inserti128_si256 p_mm256_inserti128_si256
#undef _mm256_max_epu32
#define _mm256_max_epu32 p_mm256_max_epu32
#undef _mm256_min_epu32
#define _mm256_min_epu32 p_mm256_min_epu32
#undef _mm256_movemask_epi8
#define _mm256_movemask_epi8 p_mm256_movemask_epi8
#undef _mm256_mul_epu32
#define _mm256_mul_epu32 p_mm256_mul_epu32
#undef _mm256_mullo_epi32
#define _mm256_mullo_epi32 p_mm256_mullo_epi32
#undef _mm256_or_si256
#define _mm256_or_si256 p_mm256_or_si256
#undef _mm256_packs_epi32
#define _mm256_packs_epi32 p_mm256_packs_epi32
#undef _mm256_permute2x128_si256
#define _mm256_permute2x128_si256 p_mm256_permute2x128_si256
#undef _mm256_permute4x64_epi64
#define _mm256_permute4x64_epi64 p_mm256_permute4x64_epi64
#undef _mm256_permutevar8x32_epi32
#define _mm256_permutevar8x32_epi32 p_mm256_permutevar8x32_epi32
#undef _mm256_permutevar8x32_ps
#define _mm256_permutevar8x32_ps p_mm256_permutevar8x32_ps
#undef _mm256_shuffle_epi32
#define _mm256_shuffle_epi32 p_mm256_shuffle_epi32
#undef _mm256_shuffle_epi8
#define _mm256_shuffle_epi8 p_mm256_shuffle_epi8
#undef _mm256_sll_epi32
#define _mm256_sll_epi32 p_mm256_sll_epi32
#undef _mm256_slli_epi16
#define _mm256_slli_epi16 p_mm256_slli_epi16
#undef _mm256_slli_epi32
#define _mm256_slli_epi32 p_mm256_slli_epi32
#undef _mm256_slli_epi64
#define _mm256_slli_epi64 p_mm256_slli_epi64
#undef _mm256_slli_si256
#define _mm256_slli_si256 p_mm256_slli_si256
#undef _mm256_sllv_epi32
#define _mm256_sllv_epi32 p_mm256_sllv_epi32
#undef _mm256_srai_epi32
#define _mm256_srai_epi32 p_mm256_srai_epi32
#undef _mm256_srav_epi32
#define _mm256_srav_epi32 p_mm256_srav_epi32
#undef _mm256_srl_epi32
#define _mm256_srl_epi32 p_mm256_srl_epi32
#undef _mm256_srli_epi16
#define _mm256_srli_epi16 p_mm256_srli_epi16
#undef _mm256_srli_epi32
#define _mm256_srli_epi32 p_mm256_srli_epi32
#undef _mm256_srli_epi64
#define _mm256_srli_epi64 p_mm256_srli_epi64
#undef _mm256_srli_si256
#define _mm256_srli_si256 p_mm256_srli_si256
#undef _mm256_srlv_epi32
#define _mm256_srlv_epi32 p_mm256_srlv_epi32
#undef _mm256_sub_epi32
#define _mm256_sub_epi32 p_mm256_sub_epi32
#undef _mm256_sub_epi64
#define _mm256_sub_epi64 p_mm256_sub_epi64
#undef _mm256_unpackhi_epi32
#define _mm256_unpackhi_epi32 p_mm256_unpackhi_epi32
#undef _mm256_unpackhi_epi64
#define _mm256_unpackhi_epi64 p_mm256_unpackhi_epi64
#undef _mm256_unpacklo_epi32
#define _mm256_unpacklo_epi32 p_mm256_unpacklo_epi32
#undef _mm256_unpacklo_epi64
#define _mm256_unpacklo_epi64 p_mm256_unpacklo_epi64
#undef _mm256_xor_si256
#define _mm256_xor_si256 p_mm256_xor_si256
#undef _mm_fmadd_ps
#define _mm_fmadd_ps p_mm_fmadd_ps
#undef _mm_fmsub_ps
#define _mm_fmsub_ps p_mm_fmsub_ps
#undef _mm_fnmadd_ps
#define _mm_fnmadd_ps p_mm_fnmadd_ps
#undef _mm_sllv_epi32
#define _mm_sllv_epi32 p_mm_sllv_epi32
#undef _mm_srav_epi32
#define _mm_srav_epi32 p_mm_srav_epi32
#undef _mm_srlv_epi32
#define _mm_srlv_epi32 p_mm_srlv_epi32
#define fma p_fma
#define fmaf p_fmaf
#endif
