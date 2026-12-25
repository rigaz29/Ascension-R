/*
 * General6's noise, 0x4930 of the job module a67e549fa0ab: four points in r3-r6 (x, y, z in words 0-2),
 * their values in the words of r3. Its jobs (entry 0x81E8) call it ~2,100 times each, 16 jobs a frame,
 * ~0.9 us a call as lifted (docs/notes/2026-11-05-general6-noise-review.md).
 *
 * It is Perlin's improved noise: a cell's eight corners hashed through the permutation at LS 0x8680 (512
 * words), a gradient each from 0x8580 (16 quadwords, words 0 or +-1: the tables below), the offsets'
 * products with them summed x, y, z, then lerped along x, y and z by 6t^5 - 15t^4 + 10t^3. noise4() does
 * the four points together, the operations in the lifted code's order, so the results are its results bit
 * for bit. In the first levels the record's scale (words 28-30) is zero and with it every point: that
 * returns 0 at once. In others, the Grotto for one, it is not
 * (docs/notes/2026-12-25-general6-noise-native.md). GOWA_G6_NOISE:
 *  - 1, the default in the game. The routine has a frame of its own and restores r80 and up, so only r3
 *    changes, and its frame stays unwritten: dead stack;
 *  - 2, the check, as GOWA_EDGE_VERIFY=1: the lifted routine runs and the results are compared;
 *  - 0: off. The default in a replay and a capture, whose strict compare sees the dead stack.
 * A coordinate at 2^31 or past it (the SPU's conversion saturates) leaves the call to the lifted code.
 *
 * The pixel loop around it, 0x63B4: a pass makes 4 pixels, 16 passes a cell of 64, 2 cells a row, rows
 * 1-15 of the job's tile. A pass adds four noise calls to each pixel's running sum, in the array at r125,
 * and makes the pixels at r100: three channels the cell's, in r127, and the fourth from the sum. The
 * noise's arguments are the pass's position times the 16 constants in r109-r124. With those zero and the
 * cell's sums zero, the sums stay zero and all of a cell's pixels are the same: the job makes 2,048 pixels
 * of which 32 differ. So the loop is left at its last pass, and at its exit, 0x6A90, that pass's 32 bytes
 * go to the passes left out. The position, in r82, r83, r85 and r88, stays where it was for that pass: it
 * only meets the zeros, and the loop's next entry reloads it. GOWA_G6_CELL:
 *  - 1, the default in the game;
 *  - 2, the check: every pass runs, and at the exit the cell is compared with its last pass and its sums
 *    with zero (GOWA_EDGE_NATIVE_STATS=1 prints the counts);
 *  - 0: off. The default in a replay and a capture, whose strict compare sees the registers and the dead
 *    stack.
 */
#include "spu_context.h"
#include "spu_helpers.h"
#include "spu_edge_simd.h"
#include "spu_edge_verify.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void jobmod_a67e549fa0ab_e41E8_spu_func_00004930(spu_context* ctx);
static SPU_THREAD_LOCAL spu_context* t_g6_guard;
static volatile long long s_g6_zero, s_g6_other, s_g6_left;
static int s_g6_stats;

static volatile long long s_cell_on, s_cell_off, s_cell_bad;

static void g6_report(void)
{
    fprintf(stderr, "[g6-noise] %lld calls with zero arguments, %lld with others, %lld left to the lifted code\n",
            s_g6_zero, s_g6_other, s_g6_left);
    fprintf(stderr, "[g6-noise] %lld cells the same, %lld not looked at; %lld of the same ones wrong\n",
            s_cell_on, s_cell_off, s_cell_bad);
}

static int g6_mode(void)
{
    static volatile int m = -1;
    int v = m;
    if (v >= 0) return v;
    const char* e = getenv("GOWA_G6_NOISE");
    v = e ? atoi(e) : !(getenv("SPU_JOB_REPLAY") || getenv("SPU_JOB_CAPTURE"));
    s_g6_stats = getenv("GOWA_EDGE_NATIVE_STATS") != NULL;
    if (s_g6_stats) atexit(g6_report);
    m = v;
    return v;
}

#if defined(__AVX2__) && defined(__FMA__)

#define G6_PERM 0x8680u   /* bytes 3, 7, ...: the words are below 256 */
/* The gradients by component: all ones where the word is not 0, and where it is -1. */
#define G6_KX -1, -1, -1, -1, -1, -1, -1, -1, 0, 0, 0, 0, 0, 0, 0, 0
#define G6_KY -1, -1, -1, -1, 0, 0, 0, 0, -1, -1, -1, -1, -1, -1, -1, -1
#define G6_KZ 0, 0, 0, 0, -1, -1, -1, -1, -1, -1, -1, -1, 0, -1, 0, -1
#define G6_NX 0, -1, 0, -1, 0, -1, 0, -1, 0, 0, 0, 0, 0, 0, 0, 0
#define G6_NY 0, 0, -1, -1, 0, 0, 0, 0, 0, -1, 0, -1, 0, -1, 0, -1
#define G6_NZ 0, 0, 0, 0, 0, 0, -1, -1, 0, 0, -1, -1, 0, 0, 0, -1

/* v times the gradients' component: hash holds each lane's index in all four bytes */
EC_INL __m256 g6_term(__m256 v, __m256i hash, __m256i keep, __m256i neg)
{
    const __m256i k = _mm256_shuffle_epi8(keep, hash);
    const __m256i n = _mm256_and_si256(_mm256_shuffle_epi8(neg, hash), _mm256_set1_epi32((int)0x80000000u));
    return _mm256_xor_ps(_mm256_and_ps(v, _mm256_castsi256_ps(k)), _mm256_castsi256_ps(n));
}

EC_INL __m256 g6_dot(const uint8_t* h, __m256 x, __m256 y, __m256 z)
{
    int64_t q;
    memcpy(&q, h, 8);
    const __m256i i = _mm256_and_si256(_mm256_set1_epi8(15), _mm256_shuffle_epi8(_mm256_set1_epi64x(q), _mm256_setr_epi8(
        0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 6, 6, 6, 6, 7, 7, 7, 7)));
    const __m256 a = g6_term(x, i, _mm256_setr_epi8(G6_KX, G6_KX), _mm256_setr_epi8(G6_NX, G6_NX));
    const __m256 b = g6_term(y, i, _mm256_setr_epi8(G6_KY, G6_KY), _mm256_setr_epi8(G6_NY, G6_NY));
    const __m256 c = g6_term(z, i, _mm256_setr_epi8(G6_KZ, G6_KZ), _mm256_setr_epi8(G6_NZ, G6_NZ));
    return _mm256_add_ps(_mm256_add_ps(a, b), c);
}

/* the whole number below v, as the routine finds it: v less 0.99999994 if negative, cut toward zero */
EC_INL __m128 g6_floor(__m128 v)
{
    const __m128i neg = _mm_srai_epi32(_mm_castps_si128(v), 31);
    const __m128i c = _mm_and_si128(neg, _mm_set1_epi32(0x3F7FFFFF));
    return _mm_round_ps(_mm_sub_ps(v, _mm_castsi128_ps(c)), _MM_FROUND_TO_ZERO | _MM_FROUND_NO_EXC);
}

EC_INL __m128 g6_fade(__m128 t)
{
    const __m128 a = _mm_fmsub_ps(t, _mm_set1_ps(6.0f), _mm_set1_ps(15.0f));
    const __m128 b = _mm_fmadd_ps(t, a, _mm_set1_ps(10.0f));
    return _mm_mul_ps(_mm_mul_ps(_mm_mul_ps(t, t), t), b);
}

EC_INL __m256 g6_twice(__m128 v) { return _mm256_insertf128_ps(_mm256_castps128_ps256(v), v, 1); }

/* The four points' values, in *out; 0 when a coordinate is out of range. */
EC_INL int noise4(const uint8_t* ls, __m128 p0, __m128 p1, __m128 p2, __m128 p3, __m128* out)
{
    const __m128 a = _mm_unpacklo_ps(p0, p1), b = _mm_unpacklo_ps(p2, p3);
    const __m128 c = _mm_unpackhi_ps(p0, p1), d = _mm_unpackhi_ps(p2, p3);
    const __m128 x = _mm_movelh_ps(a, b), y = _mm_movehl_ps(b, a), z = _mm_movelh_ps(c, d);
    const __m128i mag = _mm_set1_epi32(0x7FFFFFFF);
    const __m128i top = _mm_max_epi32(_mm_max_epi32(_mm_and_si128(_mm_castps_si128(x), mag),
                                                    _mm_and_si128(_mm_castps_si128(y), mag)),
                                      _mm_and_si128(_mm_castps_si128(z), mag));
    if (_mm_movemask_epi8(_mm_cmpgt_epi32(top, _mm_set1_epi32(0x4EFFFFFF)))) return 0;

    const __m128 fx = g6_floor(x), fy = g6_floor(y), fz = g6_floor(z);
    const __m128i m = _mm_set1_epi32(255);
    uint32_t ix[4], iy[4], iz[4];
    _mm_storeu_si128((__m128i*)ix, _mm_and_si128(_mm_cvttps_epi32(fx), m));
    _mm_storeu_si128((__m128i*)iy, _mm_and_si128(_mm_cvttps_epi32(fy), m));
    _mm_storeu_si128((__m128i*)iz, _mm_and_si128(_mm_cvttps_epi32(fz), m));
    /* h[y][x][z * 4 + point] */
    uint8_t h[2][2][8];
    const uint8_t* const pm = ls + G6_PERM + 3;
#define G6_P(i) ((uint32_t)pm[(i) * 4u])
    for (int i = 0; i < 4; i++) {
        const uint32_t xa = G6_P(ix[i]) + iy[i], xb = G6_P(ix[i] + 1u) + iy[i];
        const uint32_t aa = G6_P(xa) + iz[i], ab = G6_P(xa + 1u) + iz[i];
        const uint32_t ba = G6_P(xb) + iz[i], bb = G6_P(xb + 1u) + iz[i];
        h[0][0][i] = pm[aa * 4u];
        h[0][0][i + 4] = pm[aa * 4u + 4u];
        h[1][0][i] = pm[ab * 4u];
        h[1][0][i + 4] = pm[ab * 4u + 4u];
        h[0][1][i] = pm[ba * 4u];
        h[0][1][i + 4] = pm[ba * 4u + 4u];
        h[1][1][i] = pm[bb * 4u];
        h[1][1][i + 4] = pm[bb * 4u + 4u];
    }
#undef G6_P
    const __m128 one = _mm_set1_ps(1.0f);
    const __m128 tx = _mm_sub_ps(x, fx), ty = _mm_sub_ps(y, fy), tz = _mm_sub_ps(z, fz);
    const __m256 x0 = g6_twice(tx), x1 = g6_twice(_mm_sub_ps(tx, one));
    const __m256 y0 = g6_twice(ty), y1 = g6_twice(_mm_sub_ps(ty, one));
    const __m256 zz = _mm256_insertf128_ps(_mm256_castps128_ps256(tz), _mm_sub_ps(tz, one), 1);
    const __m256 u = g6_twice(g6_fade(tx)), v = g6_twice(g6_fade(ty));

    const __m256 g00 = g6_dot(h[0][0], x0, y0, zz), g01 = g6_dot(h[0][1], x1, y0, zz);
    const __m256 g10 = g6_dot(h[1][0], x0, y1, zz), g11 = g6_dot(h[1][1], x1, y1, zz);
    const __m256 r0 = _mm256_fmadd_ps(_mm256_sub_ps(g01, g00), u, g00);
    const __m256 r1 = _mm256_fmadd_ps(_mm256_sub_ps(g11, g10), u, g10);
    const __m256 r = _mm256_fmadd_ps(_mm256_sub_ps(r1, r0), v, r0);
    const __m128 lo = _mm256_castps256_ps128(r), hi = _mm256_extractf128_ps(r, 1);
    const __m128 n = _mm_fmadd_ps(_mm_sub_ps(hi, lo), g6_fade(tz), lo);
    *out = _mm_and_ps(n, _mm_cmpneq_ps(n, _mm_setzero_ps()));
    return 1;
}

static int noise_native(spu_context* ctx)
{
    __m128 r;
    if ((_mm_getcsr() & 0xE040u) != EC_MXCSR_RZFZ ||
        !noise4(ctx->ls, _mm_castsi128_ps(ec_m(ctx->gpr[3])), _mm_castsi128_ps(ec_m(ctx->gpr[4])),
                _mm_castsi128_ps(ec_m(ctx->gpr[5])), _mm_castsi128_ps(ec_m(ctx->gpr[6])), &r))
        return 0;
    ctx->gpr[3] = ec_u(_mm_castps_si128(r));
    return 1;
}
#else
static int noise_native(spu_context* ctx) { (void)ctx; return 0; }
#endif

static int noise_4930(spu_context* ctx)
{
    const uint64_t* a = (const uint64_t*)&ctx->gpr[3];
    const uint64_t* b = (const uint64_t*)&ctx->gpr[4];
    const uint64_t* c = (const uint64_t*)&ctx->gpr[5];
    const uint64_t* d = (const uint64_t*)&ctx->gpr[6];
    if (!(a[0] | a[1] | b[0] | b[1] | c[0] | c[1] | d[0] | d[1])) {
        if (s_g6_stats) __atomic_add_fetch(&s_g6_zero, 1, __ATOMIC_RELAXED);
        memset(&ctx->gpr[3], 0, sizeof ctx->gpr[3]);
        return 1;
    }
    const int done = noise_native(ctx);
    if (s_g6_stats) __atomic_add_fetch(done ? &s_g6_other : &s_g6_left, 1, __ATOMIC_RELAXED);
    return done;
}

static edge_vstat s_v_4930 = { .name = "g6 noise 0x4930", .stack_bytes = 0x140, .has_result = 1 };

int gowa_g6_noise_4930(spu_context* ctx)
{
    if (t_g6_guard == ctx) return 0;
    const int mode = g6_mode();
    if (!mode) return 0;
    if (mode == 2 || edge_verify_on())
        return edge_verify(ctx, &s_v_4930, noise_4930, jobmod_a67e549fa0ab_e41E8_spu_func_00004930, &t_g6_guard);
    return noise_4930(ctx);
}

#define CELL_PASSES 64u
static SPU_THREAD_LOCAL uint32_t t_cell_left, t_cell_out, t_cell_sum;

static int cell_mode(void)
{
    static volatile int m = -1;
    int v = m;
    if (v >= 0) return v;
    const char* e = getenv("GOWA_G6_CELL");
    v = e ? atoi(e) : !(getenv("SPU_JOB_REPLAY") || getenv("SPU_JOB_CAPTURE"));
    g6_mode();
    m = v;
    return v;
}

static void cell_count(volatile long long* c)
{
    if (s_g6_stats && !(__atomic_add_fetch(c, 1, __ATOMIC_RELAXED) & 0x3FFFF)) g6_report();
}

static void cell_step(u128* r, uint32_t by)
{
    for (int i = 0; i < 4; i++) r->_u32[i] += by;
}

void gowa_g6_cell_63b4(spu_context* ctx)
{
    const int mode = cell_mode();
    if (!mode) return;
    const uint32_t r1 = ctx->gpr[1]._u32[0];
    const uint32_t n = spu_ls_read32(ctx, r1 + 0x870u), sum = ctx->gpr[125]._u32[0], out = ctx->gpr[100]._u32[0];
    if (spu_ls_read32(ctx, r1 + 0x9B0u) || n < 2u || n > CELL_PASSES || ((sum | out) & 15u) ||
        sum + n * 16u > SPU_LS_SIZE || out + n * 32u > SPU_LS_SIZE)
        return;
    uint64_t any = 0;
    for (int r = 109; r <= 124; r++) {
        const uint64_t* q = (const uint64_t*)&ctx->gpr[r];
        any |= q[0] | q[1];
    }
    const uint64_t* s = (const uint64_t*)(ctx->ls + sum);
    for (uint32_t i = 0; i < n * 2u; i++) any |= s[i];
    if (any) {
        cell_count(&s_cell_off);
        return;
    }
    cell_count(&s_cell_on);
    t_cell_left = n - 1u;
    t_cell_out = out;
    t_cell_sum = sum;
    if (mode != 1) return;
    cell_step(&ctx->gpr[125], (n - 1u) * 16u);
    cell_step(&ctx->gpr[100], (n - 1u) * 32u);
    for (uint32_t i = 0; i < 16u; i += 4u) spu_ls_write32(ctx, r1 + 0x9B0u + i, n - 1u);
}

void gowa_g6_cell_6a90(spu_context* ctx)
{
    const uint32_t left = t_cell_left;
    if (!left) return;
    t_cell_left = 0;
    uint8_t* const o = ctx->ls + t_cell_out;
    const uint8_t* const last = o + left * 32u;
    if (cell_mode() == 1) {
        for (uint32_t i = 0; i < left; i++) memcpy(o + i * 32u, last, 32u);
        return;
    }
    int bad = 0;
    for (uint32_t i = 0; i < left; i++) bad |= memcmp(o + i * 32u, last, 32u);
    const uint64_t* s = (const uint64_t*)(ctx->ls + t_cell_sum);
    for (uint32_t i = 0; i < (left + 1u) * 2u; i++) bad |= s[i] != 0;
    if (bad) cell_count(&s_cell_bad);
}
