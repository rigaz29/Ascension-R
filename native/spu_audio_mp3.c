/*
 * The audio mixer's MP3 decoder (job module 5bc2fdee17f4, SPURS workload 7) as native code.
 * GOWA_AUDIO_NATIVE=0 leaves it to the lifted code; GOWA_EDGE_VERIFY=1 checks every call against
 * it (spu_edge_verify.h). Every result is the lifted code's, bit for bit.
 *
 * The mixer's work runs on one thread and has to be done in time for the next 5.3 ms of sound, so on
 * a slow processor its cost is what decides whether the sound breaks up in a big fight.
 *
 * 0x15400, the synthesis window: 32 samples out of the 1024-float ring and the window table.
 *   r3 the table W, r4 the ring, r5 the phase (0-15), r6 the 32 int16 out.
 *   With V = r4 + 64 - 4 r5 and x(a) the four floats at a (any 4-byte alignment):
 *     out  0-15: the sum over i = 0-3 of x(V + 128 k + 16 i) * W[64 k + 16 i], words 1 and 3 negated
 *     out 16:    the even words of the same at k = 16
 *     out 17-31: minus the sum of rev(x(U - 128 j - 16 - 16 i)) * W[960 - 64 j + 16 i],
 *                U = V + 1920 + 8 r5
 *   each times 32768, clamped to -32768 and 32767 and truncated. The four lanes are summed as
 *   (0 + 1) + (2 + 3), as there; rounding toward zero is the same for a sum and its negative, so the
 *   signs are taken at the end.
 *   Module c5a3bed2f4a5 has the same decoder at other addresses, 3105a33a1cbe its resampler and mix.
 *
 * 0x13A00 and 0x13C80, the Huffman decoder: pairs of values, the second with escapes of r10 bits.
 *   The bit buffer is 128 bits, the next bit on top. It is filled up at the start of a call when it
 *   has at most 120 bits and, between a pair's two signs, when the pair before left at most 40 (with
 *   escapes 4 * (r10 + 10)): kept as there, as the state lives on from call to call.
 *     r3, r4, r6, r8, r9 the slots of the read pointer, the buffer, its bits, the bits behind it and
 *     the write pointer, r5 the pairs, r7 the code tree. A tree node is an int16: below 0 an inner
 *     node, the 0 branch next to it and the 1 branch -2 node further; else a leaf, 16 x + y.
 *   Words 1-3 of the slots r6 and r8 are left as they are; the lifted code leaves there what its
 *   vector operations happen to give. Each slot is one int32, nothing reads the rest.
 *
 * 0x14000, dequantisation: |q|^(4/3) and the gain from tables, the sign of q.
 *   r3 q, r4 the gains' indexes, r5 the floats out, r6 the gain table, r7 the power table, r8 how many.
 *
 * 0x14380, the resampler: r7 samples at phase r4 + k r3 of the floats at r5 - 12, four taps from the
 *   256 rows at 0x1E330, summed (0 + 2) + (1 + 3). The phase is a running sum of four lanes, as there.
 *
 * 0x14D80, the mix with a volume ramp: r5 samples of r3 onto r4, the volume r6 rising by r7 a sample.
 */
#include "spu_audio.h"

#if defined(__AVX2__) && defined(__FMA__)

/* the lane sums of the outputs k | k+1, k+2 | k+3, ... as eight sums in order */
EC_INL __m256 au_sum8(__m256 h0, __m256 h1)
{
    return _mm256_permutevar8x32_ps(_mm256_hadd_ps(h0, h1), _mm256_setr_epi32(0, 4, 1, 5, 2, 6, 3, 7));
}

EC_INL __m256i au_s32(__m256 v, float scale)
{
    v = _mm256_mul_ps(v, _mm256_set1_ps(scale));
    v = _mm256_min_ps(_mm256_set1_ps(32767.0f), _mm256_max_ps(_mm256_set1_ps(-32768.0f), v));
    return _mm256_cvttps_epi32(v);
}
EC_INL void au_store16(uint8_t* p, __m256i a, __m256i b)
{
    const __m256i s = _mm256_permute4x64_epi64(_mm256_packs_epi32(a, b), 0xD8);
    _mm256_storeu_si256((__m256i*)p, _mm256_shuffle_epi8(s, _mm256_setr_epi8(
        1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14, 1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14)));
}

static int au_window(spu_context* ctx)
{
    const unsigned csr = _mm_getcsr();
    if ((csr & EC_MXCSR_RZFZ) != EC_MXCSR_RZFZ) return 0;
    uint8_t* const ls = ctx->ls;
    const uint32_t w = ctx->gpr[3]._u32[0], r4 = ctx->gpr[4]._u32[0], r5 = ctx->gpr[5]._u32[0];
    const uint32_t out = ctx->gpr[6]._u32[0];
    if (r5 > 16 || (w & 15) || (r4 & 3) || (out & 15) || w > SPU_LS_SIZE - 1088 || r4 > SPU_LS_SIZE - 2240 ||
        out > SPU_LS_SIZE - 64 || !au_apart(out, out + 64, w, w + 1088) || !au_apart(out, out + 64, r4, r4 + 2240))
        return 0;

    const __m256i be = _mm256_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12,
                                        3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    const __m256i rev = _mm256_setr_epi8(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0,
                                         15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
    ec_fl_clear(csr);

    const uint8_t* const W = ls + w;
    const uint8_t* const V = ls + r4 + 64 - 4 * r5;
    const uint8_t* const U = V + 1920 + 8 * r5;
    __m256 s[4], p[16];
    for (int k = 0; k < 16; k += 2) {
        const uint8_t *v = V + 128 * k, *c = W + 64 * k;
        __m256 a = _mm256_mul_ps(au_ld2(c, c + 64, be), au_ld2(v, v + 128, be));
        a = _mm256_fmadd_ps(au_ld2(c + 16, c + 80, be), au_ld2(v + 16, v + 144, be), a);
        a = _mm256_fmadd_ps(au_ld2(c + 32, c + 96, be), au_ld2(v + 32, v + 160, be), a);
        p[k / 2] = _mm256_fmadd_ps(au_ld2(c + 48, c + 112, be), au_ld2(v + 48, v + 176, be), a);
    }
    s[0] = au_sum8(_mm256_hsub_ps(p[0], p[1]), _mm256_hsub_ps(p[2], p[3]));
    s[1] = au_sum8(_mm256_hsub_ps(p[4], p[5]), _mm256_hsub_ps(p[6], p[7]));

    /* out 16 | out 17, then two at a time; out 16's sign goes with the others' */
    {
        const uint8_t *v = V + 2048, *c = W + 1024;
        const __m256 cq = _mm256_shuffle_ps(au_ld2(c, c + 32, be), au_ld2(c + 16, c + 48, be), 0x88);
        const __m256 vq = _mm256_shuffle_ps(au_ld2(v, v + 32, be), au_ld2(v + 16, v + 48, be), 0x88);
        const __m128 e = _mm_fmadd_ps(_mm256_extractf128_ps(cq, 1), _mm256_extractf128_ps(vq, 1),
                                      _mm_mul_ps(_mm256_castps256_ps128(cq), _mm256_castps256_ps128(vq)));
        p[0] = _mm256_castps128_ps256(_mm_xor_ps(e, _mm_set1_ps(-0.0f)));
    }
    for (int k = 0; k < 16; k += 2) {      /* out 16 + k and 17 + k: j = k - 1 and k */
        const uint8_t *v = U - 128 * k - 16, *c = W + 960 - 64 * k;
        const uint8_t *v0 = k ? v + 128 : v, *c0 = k ? c + 64 : c;
        __m256 a = _mm256_mul_ps(au_ld2(c0, c, be), au_ld2(v0, v, rev));
        a = _mm256_fmadd_ps(au_ld2(c0 + 16, c + 16, be), au_ld2(v0 - 16, v - 16, rev), a);
        a = _mm256_fmadd_ps(au_ld2(c0 + 32, c + 32, be), au_ld2(v0 - 32, v - 32, rev), a);
        a = _mm256_fmadd_ps(au_ld2(c0 + 48, c + 48, be), au_ld2(v0 - 48, v - 48, rev), a);
        p[k / 2] = k ? a : _mm256_blend_ps(p[0], a, 0xF0);
    }
    s[2] = au_sum8(_mm256_hadd_ps(p[0], p[1]), _mm256_hadd_ps(p[2], p[3]));
    s[3] = au_sum8(_mm256_hadd_ps(p[4], p[5]), _mm256_hadd_ps(p[6], p[7]));

    const __m256i fin = _mm256_and_si256(_mm256_and_si256(au_fin(s[0]), au_fin(s[1])),
                                         _mm256_and_si256(au_fin(s[2]), au_fin(s[3])));
    const __m256i o0 = au_s32(s[0], 32768.0f), o1 = au_s32(s[1], 32768.0f);
    const __m256i o2 = au_s32(s[2], -32768.0f), o3 = au_s32(s[3], -32768.0f);
    const int bad = _mm256_movemask_epi8(fin) != -1;
    EC_FL_USE(o0); EC_FL_USE(o1); EC_FL_USE(o2); EC_FL_USE(o3);
    if (au_flags(csr) || bad) return 0;
    au_store16(ls + out, o0, o1);
    au_store16(ls + out + 32, o2, o3);
    return 1;
}

typedef unsigned __int128 au_bits;
EC_INL au_bits au_get128(const uint8_t* p)
{
    uint64_t h, l;
    memcpy(&h, p, 8);
    memcpy(&l, p + 8, 8);
    return ((au_bits)__builtin_bswap64(h) << 64) | __builtin_bswap64(l);
}

/* esc: 0, or where the escape form spills r1 (the write step, 8, is the quadword after it) */
EC_INL int au_huffman(spu_context* ctx, const uint32_t esc)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t q = SPU_LS_SIZE - 16;
    const uint32_t s_src = ctx->gpr[3]._u32[0] & q, s_buf = ctx->gpr[4]._u32[0] & q, s_have = ctx->gpr[6]._u32[0] & q;
    const uint32_t s_rest = ctx->gpr[8]._u32[0] & q, s_out = ctx->gpr[9]._u32[0] & q, tree = ctx->gpr[7]._u32[0];
    const uint32_t lin = esc ? ctx->gpr[10]._u32[0] : 0;
    const int thr = esc ? 4 * ((int)lin + 10) : 40;
    int left = (int)ctx->gpr[5]._u32[0], have = (int)au_get32(ls + s_have), rest = (int)au_get32(ls + s_rest);
    uint32_t src = au_get32(ls + s_src);
    const uint32_t out0 = au_get32(ls + s_out);
    if (esc && au_get32(ls + esc + 16) != 8) return 0;
    if (left < 1 || left > 0x4000 || lin > 20 || (tree & 1) || (out0 & 3) || out0 > SPU_LS_SIZE - 8u * (uint32_t)left) return 0;
    au_bits buf = au_get128(ls + s_buf);
    uint32_t out = out0;
    int fill = have <= 120, first = 1;
    for (;;) {
        int x = 0, y = 0;
        if (!first) {
            uint64_t top = (uint64_t)(buf >> 64);
            uint32_t p = tree;
            int node, used = 0;
            while ((node = au_get16(ls + (p & (SPU_LS_SIZE - 2)))) < 0) {
                p += 2u + ((uint32_t)(-2 * node) & (uint32_t)((int64_t)top >> 63));
                top <<= 1;
                if (++used == 48) return 0;
            }
            buf <<= used;
            have -= used;
            x = node >> 4;
            y = node & 15;
            if (x) {
                if (esc && x >= 15) {
                    if (lin) x += (int)(uint32_t)(buf >> (128 - lin));
                    buf <<= lin;
                    have -= (int)lin;
                }
                if ((int64_t)(buf >> 64) < 0) x = -x;
                buf <<= 1;
                have--;
            }
        }
        if (fill) {
            if (have < 0 || have > 120 || src > SPU_LS_SIZE - 16) return 0;
            const int pad = (8 - have) & 7, bytes = (128 - have) >> 3;
            buf = ((buf >> pad) | (au_get128(ls + src) >> (8 * ((have + 7) >> 3)))) << pad;
            src += (uint32_t)bytes;
            rest -= 8 * bytes;
            have += 8 * bytes;
        }
        if (!first) {
            if (y) {
                if (esc && y == 15) {
                    if (lin) y += (int)(uint32_t)(buf >> (128 - lin));
                    buf <<= lin;
                    have -= (int)lin;
                }
                if ((int64_t)(buf >> 64) < 0) y = -y;
                buf <<= 1;
                have--;
            }
            au_put32(ls + out, (uint32_t)x);
            au_put32(ls + out + 4, (uint32_t)y);
            out += 8;
            left--;
        }
        if (left <= 0 || have <= -rest) {
            if (first) return 0;     /* no pair at all: what the lifted code leaves then */
            break;
        }
        first = 0;
        fill = have <= thr;
    }
    au_put32(ls + s_src, src);
    au_put32(ls + s_rest, (uint32_t)rest);
    au_put32(ls + s_have, (uint32_t)have);
    const uint64_t h = __builtin_bswap64((uint64_t)(buf >> 64)), l = __builtin_bswap64((uint64_t)buf);
    memcpy(ls + s_buf, &h, 8);
    memcpy(ls + s_buf + 8, &l, 8);
    const int step = (int)(out - out0);
    ec_stq(ls, s_out, _mm_add_epi32(ec_ldq(ls, s_out), esc ? _mm_setr_epi32(step, 0, 0, 0) : _mm_set1_epi32(step)));
    if (esc) ec_stq(ls, esc, ec_m(ctx->gpr[1]));
    return 1;
}
static int au_huff_plain(spu_context* ctx) { return au_huffman(ctx, 0); }
static int au_huff_esc_1(spu_context* ctx) { return au_huffman(ctx, 0x1E240); }
static int au_huff_esc_2(spu_context* ctx) { return au_huffman(ctx, 0x1AAA0); }
static void au_huff_level(const spu_context* lifted, spu_context* native)
{
    for (int r = 6; r <= 8; r += 2) {
        const uint32_t a = native->gpr[r]._u32[0] & (SPU_LS_SIZE - 16);
        memcpy(native->ls + a + 4, lifted->ls + a + 4, 12);
    }
}

/* eight floats of the table at t, at the byte offsets o */
EC_INL __m256 au_table8(const uint8_t* ls, uint32_t t, __m256i o)
{
    uint32_t a[8];
    _mm256_storeu_si256((__m256i*)a, _mm256_and_si256(_mm256_add_epi32(o, _mm256_set1_epi32((int)t)),
                                                      _mm256_set1_epi32(SPU_LS_SIZE - 4)));
    __m128i l = _mm_loadu_si32(ls + a[0]), h = _mm_loadu_si32(ls + a[4]);
    l = _mm_insert_epi32(l, *(const int*)(ls + a[1]), 1);
    h = _mm_insert_epi32(h, *(const int*)(ls + a[5]), 1);
    l = _mm_insert_epi32(l, *(const int*)(ls + a[2]), 2);
    h = _mm_insert_epi32(h, *(const int*)(ls + a[6]), 2);
    l = _mm_insert_epi32(l, *(const int*)(ls + a[3]), 3);
    h = _mm_insert_epi32(h, *(const int*)(ls + a[7]), 3);
    return ec_pair(ec_bswap4(l), ec_bswap4(h));
}

static int au_dequant(spu_context* ctx)
{
    const unsigned csr = _mm_getcsr();
    if ((csr & EC_MXCSR_RZFZ) != EC_MXCSR_RZFZ) return 0;
    uint8_t* const ls = ctx->ls;
    const uint32_t in = ctx->gpr[3]._u32[0], ix = ctx->gpr[4]._u32[0], out = ctx->gpr[5]._u32[0];
    const uint32_t gain = ctx->gpr[6]._u32[0], pow = ctx->gpr[7]._u32[0], n = ctx->gpr[8]._u32[0];
    uint8_t done[576 * 4];
    if (!n || (n & 7) || n > 576 || ((in | ix | out | gain | pow) & 15) || in > SPU_LS_SIZE - 4 * n ||
        ix > SPU_LS_SIZE - 4 * n || out > SPU_LS_SIZE - 4 * n || gain > SPU_LS_SIZE - 512 || pow > SPU_LS_SIZE - 16)
        return 0;
    const int zero = au_get32(ls + pow) == 0;       /* 0 to the power */
    __m256i fin = _mm256_set1_epi32(-1);
    ec_fl_clear(csr);
    for (uint32_t o = 0; o < 4 * n; o += 32) {
        const __m256i v = au_ld8i(ls + in + o);
        if (zero && _mm256_testz_si256(v, v)) {     /* the gains are finite: checked by the others' or not used */
            _mm256_storeu_si256((__m256i*)(done + o), v);
            continue;
        }
        const __m256i a = _mm256_abs_epi32(v), big = _mm256_cmpgt_epi32(a, _mm256_set1_epi32(1023));
        __m256 p = au_table8(ls, pow, _mm256_slli_epi32(_mm256_blendv_epi8(a, _mm256_srai_epi32(a, 3), big), 2));
        p = _mm256_blendv_ps(p, _mm256_mul_ps(p, _mm256_set1_ps(16.0f)), _mm256_castsi256_ps(big));
        /* an index below 0 or above 127 is 127 */
        const __m256i e = _mm256_min_epu32(au_ld8i(ls + ix + o), _mm256_set1_epi32(127));
        const __m256 g = au_table8(ls, gain, _mm256_slli_epi32(e, 2));
        const __m256 r = _mm256_mul_ps(p, g);
        fin = _mm256_and_si256(fin, au_fin(r));
        const __m256i sign = _mm256_and_si256(_mm256_loadu_si256((const __m256i*)(ls + in + o)), _mm256_set1_epi32(0x80));
        _mm256_storeu_si256((__m256i*)(done + o), _mm256_or_si256(au_bytes(r), sign));
    }
    EC_FL_USE(fin);
    if (au_flags(csr) || _mm256_movemask_epi8(fin) != -1) return 0;
    memcpy(ls + out, done, 4 * n);
    return 1;
}

EC_INL int au_resample(spu_context* ctx, uint32_t table)
{
    const unsigned csr = _mm_getcsr();
    if ((csr & EC_MXCSR_RZFZ) != EC_MXCSR_RZFZ) return 0;
    uint8_t* const ls = ctx->ls;
    const uint32_t in = ctx->gpr[5]._u32[0] - 12, out = ctx->gpr[6]._u32[0], n = ctx->gpr[7]._u32[0];
    float step, at;
    memcpy(&step, &ctx->gpr[3]._u32[0], 4);
    memcpy(&at, &ctx->gpr[4]._u32[0], 4);
    if (!n || (n & 7) || n > 1024 || (in & 3) || (out & 15) || out > SPU_LS_SIZE - 4 * n || in > SPU_LS_SIZE - 32)
        return 0;
    if (!(step >= 0.0f && step < 64.0f && at >= 0.0f && at < 65536.0f)) return 0;
    if ((float)in + 4.0f * (at + step * (float)n) > (float)(SPU_LS_SIZE - 64)) return 0;
    uint8_t done[1024 * 4];
    const uint8_t* const rows = ls + table;
    /* words 0, 2, 1, 3 in host order: the pairs hadd takes are the pairs the lifted code adds */
    const __m256i order = _mm256_setr_epi8(3, 2, 1, 0, 11, 10, 9, 8, 7, 6, 5, 4, 15, 14, 13, 12,
                                           3, 2, 1, 0, 11, 10, 9, 8, 7, 6, 5, 4, 15, 14, 13, 12);
    __m256i fin = _mm256_set1_epi32(-1);
    ec_fl_clear(csr);
    const __m128 s1 = _mm_set1_ps(step), s4 = _mm_mul_ps(_mm_set1_ps(4.0f), s1);
    __m128 ph = _mm_fmadd_ps(_mm_setr_ps(0.0f, 1.0f, 2.0f, 3.0f), s1, _mm_set1_ps(at));
    for (uint32_t o = 0; o < 4 * n; o += 32) {
        const __m128 ph1 = _mm_add_ps(s4, ph);
        const __m256 f = _mm256_insertf128_ps(_mm256_castps128_ps256(ph), ph1, 1);
        ph = _mm_add_ps(s4, ph1);
        uint32_t i[8], c[8];
        _mm256_storeu_si256((__m256i*)i, _mm256_add_epi32(_mm256_slli_epi32(_mm256_cvttps_epi32(f), 2),
                                                          _mm256_set1_epi32((int)in)));
        _mm256_storeu_si256((__m256i*)c, _mm256_and_si256(
            _mm256_cvttps_epi32(_mm256_mul_ps(f, _mm256_set1_ps(4096.0f))), _mm256_set1_epi32(0xFF0)));
        /* k | k + 1 */
        #define AU_TAPS(k) _mm256_mul_ps(au_ld2(ls + i[k], ls + i[(k) + 1], order), au_ld2(rows + c[k], rows + c[(k) + 1], order))
        const __m256 r = au_sum8(_mm256_hadd_ps(AU_TAPS(0), AU_TAPS(2)), _mm256_hadd_ps(AU_TAPS(4), AU_TAPS(6)));
        #undef AU_TAPS
        fin = _mm256_and_si256(fin, au_fin(r));
        _mm256_storeu_si256((__m256i*)(done + o), au_bytes(r));
    }
    EC_FL_USE(fin);
    if (au_flags(csr) || _mm256_movemask_epi8(fin) != -1) return 0;
    memcpy(ls + out, done, 4 * n);
    /* the phase left over: r3 = the fraction of r4 + r7 r3 */
    const u128 e = spu_fma(ec_splat(ctx->gpr[3], 0), spu_cuflt(ctx->gpr[7], 155), ec_splat(ctx->gpr[4], 0));
    ctx->gpr[3] = spu_fs(e, spu_cuflt(spu_cfltu(e, 173), 155));
    return 1;
}

static int au_resample_1(spu_context* ctx) { return au_resample(ctx, 0x1E330); }
static int au_resample_2(spu_context* ctx) { return au_resample(ctx, 0x1AAC0); }
static int au_resample_3(spu_context* ctx) { return au_resample(ctx, 0x228D0); }

static int au_mix(spu_context* ctx)
{
    const unsigned csr = _mm_getcsr();
    if ((csr & EC_MXCSR_RZFZ) != EC_MXCSR_RZFZ) return 0;
    uint8_t* const ls = ctx->ls;
    const uint32_t in = ctx->gpr[3]._u32[0], to = ctx->gpr[4]._u32[0], n = ctx->gpr[5]._u32[0];
    float vol, up;
    memcpy(&vol, &ctx->gpr[6]._u32[0], 4);
    memcpy(&up, &ctx->gpr[7]._u32[0], 4);
    if (!in || !to || !n || (n & 15) || n > 1024 || ((in | to) & 15) || in > SPU_LS_SIZE - 4 * n ||
        to > SPU_LS_SIZE - 4 * n || (vol == 0.0f && up == 0.0f) ||
        !(in == to || au_apart(in, in + 4 * n, to, to + 4 * n)))
        return 0;
    uint8_t done[1024 * 4];
    __m256i fin = _mm256_set1_epi32(-1);
    ec_fl_clear(csr);
    const __m256 v = _mm256_set1_ps(vol), u = _mm256_set1_ps(up), u16 = _mm256_mul_ps(_mm256_set1_ps(16.0f), u);
    __m256 g0 = _mm256_fmadd_ps(u, _mm256_setr_ps(0, 1, 2, 3, 4, 5, 6, 7), v);
    __m256 g1 = _mm256_fmadd_ps(u, _mm256_setr_ps(8, 9, 10, 11, 12, 13, 14, 15), v);
    for (uint32_t o = 0; o < 4 * n; o += 64) {
        const __m256 a = _mm256_fmadd_ps(au_ld8(ls + in + o), g0, au_ld8(ls + to + o));
        const __m256 b = _mm256_fmadd_ps(au_ld8(ls + in + o + 32), g1, au_ld8(ls + to + o + 32));
        g0 = _mm256_add_ps(u16, g0);
        g1 = _mm256_add_ps(u16, g1);
        fin = _mm256_and_si256(fin, _mm256_and_si256(au_fin(a), au_fin(b)));
        _mm256_storeu_si256((__m256i*)(done + o), au_bytes(a));
        _mm256_storeu_si256((__m256i*)(done + o + 32), au_bytes(b));
    }
    EC_FL_USE(fin);
    EC_FL_USE(g0);
    if (au_flags(csr) || _mm256_movemask_epi8(fin) != -1) return 0;
    memcpy(ls + to, done, 4 * n);
    ctx->gpr[3] = ec_u(ec_lo(ec_pz(g0)));
    return 1;
}

#endif

AU_HOOK(jobmod_5bc2fdee17f4_e11A08, 13A00, au_huff_plain, .level = au_huff_level)
AU_HOOK(jobmod_5bc2fdee17f4_e11A08, 13C80, au_huff_esc_1, .level = au_huff_level)
AU_HOOK(jobmod_5bc2fdee17f4_e11A08, 14000, au_dequant, .has_result = 0)
AU_HOOK(jobmod_5bc2fdee17f4_e11A08, 14380, au_resample_1, .has_result = 1)
AU_HOOK(jobmod_5bc2fdee17f4_e11A08, 14D80, au_mix, .has_result = 1)
AU_HOOK(jobmod_5bc2fdee17f4_e11A08, 15400, au_window, .has_result = 0)
/* the same routines in the other two modules */
AU_HOOK(jobmod_c5a3bed2f4a5_eE430, 10B00, au_huff_plain, .level = au_huff_level)
AU_HOOK(jobmod_c5a3bed2f4a5_eE430, 10D80, au_huff_esc_2, .level = au_huff_level)
AU_HOOK(jobmod_c5a3bed2f4a5_eE430, 10780, au_dequant, .has_result = 0)
AU_HOOK(jobmod_c5a3bed2f4a5_eE430, 11100, au_resample_2, .has_result = 1)
AU_HOOK(jobmod_c5a3bed2f4a5_eE430, 11600, au_mix, .has_result = 1)
AU_HOOK(jobmod_c5a3bed2f4a5_eE430, 11B00, au_window, .has_result = 0)
AU_HOOK(jobmod_3105a33a1cbe_e16A80, 19D00, au_resample_3, .has_result = 1)
AU_HOOK(jobmod_3105a33a1cbe_e16A80, 19280, au_mix, .has_result = 1)
