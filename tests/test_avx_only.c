/* port/kit/avx_only.h's stand-ins against the CPU's own AVX2 and FMA3 instructions, on random and hard operands.
 * Built with -mavx2 -mfma, and once more with -DAVX_ONLY_TOWARD_ZERO, whose fused forms are for that rounding alone. */
#define AVX_ONLY_NO_NAMES
#include "avx_only.h"
#include <stdio.h>
#include <stdlib.h>

static uint64_t seed = 88172645463325252ull;
static uint64_t rnd(void)
{
    seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17;
    return seed * 2685821657736338717ull;
}

/* Each check has its line in the table by its place in the code. */
static struct { const char* name; long wrong; } s_row[128];
static int s_rows;
#define SAME(what, got, want) do {                                                             \
        static int row = -1;                                                                   \
        if (row < 0) { row = s_rows++; s_row[row].name = what; }                               \
        __typeof__(want) g_ = (got), w_ = (want);                                              \
        if (memcmp(&g_, &w_, sizeof g_)) s_row[row].wrong++;                                   \
    } while (0)
#define TWO(n) SAME(#n, p_mm256_##n(a, b), _mm256_##n(a, b))
#define BY(n, k) SAME(#n, p_mm256_##n(a, k), _mm256_##n(a, k))

__attribute__((unused)) static __m256i ints(void)
{
    uint64_t v[4];
    for (int i = 0; i < 4; i++) v[i] = rnd();
    return _mm256_loadu_si256((__m256i*)v);
}
/* near: exponents close to each other, so sums cancel and round; else any, denormals, inf and NaN too */
static float single(int near)
{
    const uint64_t r = rnd();
    const uint32_t e = near ? 115 + (r >> 40) % 24 : (r >> 40) % 256;
    uint32_t u = ((uint32_t)r & 0x807FFFFF) | e << 23;
    if (r >> 61 == 1) u &= 0xFFFFF000;   /* few bits set: ties */
    if (r >> 61 == 2) u &= 0xFF800000;
    float f;
    memcpy(&f, &u, 4);
    return f;
}
__attribute__((unused)) static double dbl(int kind)
{
    if (kind == 0) return single(1);
    const uint64_t e = kind == 1 ? 963 + rnd() % 120 : kind == 2 ? rnd() % 2048 : rnd() % 2 ? rnd() % 60 : 480 + rnd() % 100;
    uint64_t u = (rnd() & 0x800FFFFFFFFFFFFFull) | e << 52;
    const unsigned k = rnd() % 8;
    if (k == 1) u &= ~0xFFFFFFFull;
    if (k == 2) u &= ~0xFFFFFFFFFFFFFull;
    double d;
    memcpy(&d, &u, 8);
    return d;
}
/* A sum just beside the middle of two neighbours: rounded twice, it is taken for the middle. The product is
 * 2^h * (1 - 2^-46) (or 2^-104), and 2^h is half the last place of z, down among the denormals too. */
static void single_tie(float* x, float* y, float* z, int low)
{
    const uint64_t r = rnd();
    const int e = (int)(low ? r % 2 : r % 60), h = (e ? e : 1) - 151;   /* z's exponent field, and half its last place */
    const uint32_t u = ((uint32_t)(r >> 8) & 0x807FFFFF) | (uint32_t)e << 23;
    memcpy(z, &u, 4);
    *x = ldexpf(1.0f + 0x1p-23f, h / 2);
    *y = ldexpf(r >> 63 ? 1.0f - 0x1p-23f : -(1.0f - 0x1p-23f), h - h / 2);
}
__attribute__((unused)) static void double_tie(double* x, double* y, double* z)
{
    const uint64_t r = rnd();
    if (r >> 62) {
        const int e = (int)(r % 4 ? 900 + r % 200 : r % 300), h = (e ? e : 1) - 1076;
        const uint64_t u = (rnd() & 0x800FFFFFFFFFFFFFull) | (uint64_t)e << 52;
        memcpy(z, &u, 8);
        *x = ldexp(1.0 + 0x1p-52, h / 2);
        *y = ldexp(r >> 61 & 1 ? 1.0 - 0x1p-52 : -(1.0 - 0x1p-52), h - h / 2);
    } else {   /* the product is the middle itself, and z what is far below it */
        *x = (double)((1u << 27) - 1 - 2 * (r % 1000));
        *y = (double)((1u << 27) - 1 - 2 * (r >> 20) % 1000);
        *z = ldexp(r >> 40 & 1 ? 1.0 : -1.0, -(int)(r >> 41 & 127));
    }
}
/* every NaN as one: the callers make their own of it */
static __m256 one_nan(__m256 v) { return _mm256_blendv_ps(v, _mm256_set1_ps(1e30f), _mm256_cmp_ps(v, v, _CMP_UNORD_Q)); }

int main(void)
{
    for (long it = 0; it < 6000000; it++) {
#ifndef AVX_ONLY_TOWARD_ZERO
        const __m256i a = ints(), c = ints();
        __m256i b = ints();
        if (it & 1) b = _mm256_blendv_epi8(a, b, c);
        TWO(and_si256); TWO(or_si256); TWO(xor_si256); TWO(andnot_si256);
        TWO(add_epi32); TWO(sub_epi32); TWO(add_epi64); TWO(sub_epi64); TWO(mullo_epi32); TWO(mul_epu32); TWO(max_epu32);
        TWO(min_epu32); TWO(packs_epi32); SAME("abs_epi32", p_mm256_abs_epi32(a), _mm256_abs_epi32(a)); BY(srai_epi32, 11);
        BY(permute4x64_epi64, 0xD8); BY(permute4x64_epi64, 0x1B);
        TWO(cmpeq_epi8); TWO(cmpeq_epi32); TWO(cmpeq_epi64); TWO(cmpgt_epi32); TWO(cmpgt_epi64); TWO(shuffle_epi8);
        TWO(unpacklo_epi32); TWO(unpackhi_epi32); TWO(unpacklo_epi64); TWO(unpackhi_epi64);
        BY(slli_epi16, 3); BY(srli_epi16, 4); BY(slli_epi32, 5); BY(srli_epi32, 9); BY(slli_epi64, 29); BY(srli_epi64, 52);
        BY(slli_si256, 4); BY(srli_si256, 12); BY(shuffle_epi32, 0x4E); BY(extracti128_si256, 1);
        SAME("sll_epi32", p_mm256_sll_epi32(a, _mm_cvtsi32_si128(it % 40)), _mm256_sll_epi32(a, _mm_cvtsi32_si128(it % 40)));
        SAME("srl_epi32", p_mm256_srl_epi32(a, _mm_cvtsi32_si128(it % 40)), _mm256_srl_epi32(a, _mm_cvtsi32_si128(it % 40)));
        SAME("alignr_epi8", p_mm256_alignr_epi8(a, b, 4), _mm256_alignr_epi8(a, b, 4));
        SAME("blend_epi32", p_mm256_blend_epi32(a, b, 0x5A), _mm256_blend_epi32(a, b, 0x5A));
        SAME("blend_epi32, 128", p_mm_blend_epi32(PLO(a), PLO(b), 0x6), _mm_blend_epi32(PLO(a), PLO(b), 0x6));
        SAME("blendv_epi8", p_mm256_blendv_epi8(a, b, c), _mm256_blendv_epi8(a, b, c));
        SAME("movemask_epi8", p_mm256_movemask_epi8(a), _mm256_movemask_epi8(a));
        SAME("permute2x128", p_mm256_permute2x128_si256(a, b, 0x21), _mm256_permute2x128_si256(a, b, 0x21));
        SAME("inserti128", p_mm256_inserti128_si256(a, PLO(b), 1), _mm256_inserti128_si256(a, PLO(b), 1));
        SAME("broadcastsi128", p_mm256_broadcastsi128_si256(PLO(a)), _mm256_broadcastsi128_si256(PLO(a)));
        SAME("permutevar8x32", p_mm256_permutevar8x32_epi32(a, b), _mm256_permutevar8x32_epi32(a, b));
        SAME("cvtepu16_epi32", p_mm256_cvtepu16_epi32(PLO(a)), _mm256_cvtepu16_epi32(PLO(a)));
        SAME("cvtepu32_epi64", p_mm256_cvtepu32_epi64(PLO(a)), _mm256_cvtepu32_epi64(PLO(a)));
        const __m256i n = it % 7 ? _mm256_and_si256(b, _mm256_set1_epi32(0x3F)) : b;
        SAME("sllv_epi32", p_mm256_sllv_epi32(a, n), _mm256_sllv_epi32(a, n));
        SAME("srlv_epi32", p_mm256_srlv_epi32(a, n), _mm256_srlv_epi32(a, n));
        SAME("srav_epi32", p_mm256_srav_epi32(a, n), _mm256_srav_epi32(a, n));
        static int table[256];
        if (!table[1]) for (int i = 0; i < 256; i++) table[i] = (int)rnd();
        const __m256i at = _mm256_and_si256(a, _mm256_set1_epi32(0xFF));
        SAME("i32gather_epi32", p_mm256_i32gather_epi32(table, at, 4), _mm256_i32gather_epi32(table, at, 4));

        const int kind = it % 4;
        double p = dbl(kind), q = dbl(kind);
        double r = dbl(it % 3 ? kind : 2);
        if (it % 5 == 0) r = -(p * q);
        if (it % 17 == 0) r = 0;
        if (it % 11 == 0) double_tie(&p, &q, &r);
        const double got = p_fma(p, q, r), all = p_fma_any(p, q, r);
        const double want = _mm_cvtsd_f64(_mm_fmadd_sd(_mm_set_sd(p), _mm_set_sd(q), _mm_set_sd(r)));
        SAME("fma", want != want && got != got ? 0.0 : got, want != want ? 0.0 : want);
        SAME("fma, any", want != want && all != all ? 0.0 : all, want != want ? 0.0 : want);
#endif
        float x[8], y[8], z[8];
        const int near = it % 3 == 0;
        for (int i = 0; i < 8; i++) {
            x[i] = single(near); y[i] = single(near); z[i] = single(near);
            if (it % 5 == 0) z[i] = -(x[i] * y[i]);
            if (it % 11 == 0) single_tie(&x[i], &y[i], &z[i], it % 2);   /* all its lanes low: one other is enough to have all done again */
        }
        const __m256 X = _mm256_loadu_ps(x), Y = _mm256_loadu_ps(y), Z = _mm256_loadu_ps(z);
#ifdef AVX_ONLY_TOWARD_ZERO
        _mm_setcsr(0xFFC0u);   /* the SPU code's: toward zero, FTZ and DAZ */
        __asm__ volatile("" ::: "memory");
#endif
        SAME("fmadd_ps", one_nan(p_mm256_fmadd_ps(X, Y, Z)), one_nan(_mm256_fmadd_ps(X, Y, Z)));
        SAME("fmsub_ps", one_nan(p_mm256_fmsub_ps(X, Y, Z)), one_nan(_mm256_fmsub_ps(X, Y, Z)));
        const float s1 = p_fmaf(x[0], y[0], z[0]), s2 = _mm_cvtss_f32(_mm_fmadd_ss(_mm_set_ss(x[0]), _mm_set_ss(y[0]), _mm_set_ss(z[0])));
        SAME("fmaf", s1 != s1 && s2 != s2 ? 0.0f : s1, s2 != s2 ? 0.0f : s2);
        SAME("fnmadd_ps", one_nan(p_mm256_fnmadd_ps(X, Y, Z)), one_nan(_mm256_fnmadd_ps(X, Y, Z)));
#ifdef AVX_ONLY_TOWARD_ZERO
        const __m256d dx = _mm256_cvtps_pd(_mm256_castps256_ps128(X)), dy = _mm256_cvtps_pd(_mm256_castps256_ps128(Y));
        const __m256d dz = _mm256_cvtps_pd(_mm256_castps256_ps128(Z)), f = _mm256_fmadd_pd(dx, dy, dz);
        const __m256d num = _mm256_cmp_pd(f, f, _CMP_ORD_Q);
        const double pq = (double)x[1] * y[1], r = z[1], d1 = p_fma(1.0, pq, r);
        const double d2 = _mm_cvtsd_f64(_mm_fmadd_sd(_mm_set_sd(1.0), _mm_set_sd(pq), _mm_set_sd(r)));
        SAME("fma, 1.0", d1 != d1 && d2 != d2 ? 0.0 : d1, d2 != d2 ? 0.0 : d2);
        SAME("fmadd_pd", _mm256_and_pd(p_mm256_fmadd_pd(dx, dy, dz), num), _mm256_and_pd(f, num));
#endif
    }
    int bad = 0;
    for (int i = 0; i < s_rows; i++)
        if (s_row[i].wrong) { bad++; printf("%s: %ld wrong\n", s_row[i].name, s_row[i].wrong); }
    printf("%d of %d the same\n", s_rows - bad, s_rows);
    return bad != 0;
}
