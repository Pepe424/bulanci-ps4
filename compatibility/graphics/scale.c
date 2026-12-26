#include "scale.h"
#include <emmintrin.h>
#include <string.h>
#define MAXW 4096
/* Position and blend weight (0..128) of every output pixel along one axis. */
static void axis(int in, int out, uint16_t *pos, uint16_t *wgt) {
    float r = (float)out / (float)in;
    for (int k = 0; k < out; k++) {
        float f = ((float)k + 0.5f) / r - 0.5f;
        int p = f < 0 ? 0 : (int)f;
        float t = f < 0 ? 0 : f - (float)p;
        t = (t - 0.5f) * r + 0.5f; /* blend over one output pixel only */
        if (p >= in - 1) { p = in > 1 ? in - 2 : 0; t = 1; }
        pos[k] = (uint16_t)p;
        wgt[k] = (uint16_t)(t <= 0 ? 0 : t >= 1 ? 128 : (int)(t * 128.f + 0.5f));
    }
}
static void row_in(const uint8_t *s, int w, int bpp, uint32_t *o) {
    if (bpp == 32) { memcpy(o, s, (size_t)w * 4); return; }
    for (int x = 0; x < w; x++) {
        uint16_t v;
        memcpy(&v, s + 2 * x, 2);
        uint32_t r = v >> 11, g = (v >> 5) & 63, b = v & 31;
        o[x] = (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
    }
}
static void row_h(const uint32_t *s, uint32_t *o, int n, const uint16_t *pos, const uint16_t *wgt) {
    const __m128i z = _mm_setzero_si128();
    for (int k = 0; k < n; k++) {
        __m128i p = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(s + pos[k])), z);
        __m128i a = p, b = _mm_srli_si128(p, 8);
        a = _mm_add_epi16(a, _mm_srai_epi16(_mm_mullo_epi16(_mm_sub_epi16(b, a), _mm_set1_epi16((short)wgt[k])), 7));
        o[k] = (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(a, a));
    }
}
void scale_frame(const void *src, int w, int h, int pitch, int bpp, uint32_t *dst, int dw, int dh, int dpitch) {
    static uint16_t px[MAXW], wx[MAXW], py[MAXW], wy[MAXW];
    static int cw, ch, cdw, cdh, vw, vh;
    static uint32_t in[MAXW + 4], rows[2][MAXW + 4];
    if (w > MAXW || h > MAXW || dw > MAXW || dh > MAXW || w < 2 || h < 2) return;
    if (cw != w || ch != h || cdw != dw || cdh != dh) {
        cw = w; ch = h; cdw = dw; cdh = dh;
        vw = dw; vh = (int)((int64_t)dw * h / w);
        if (vh > dh) { vh = dh; vw = (int)((int64_t)dh * w / h); }
        vw &= ~3;
        axis(w, vw, px, wx);
        axis(h, vh, py, wy);
    }
    const __m128i z = _mm_setzero_si128(), alpha = _mm_set1_epi32((int)0xff000000);
    int x0 = (dw - vw) / 2, y0 = (dh - vh) / 2, have[2] = {-1, -1};
    for (int y = 0; y < dh; y++) {
        uint32_t *o = dst + (long)y * dpitch;
        int v = y - y0;
        if (v < 0 || v >= vh) { for (int x = 0; x < dw; x++) o[x] = 0xff000000u; continue; }
        for (int k = 0; k < 2; k++) {
            int r = py[v] + k;
            if (have[r & 1] != r) { row_in((const uint8_t *)src + (long)r * pitch, w, bpp, in); row_h(in, rows[r & 1], vw, px, wx); have[r & 1] = r; }
        }
        const uint32_t *a = rows[py[v] & 1], *b = rows[(py[v] + 1) & 1];
        for (int x = 0; x < x0; x++) o[x] = 0xff000000u;
        const __m128i t = _mm_set1_epi16((short)wy[v]);
        for (int x = 0; x < vw; x += 4) {
            __m128i p = _mm_loadu_si128((const __m128i *)(a + x)), q = _mm_loadu_si128((const __m128i *)(b + x));
            __m128i pl = _mm_unpacklo_epi8(p, z), ph = _mm_unpackhi_epi8(p, z);
            pl = _mm_add_epi16(pl, _mm_srai_epi16(_mm_mullo_epi16(_mm_sub_epi16(_mm_unpacklo_epi8(q, z), pl), t), 7));
            ph = _mm_add_epi16(ph, _mm_srai_epi16(_mm_mullo_epi16(_mm_sub_epi16(_mm_unpackhi_epi8(q, z), ph), t), 7));
            _mm_storeu_si128((__m128i *)(o + x0 + x), _mm_or_si128(_mm_packus_epi16(pl, ph), alpha));
        }
        for (int x = x0 + vw; x < dw; x++) o[x] = 0xff000000u;
    }
}
