/* DirectSound secondary buffers mixed in software to one 48 kHz stereo stream. */
#include "../win32/win32.h"
#include "../../platform/platform.h"
#include <math.h>
#include <pthread.h>
#include <string.h>
#define F(n) static u32 n(Cpu *c, const u32 *a)
#define RATE 48000
typedef struct { int used, refs, primary, playing, loop, ch, bits; u32 data, size, freq, base_freq; u64 pos; s32 vol, pan; float gl, gr; int owns; } Buf;
enum { NBUF = 8192 }; /* fan maps make a sound per object */
static Buf bufs[NBUF];
static u32 nbufs = 1; /* slots ever used */
static u32 ds_vt, buf_vt;
static int started;
static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;
static Buf *B(u32 o) { return &bufs[gr32(o + 4)]; }
static void gains(Buf *b) {
    float v = b->vol <= -10000 ? 0 : powf(10.f, (float)b->vol / 2000.f);
    b->gl = v * (b->pan > 0 ? powf(10.f, (float)-b->pan / 2000.f) : 1.f);
    b->gr = v * (b->pan < 0 ? powf(10.f, (float)b->pan / 2000.f) : 1.f);
}
static inline float sample(const Buf *b, u32 frame, int ch) {
    if (b->ch == 1) ch = 0;
    if (b->bits == 8) return (float)(*G8(b->data + frame * (u32)b->ch + (u32)ch) - 128) * 256.f;
    return (float)(s16)gr16(b->data + (frame * (u32)b->ch + (u32)ch) * 2);
}
void dsound_mix(int16_t *out, int frames) {
    static float mix[2 * 4096];
    if (frames > 4096) frames = 4096;
    memset(mix, 0, sizeof(float) * 2 * (size_t)frames);
    pthread_mutex_lock(&lk);
    for (u32 k = 1; k < nbufs; k++) {
        Buf *b = &bufs[k];
        if (!b->used || !b->playing || b->primary) continue;
        u32 n = b->size / (u32)(b->ch * b->bits / 8);
        u64 step = ((u64)b->freq << 32) / RATE, end = (u64)n << 32;
        if (!n) continue;
        for (int i = 0; i < frames; i++) {
            u32 p = (u32)(b->pos >> 32), q = p + 1 < n ? p + 1 : b->loop ? 0 : p;
            float t = (float)(u32)b->pos * (1.f / 4294967296.f);
            float l = sample(b, p, 0), r = sample(b, p, 1);
            mix[2 * i] += (l + (sample(b, q, 0) - l) * t) * b->gl;
            mix[2 * i + 1] += (r + (sample(b, q, 1) - r) * t) * b->gr;
            b->pos += step;
            if (b->pos >= end) { if (b->loop) b->pos %= end; else { b->playing = 0; b->pos = 0; break; } }
        }
    }
    pthread_mutex_unlock(&lk);
    for (int i = 0; i < 2 * frames; i++) out[i] = (int16_t)(mix[i] > 32767.f ? 32767 : mix[i] < -32768.f ? -32768 : (int)mix[i]);
}
F(ok) { (void)c; (void)a; return 0; }
F(one) { (void)c; (void)a; return 1; }
F(qi) { rt_log("DirectSound QueryInterface {%08x} from %08x", gr32(a[1]), c->retaddr); gw32(a[2], 0); return 0x80004002u; }
static u32 new_buf(void) {
    for (u32 k = 1; k < NBUF; k++) if (!bufs[k].used) {
        memset(&bufs[k], 0, sizeof *bufs);
        bufs[k].used = bufs[k].refs = 1;
        if (k >= nbufs) nbufs = k + 1;
        u32 o = mem_alloc(16);
        gw32(o, buf_vt); gw32(o + 4, k);
        return o;
    }
    rt_log("out of sound buffers");
    return 0;
}
F(create_buffer) { /* this, desc, out, outer */
    (void)c;
    u32 d = a[1], fl = gr32(d + 4), wf = gr32(d + 16);
    pthread_mutex_lock(&lk);
    u32 o = new_buf();
    if (!o) { pthread_mutex_unlock(&lk); return 0x8007000eu; }
    Buf *b = B(o);
    b->primary = fl & 1;
    b->ch = wf ? gr16(wf + 2) : 2; b->bits = wf ? gr16(wf + 14) : 16; b->freq = b->base_freq = wf ? gr32(wf + 4) : 44100;
    b->size = b->primary ? 32768 : gr32(d + 8);
    if (b->size < 4) b->size = 4; /* some fan maps contain empty sounds, even without a format */
    if (!b->ch || b->bits < 8) { b->ch = 1; b->bits = 8; b->freq = b->base_freq = 22050; }
    b->data = mem_alloc(b->size + 16); b->owns = 1;
    memset(G8(b->data), b->bits == 8 ? 128 : 0, b->size + 16);
    gains(b);
    pthread_mutex_unlock(&lk);
    if (wf && gr16(wf) != 1) rt_log("sound buffer format tag %u", gr16(wf));
    gw32(a[2], o);
    if (!started) { started = 1; plat_audio_start(RATE, dsound_mix); }
    return 0;
}
F(duplicate) { (void)c; pthread_mutex_lock(&lk); u32 o = new_buf(); if (o) { Buf *n = B(o), *s = B(a[1]); *n = *s; n->refs = 1; n->playing = 0; n->pos = 0; n->owns = 0; } pthread_mutex_unlock(&lk); gw32(a[2], o); return o ? 0 : 0x8007000eu; }
F(ds_caps) { (void)c; u32 n = gr32(a[1]); memset(G8(a[1] + 4), 0, n - 4); gw32(a[1] + 4, 0xf1f); return 0; }
F(b_addref) { (void)c; return (u32)++B(a[0])->refs; }
F(b_release) {
    (void)c;
    pthread_mutex_lock(&lk);
    Buf *b = B(a[0]);
    int r = --b->refs;
    if (!r) {
        /* Duplicates share samples: the last user frees them. */
        u32 shared = 0;
        for (u32 k = 1; k < nbufs; k++) if (&bufs[k] != b && bufs[k].used && bufs[k].data == b->data) { bufs[k].owns |= b->owns; shared = 1; break; }
        if (!shared) mem_free(b->data);
        b->used = 0;
        mem_free(a[0]);
    }
    pthread_mutex_unlock(&lk);
    return (u32)r;
}
F(b_caps) { (void)c; gw32(a[1] + 4, 0xe8); gw32(a[1] + 8, B(a[0])->size); gw32(a[1] + 12, 0); gw32(a[1] + 16, 0); return 0; }
F(b_position) {
    (void)c;
    pthread_mutex_lock(&lk);
    Buf *b = B(a[0]);
    u32 al = (u32)(b->ch * b->bits / 8), p = (u32)(b->pos >> 32) * al;
    if (a[1]) gw32(a[1], p);
    if (a[2]) gw32(a[2], b->playing ? (p + b->freq / 100 * al) % b->size : p);
    pthread_mutex_unlock(&lk);
    return 0;
}
F(b_format) {
    (void)c;
    Buf *b = B(a[0]);
    u8 w[18] = {1, 0};
    u16 ch = (u16)b->ch, bits = (u16)b->bits, al = (u16)(ch * bits / 8);
    u32 rate = b->base_freq, avg = rate * al;
    memcpy(w + 2, &ch, 2); memcpy(w + 4, &rate, 4); memcpy(w + 8, &avg, 4); memcpy(w + 12, &al, 2); memcpy(w + 14, &bits, 2);
    if (a[1]) memcpy(G8(a[1]), w, a[2] < 18 ? a[2] : 18);
    if (a[3]) gw32(a[3], 18);
    return 0;
}
F(b_get_vol) { (void)c; gw32(a[1], (u32)B(a[0])->vol); return 0; }
F(b_get_pan) { (void)c; gw32(a[1], (u32)B(a[0])->pan); return 0; }
F(b_get_freq) { (void)c; gw32(a[1], B(a[0])->freq); return 0; }
F(b_status) { (void)c; Buf *b = B(a[0]); gw32(a[1], b->playing ? (b->loop ? 5 : 1) : 0); return 0; }
F(b_lock) { /* this, off, bytes, p1, n1, p2, n2, flags */
    (void)c;
    Buf *b = B(a[0]);
    u32 off = a[1], n = a[2];
    if (a[7] & 1) { u32 al = (u32)(b->ch * b->bits / 8); off = ((u32)(b->pos >> 32) * al + b->freq / 100 * al) % b->size; }
    if (a[7] & 2) n = b->size;
    if (off >= b->size || n > b->size) return 0x80070057u;
    u32 n1 = n < b->size - off ? n : b->size - off;
    gw32(a[3], b->data + off); gw32(a[4], n1);
    if (a[5]) gw32(a[5], n > n1 ? b->data : 0);
    if (a[6]) gw32(a[6], n - n1);
    return 0;
}
F(b_play) { (void)c; pthread_mutex_lock(&lk); Buf *b = B(a[0]); b->playing = 1; b->loop = a[3] & 1; pthread_mutex_unlock(&lk); return 0; }
F(b_set_pos) { (void)c; pthread_mutex_lock(&lk); Buf *b = B(a[0]); b->pos = (u64)(a[1] % b->size / (u32)(b->ch * b->bits / 8)) << 32; pthread_mutex_unlock(&lk); return 0; }
F(b_set_vol) { (void)c; pthread_mutex_lock(&lk); B(a[0])->vol = (s32)a[1]; gains(B(a[0])); pthread_mutex_unlock(&lk); return 0; }
F(b_set_pan) { (void)c; pthread_mutex_lock(&lk); B(a[0])->pan = (s32)a[1]; gains(B(a[0])); pthread_mutex_unlock(&lk); return 0; }
F(b_set_freq) { (void)c; Buf *b = B(a[0]); b->freq = a[1] ? a[1] : b->base_freq; return 0; }
F(b_stop) { (void)c; pthread_mutex_lock(&lk); B(a[0])->playing = 0; pthread_mutex_unlock(&lk); return 0; }
u32 dsound_create(void) { u32 o = mem_alloc(16); gw32(o, ds_vt); return o; }
void dsound_init(void) {
    static const char *const n1[] = {"QueryInterface", "AddRef", "Release", "CreateSoundBuffer", "GetCaps", "DuplicateSoundBuffer", "SetCooperativeLevel", "Compact", "GetSpeakerConfig", "SetSpeakerConfig", "Initialize"};
    static const HleFn f1[] = {qi, one, ok, create_buffer, ds_caps, duplicate, ok, ok, NULL, ok, ok};
    static const u8 k1[] = {3, 1, 1, 4, 2, 3, 3, 1, 2, 2, 2};
    ds_vt = com_vtable("IDirectSound", n1, f1, k1, 11);
    static const char *const n2[] = {"QueryInterface", "AddRef", "Release", "GetCaps", "GetCurrentPosition", "GetFormat", "GetVolume", "GetPan", "GetFrequency", "GetStatus", "Initialize",
        "Lock", "Play", "SetCurrentPosition", "SetFormat", "SetVolume", "SetPan", "SetFrequency", "Stop", "Unlock", "Restore"};
    static const HleFn f2[] = {qi, b_addref, b_release, b_caps, b_position, b_format, b_get_vol, b_get_pan, b_get_freq, b_status, ok, b_lock, b_play, b_set_pos, ok, b_set_vol, b_set_pan, b_set_freq, b_stop, ok, ok};
    static const u8 k2[] = {3, 1, 1, 2, 3, 4, 2, 2, 2, 2, 3, 8, 4, 2, 2, 2, 2, 2, 1, 5, 1};
    buf_vt = com_vtable("IDirectSoundBuffer", n2, f2, k2, 21);
}
