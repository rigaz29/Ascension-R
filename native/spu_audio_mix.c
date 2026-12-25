/*
 * The audio mixer's channel routines (job module 3105a33a1cbe, SPURS workload 7) as native code;
 * spu_audio.h has the switches. Every result is the lifted code's, bit for bit.
 *
 * A frame is a quadword, one float for each of four channels, and the frames of a stream lie s bytes
 * apart, 16 << shift.
 *
 * 0x1EF80 four channels into frames, 0x1F080 frames into four channels (module 5bc2fdee17f4 has both,
 *   at 0x1A000 and 0x1A100). A null channel reads the zero quadword, or writes to a scratch one.
 * 0x1A680 frames times a volume that rises by r7 a frame.
 * 0x1A080 the nearest-sample resampler: r7 floats of r5 at phase r4 + k r3.
 * 0x1A200 a biquad: y = x b0 + x1 b1 + x2 b2 - y2 a2 - y1 a1, summed in that order. r3 has a1, a2, b0,
 *   b1, b2, then the state x2, x1, y2, y1, then a flag, s apart. Its scratch block at 0x23A90, where the
 *   lifted loop's first pass goes, is left as it is.
 * 0x4F30, 0x50D0 envelope followers over |x| and x * x, with the highest and lowest of the block.
 * 0x5268 the compressor's gain: a power of the envelope over the threshold, by polynomials for the
 *   logarithm and the exponential.
 * 0x19780 a 16-point Hadamard transform over four lines of quadwords.
 */
#include "spu_audio.h"

#if defined(__AVX2__) && defined(__FMA__)

#define AU_RZ() ((_mm_getcsr() & EC_MXCSR_RZFZ) == EC_MXCSR_RZFZ)
#define AU_MAXQ 1024u      /* quadwords a call may give: held back until the flags are read */

EC_INL __m128 au_ld4(const uint8_t* p) { return _mm_castsi128_ps(ec_bswap4(_mm_loadu_si128((const __m128i*)p))); }
EC_INL __m128i au_pz4(__m128 v)
{
    return ec_bswap4(_mm_castps_si128(_mm_and_ps(v, _mm_cmp_ps(v, _mm_setzero_ps(), _CMP_NEQ_UQ))));
}
EC_INL __m128i au_fin4(__m128 v)
{
    return _mm_cmpgt_epi32(_mm_set1_epi32(0x7F7FFFFF), _mm_and_si128(_mm_castps_si128(v), _mm_set1_epi32(0x7FFFFFFF)));
}
EC_INL void au_put(uint8_t* p, __m128i v) { _mm_storeu_si128((__m128i*)p, v); }

/* n quadwords at a, s apart: inside the local store, on a quadword */
static int au_span(uint32_t a, uint32_t n, uint32_t s)
{
    return !(a & 15) && a < SPU_LS_SIZE && (uint64_t)n * s <= SPU_LS_SIZE - a;
}

static int au_interleave(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t to = ctx->gpr[7]._u32[0], n = ctx->gpr[8]._u32[0] & ~3u, sh = ctx->gpr[9]._u32[0];
    if (!n || n > 4096 || sh > 4) return 0;
    const uint32_t s = 16u << sh, end = to + n * s;
    if (!au_span(to, n, s)) return 0;
    static const uint8_t none[16] = { 0 };
    const uint8_t* src[4];
    uint32_t inc[4];
    for (int c = 0; c < 4; c++) {
        const uint32_t a = ctx->gpr[3 + c]._u32[0];
        if (a && (!au_span(a, n / 4, 16) || !au_apart(a, a + 4 * n, to, end))) return 0;
        src[c] = a ? ls + a : none;
        inc[c] = a ? 16 : 0;
    }
    uint8_t* d = ls + to;
    for (uint32_t i = 0; i < n; i += 4, d += 4 * s) {
        const __m128i a = _mm_loadu_si128((const __m128i*)src[0]), b = _mm_loadu_si128((const __m128i*)src[1]);
        const __m128i c = _mm_loadu_si128((const __m128i*)src[2]), e = _mm_loadu_si128((const __m128i*)src[3]);
        for (int k = 0; k < 4; k++) src[k] += inc[k];
        const __m128i ab0 = _mm_unpacklo_epi32(a, b), ab1 = _mm_unpackhi_epi32(a, b);
        const __m128i ce0 = _mm_unpacklo_epi32(c, e), ce1 = _mm_unpackhi_epi32(c, e);
        au_put(d, _mm_unpacklo_epi64(ab0, ce0));
        au_put(d + s, _mm_unpackhi_epi64(ab0, ce0));
        au_put(d + 2 * s, _mm_unpacklo_epi64(ab1, ce1));
        au_put(d + 3 * s, _mm_unpackhi_epi64(ab1, ce1));
    }
    return 1;
}

EC_INL int au_deinterleave(spu_context* ctx, uint32_t scratch)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t in = ctx->gpr[3]._u32[0], n = ctx->gpr[8]._u32[0] & ~3u, sh = ctx->gpr[9]._u32[0];
    if (!n || n > 4096 || sh > 4) return 0;
    const uint32_t s = 16u << sh, end = in + n * s;
    if (!au_span(in, n, s)) return 0;
    uint8_t* dst[4];
    uint32_t inc[4];
    for (int c = 0; c < 4; c++) {
        const uint32_t a = ctx->gpr[4 + c]._u32[0];
        if (a && (!au_span(a, n / 4, 16) || !au_apart(a, a + 4 * n, in, end))) return 0;
        dst[c] = ls + (a ? a : scratch);
        inc[c] = a ? 16 : 0;
    }
    const uint8_t* p = ls + in;
    for (uint32_t i = 0; i < n; i += 4, p += 4 * s) {
        const __m128i a = _mm_loadu_si128((const __m128i*)p), b = _mm_loadu_si128((const __m128i*)(p + s));
        const __m128i c = _mm_loadu_si128((const __m128i*)(p + 2 * s)), e = _mm_loadu_si128((const __m128i*)(p + 3 * s));
        const __m128i ab0 = _mm_unpacklo_epi32(a, b), ab1 = _mm_unpackhi_epi32(a, b);
        const __m128i ce0 = _mm_unpacklo_epi32(c, e), ce1 = _mm_unpackhi_epi32(c, e);
        au_put(dst[0], _mm_unpacklo_epi64(ab0, ce0));       /* in the lifted code's order */
        au_put(dst[2], _mm_unpacklo_epi64(ab1, ce1));
        au_put(dst[1], _mm_unpackhi_epi64(ab0, ce0));
        au_put(dst[3], _mm_unpackhi_epi64(ab1, ce1));
        for (int k = 0; k < 4; k++) dst[k] += inc[k];
    }
    return 1;
}
static int au_deinterleave_1(spu_context* ctx) { return au_deinterleave(ctx, 0x1FAA0); }
static int au_deinterleave_3(spu_context* ctx) { return au_deinterleave(ctx, 0x23E10); }

static int au_volume(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t in = ctx->gpr[3]._u32[0], to = ctx->gpr[4]._u32[0], n = ctx->gpr[5]._u32[0], sh = ctx->gpr[8]._u32[0];
    if (!n || (n & 3) || n > AU_MAXQ || sh > 4 || !AU_RZ()) return 0;
    const uint32_t s = 16u << sh;
    if (!au_span(in, n, s) || !au_span(to, n, s) || !(in == to || au_apart(in, in + n * s, to, to + n * s))) return 0;
    __m128i done[AU_MAXQ], fin = _mm_set1_epi32(-1);
    const unsigned csr = _mm_getcsr();
    ec_fl_clear(csr);
    const __m128 v = _mm_castsi128_ps(ec_m(ctx->gpr[6])), u = _mm_castsi128_ps(ec_m(ctx->gpr[7]));
    const __m256 u4 = _mm256_setzero_ps();
    __m128 u1 = _mm_mul_ps(_mm_set1_ps(4.0f), u);
    __m256 g0 = _mm256_insertf128_ps(_mm256_castps128_ps256(v), _mm_add_ps(u, v), 1);
    __m256 g2 = _mm256_insertf128_ps(_mm256_castps128_ps256(_mm_fmadd_ps(u, _mm_set1_ps(2.0f), v)),
                                     _mm_fmadd_ps(u, _mm_set1_ps(3.0f), v), 1);
    const __m256 up = _mm256_insertf128_ps(_mm256_insertf128_ps(u4, u1, 0), u1, 1);
    const __m256i be = _mm256_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12,
                                        3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    const uint8_t* p = ls + in;
    __m256i fin2 = _mm256_set1_epi32(-1);
    for (uint32_t i = 0; i < n; i += 4, p += 4 * s) {
        const __m256 a = _mm256_mul_ps(g0, au_ld2(p, p + s, be)), b = _mm256_mul_ps(g2, au_ld2(p + 2 * s, p + 3 * s, be));
        g0 = _mm256_add_ps(g0, up);
        g2 = _mm256_add_ps(g2, up);
        fin2 = _mm256_and_si256(fin2, _mm256_and_si256(au_fin(a), au_fin(b)));
        _mm256_storeu_si256((__m256i*)(done + i), au_bytes(a));
        _mm256_storeu_si256((__m256i*)(done + i + 2), au_bytes(b));
    }
    fin = _mm_and_si128(_mm256_castsi256_si128(fin2), _mm256_extracti128_si256(fin2, 1));
    fin = _mm_and_si128(fin, au_fin4(_mm256_castps256_ps128(g0)));
    EC_FL_USE(fin);
    if (au_flags(csr) || _mm_movemask_epi8(fin) != 0xFFFF) return 0;
    for (uint32_t i = 0; i < n; i++) au_put(ls + to + i * s, done[i]);
    ctx->gpr[3] = ec_u(ec_lo(ec_pz(g0)));
    return 1;
}

static int au_nearest(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t in = ctx->gpr[5]._u32[0], out = ctx->gpr[6]._u32[0], n = ctx->gpr[7]._u32[0];
    float step, at;
    memcpy(&step, &ctx->gpr[3]._u32[0], 4);
    memcpy(&at, &ctx->gpr[4]._u32[0], 4);
    if (n < 16 || (n & 7) || n > 4 * AU_MAXQ || (in & 3) || !au_span(out, n / 4, 16) || in > SPU_LS_SIZE - 32 || !AU_RZ()) return 0;
    if (!(step >= 0.0f && step < 64.0f && at >= 0.0f && at < 65536.0f)) return 0;
    const float last = (float)in + 4.0f * (at + step * (float)n) + 64.0f;
    if (last > (float)SPU_LS_SIZE || !(out + 4 * n <= in || (float)out >= last)) return 0;
    const __m256 u = _mm256_set1_ps(step), u8 = _mm256_mul_ps(u, _mm256_set1_ps(8.0f));
    __m256 ph = _mm256_fmadd_ps(u, _mm256_setr_ps(0, 1, 2, 3, 4, 5, 6, 7), _mm256_set1_ps(at));
    for (uint32_t o = 0; o < 4 * n; o += 32) {
        uint32_t a[8], v[8];
        _mm256_storeu_si256((__m256i*)a, _mm256_cvttps_epi32(ph));
        ph = _mm256_add_ps(u8, ph);
        for (int k = 0; k < 8; k++) memcpy(&v[k], ls + in + 4 * a[k], 4);
        memcpy(ls + out + o, v, 32);
    }
    /* the phase left over, from the registers as they are */
    const u128 e = spu_fma(ctx->gpr[3], spu_cuflt(ctx->gpr[7], 155), ctx->gpr[4]);
    ctx->gpr[3] = spu_fs(e, spu_cuflt(spu_cfltu(e, 173), 155));
    return 1;
}

#define AU_BQ_SCRATCH 0x23A90u
static int au_biquad(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t st = ctx->gpr[3]._u32[0], in = ctx->gpr[4]._u32[0], to = ctx->gpr[5]._u32[0];
    const uint32_t n = ctx->gpr[6]._u32[0], sh = ctx->gpr[7]._u32[0];
    if (!n || (n & 7) || n > AU_MAXQ || sh > 1 || !AU_RZ()) return 0;
    const uint32_t s = 16u << sh;
    if (!au_span(in, n, s) || !au_span(to, n, s) || !au_span(st, 10, s) ||
        !(in == to || au_apart(in, in + n * s, to, to + n * s)) || !au_apart(st, st + 10 * s, to, to + n * s) ||
        !au_apart(st, st + 10 * s, in, in + n * s))
        return 0;
    uint8_t* const c = ls + st;
    const __m128i flag = _mm_loadu_si128((const __m128i*)(c + 9 * s));
    if (in == to && _mm_testz_si128(flag, flag)) return 1;       /* nothing to filter */
    __m128i done[AU_MAXQ];
    const unsigned csr = _mm_getcsr();
    ec_fl_clear(csr);
    const __m128 a1 = au_ld4(c), a2 = au_ld4(c + s), b0 = au_ld4(c + 2 * s), b1 = au_ld4(c + 3 * s), b2 = au_ld4(c + 4 * s);
    __m128 x2 = au_ld4(c + 5 * s), x1 = au_ld4(c + 6 * s), y2 = au_ld4(c + 7 * s), y1 = au_ld4(c + 8 * s);
    const uint8_t* p = ls + in;
    for (uint32_t i = 0; i < n; i++, p += s) {
        const __m128 x = au_ld4(p);
        __m128 y = _mm_fmadd_ps(x2, b2, _mm_fmadd_ps(x1, b1, _mm_mul_ps(x, b0)));
        y = _mm_fnmadd_ps(y1, a1, _mm_fnmadd_ps(y2, a2, y));
        x2 = x1; x1 = x;
        y2 = y1; y1 = y;
        done[i] = au_pz4(y);
    }
    /* a result out of range stays in the sums from there on */
    const __m128i fin = _mm_and_si128(_mm_and_si128(au_fin4(y1), au_fin4(y2)), _mm_and_si128(au_fin4(x1), au_fin4(x2)));
    EC_FL_USE(fin);
    if (au_flags(csr) || _mm_movemask_epi8(fin) != 0xFFFF) return 0;
    memcpy(c + 5 * s, ls + in + (n - 2) * s, 16);
    memcpy(c + 6 * s, ls + in + (n - 1) * s, 16);
    au_put(c + 7 * s, done[n - 2]);
    au_put(c + 8 * s, done[n - 1]);
    for (uint32_t i = 0; i < n; i++) au_put(ls + to + i * s, done[i]);
    return 1;
}
static void au_biquad_level(const spu_context* lifted, spu_context* native)
{
    memcpy(native->ls + AU_BQ_SCRATCH, lifted->ls + AU_BQ_SCRATCH, 256);
}

EC_INL int au_envelope(spu_context* ctx, const int square)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t in = ctx->gpr[3]._u32[0], to = ctx->gpr[4]._u32[0], n = ctx->gpr[5]._u32[0], sh = ctx->gpr[6]._u32[0];
    const uint32_t q = SPU_LS_SIZE - 16, state = ctx->gpr[9]._u32[0] & q;
    const uint32_t hi = ctx->gpr[10]._u32[0], lo = ctx->gpr[11]._u32[0];
    if (!n || (n & 3) || n > AU_MAXQ || sh > 4 || !AU_RZ()) return 0;
    const uint32_t s = 16u << sh;
    if (!au_span(in, n, s) || !au_span(to, n, s) || !(in == to || au_apart(in, in + n * s, to, to + n * s))) return 0;
    __m128i done[AU_MAXQ];
    const unsigned csr = _mm_getcsr();
    ec_fl_clear(csr);
    const __m128 rise = au_ld4(ls + (ctx->gpr[7]._u32[0] & q)), fall = au_ld4(ls + (ctx->gpr[8]._u32[0] & q));
    __m128 e = au_ld4(ls + state), top = _mm_setzero_ps(), low = _mm_castsi128_ps(_mm_set1_epi32(0x501502F9));
    const uint8_t* p = ls + in;
    for (uint32_t i = 0; i < n; i++, p += s) {
        const __m128 v = au_ld4(p), x = square ? _mm_mul_ps(v, v) : _mm_andnot_ps(_mm_set1_ps(-0.0f), v);
        const __m128 k = _mm_blendv_ps(fall, rise, _mm_cmp_ps(x, e, _CMP_GT_OQ));
        e = _mm_fmadd_ps(k, _mm_sub_ps(e, x), x);
        top = _mm_max_ps(e, top);
        low = _mm_min_ps(e, low);
        done[i] = au_pz4(e);
    }
    const __m128i fin = _mm_and_si128(au_fin4(e), _mm_and_si128(au_fin4(top), au_fin4(low)));
    EC_FL_USE(fin);
    if (au_flags(csr) || _mm_movemask_epi8(fin) != 0xFFFF) return 0;
    for (uint32_t i = 0; i < n; i++) au_put(ls + to + i * s, done[i]);
    au_put(ls + state, done[n - 1]);
    if (hi) au_put(ls + (hi & q), au_pz4(top));
    if (lo) au_put(ls + (lo & q), au_pz4(low));
    return 1;
}
static int au_envelope_abs(spu_context* ctx) { return au_envelope(ctx, 0); }
static int au_envelope_square(spu_context* ctx) { return au_envelope(ctx, 1); }

static int au_compress(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t in = ctx->gpr[3]._u32[0], to = ctx->gpr[4]._u32[0], n = ctx->gpr[5]._u32[0], sh = ctx->gpr[6]._u32[0];
    const uint32_t q = SPU_LS_SIZE - 16;
    if (!n || (n & 3) || n > AU_MAXQ || sh > 4 || (ctx->gpr[1]._u32[0] & 15) || !AU_RZ()) return 0;
    const uint32_t s = 16u << sh;
    if (!au_span(in, n, s) || !au_span(to, n, s) || !(in == to || au_apart(in, in + n * s, to, to + n * s))) return 0;
    __m128i done[AU_MAXQ];
    const unsigned csr = _mm_getcsr();
    ec_fl_clear(csr);
    const __m128 r = _mm_mul_ps(au_ld4(ls + (ctx->gpr[8]._u32[0] & q)), _mm256_castps256_ps128(ec_set(
                                (ctx->gpr[9]._u32[0] & 0xFF) ? 0x3E2A152Du : 0x3EAA152Du)));
    const __m256 ratio = ec_pair(_mm_castps_si128(r), _mm_castps_si128(r));
    const __m128i t = _mm_xor_si128(_mm_castps_si128(au_ld4(ls + (ctx->gpr[7]._u32[0] & q))),
                                    ec_ldq(ls, 0x22580));
    const __m256 over = ec_pair(t, t), zero = _mm256_setzero_ps();
    const __m256 up = _mm256_cmp_ps(ratio, zero, _CMP_GT_OQ);
    const __m256i be = _mm256_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12,
                                        3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    const uint8_t* p = ls + in;
    __m256i fin = _mm256_set1_epi32(-1);
    for (uint32_t i = 0; i < n; i += 2, p += 2 * s) {
        /* the logarithm: exponent and a polynomial of the mantissa */
        const __m256i x = _mm256_castps_si256(au_ld2(p, p + s, be));
        const __m256 m = _mm256_castsi256_ps(_mm256_or_si256(_mm256_and_si256(x, _mm256_set1_epi32(0x7FFFFF)),
                                                             _mm256_set1_epi32(0x3F800000)));
        const __m256 e = _mm256_cvtepi32_ps(_mm256_sub_epi32(
            _mm256_and_si256(_mm256_srli_epi32(x, 23), _mm256_set1_epi32(255)), _mm256_set1_epi32(127)));
        __m256 l = _mm256_fmadd_ps(_mm256_fmadd_ps(m, ec_set(0x3E515A4B), ec_set(0xBF8649E8)), m, ec_set(0x401221A2));
        l = _mm256_fmadd_ps(l, _mm256_sub_ps(m, ec_set(0x3F800000)), e);
        l = _mm256_fmadd_ps(l, ec_set(0x4040A8C1), over);
        /* above the threshold (below it for an expander), times the ratio */
        const __m256 off = _mm256_xor_ps(up, _mm256_cmp_ps(zero, l, _CMP_GT_OQ));
        __m256 w = _mm256_mul_ps(_mm256_andnot_ps(off, l), ratio);
        w = _mm256_max_ps(ec_set(0xC2FDFFFE), w);
        /* the exponential: the whole part to the exponent and a polynomial of the rest */
        const __m256i whole = _mm256_add_epi32(_mm256_cvttps_epi32(w),
                                               _mm256_castps_si256(_mm256_cmp_ps(zero, w, _CMP_GT_OQ)));
        const __m256 f = _mm256_sub_ps(w, _mm256_cvtepi32_ps(whole));
        __m256 g = _mm256_fmadd_ps(f, ec_set(0x3D9FCB51), ec_set(0x3E677E26));
        g = _mm256_fmadd_ps(g, f, ec_set(0x3F322225));
        g = _mm256_fmadd_ps(g, f, ec_set(0x3F7FFB19));
        g = _mm256_mul_ps(g, _mm256_castsi256_ps(_mm256_slli_epi32(_mm256_add_epi32(whole, _mm256_set1_epi32(127)), 23)));
        fin = _mm256_and_si256(fin, _mm256_and_si256(au_fin(g), au_fin(l)));
        _mm256_storeu_si256((__m256i*)(done + i), au_bytes(g));
    }
    EC_FL_USE(fin);
    if (au_flags(csr) || _mm256_movemask_epi8(fin) != -1) return 0;
    for (uint32_t i = 0; i < n; i++) au_put(ls + to + i * s, done[i]);
    return 1;
}

static int au_hadamard(spu_context* ctx)
{
    uint8_t* const ls = ctx->ls;
    const uint32_t n = ctx->gpr[11]._u32[0];
    if (!n || (n & 1) || n > AU_MAXQ / 4 || !AU_RZ()) return 0;
    uint32_t in[4], to[4];
    for (int k = 0; k < 4; k++) {
        in[k] = ctx->gpr[3 + k]._u32[0];
        to[k] = ctx->gpr[7 + k]._u32[0];
        if (!au_span(in[k], n, 16) || !au_span(to[k], n, 16)) return 0;
    }
    for (int k = 0; k < 16; k++) {
        const uint32_t a = in[k & 3], b = to[k >> 2];
        if (a != b && !au_apart(a, a + 16 * n, b, b + 16 * n)) return 0;
    }
    __m256i done[AU_MAXQ / 2], fin = _mm256_set1_epi32(-1);
    float vol;
    memcpy(&vol, &ctx->gpr[12]._u32[0], 4);
    const unsigned csr = _mm_getcsr();
    ec_fl_clear(csr);
    const __m256 g = _mm256_mul_ps(_mm256_set1_ps(0.25f), _mm256_set1_ps(vol));
    __m256i* d = done;
    #define AU_EVEN(a, b) _mm256_shuffle_ps(a, b, 0x88)
    #define AU_ODD(a, b) _mm256_shuffle_ps(a, b, 0xDD)
    for (uint32_t o = 0; o < 16 * n; o += 32, d += 4) {
        __m256 a = au_ld8(ls + in[0] + o), b = au_ld8(ls + in[1] + o), c = au_ld8(ls + in[2] + o), e = au_ld8(ls + in[3] + o);
        for (int k = 0; k < 4; k++) {
            const __m256 a0 = AU_EVEN(a, b), a1 = AU_ODD(a, b), c0 = AU_EVEN(c, e), c1 = AU_ODD(c, e);
            a = _mm256_add_ps(a0, a1);
            b = _mm256_add_ps(c0, c1);
            c = _mm256_sub_ps(a0, a1);
            e = _mm256_sub_ps(c0, c1);
        }
        a = _mm256_mul_ps(a, g); b = _mm256_mul_ps(b, g); c = _mm256_mul_ps(c, g); e = _mm256_mul_ps(e, g);
        fin = _mm256_and_si256(fin, _mm256_and_si256(_mm256_and_si256(au_fin(a), au_fin(b)), _mm256_and_si256(au_fin(c), au_fin(e))));
        d[0] = au_bytes(a); d[1] = au_bytes(b); d[2] = au_bytes(c); d[3] = au_bytes(e);
    }
    #undef AU_EVEN
    #undef AU_ODD
    EC_FL_USE(fin);
    if (au_flags(csr) || _mm256_movemask_epi8(fin) != -1) return 0;
    static const int order[4] = { 0, 2, 1, 3 };        /* the lifted code's order of stores */
    for (uint32_t i = 0; i < n / 2; i++)
        for (int k = 0; k < 4; k++) _mm256_storeu_si256((__m256i*)(ls + to[order[k]] + 32 * i), done[4 * i + order[k]]);
    return 1;
}

#endif

AU_HOOK(jobmod_3105a33a1cbe_e16A80, 1EF80, au_interleave, .has_result = 0)
AU_HOOK(jobmod_3105a33a1cbe_e16A80, 1F080, au_deinterleave_3, .has_result = 0)
AU_HOOK(jobmod_5bc2fdee17f4_e11A08, 1A000, au_interleave, .has_result = 0)
AU_HOOK(jobmod_5bc2fdee17f4_e11A08, 1A100, au_deinterleave_1, .has_result = 0)
AU_HOOK(jobmod_3105a33a1cbe_e16A80, 1A680, au_volume, .has_result = 1)
AU_HOOK(jobmod_3105a33a1cbe_e16A80, 1A080, au_nearest, .has_result = 1)
AU_HOOK(jobmod_3105a33a1cbe_e16A80, 1A200, au_biquad, .level = au_biquad_level)
AU_HOOK(jobmod_3105a33a1cbe_e16A80, 04F30, au_envelope_abs, .has_result = 0)
AU_HOOK(jobmod_3105a33a1cbe_e16A80, 050D0, au_envelope_square, .has_result = 0)
AU_HOOK(jobmod_3105a33a1cbe_e16A80, 05268, au_compress, .has_result = 0)
AU_HOOK(jobmod_3105a33a1cbe_e16A80, 19780, au_hadamard, .has_result = 0)
