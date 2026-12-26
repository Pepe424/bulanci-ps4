/* DirectDraw 1 on system memory surfaces. The visible surface goes to plat_present. */
#include "../win32/win32.h"
#include "../../platform/platform.h"
#include <string.h>
#define F(n) static u32 n(Cpu *c, const u32 *a)
#define DDERR_INVALIDPARAMS 0x80070057u
#define DDERR_NOTFOUND 0x887600ffu
typedef struct { int used, refs, w, h, bpp, pitch; u32 pix, caps, back, key_lo, key_hi, pal, clip, primary; } Surf;
static Surf surfs[1024];
static u32 dd_vt, surf_vt, clip_vt, pal_vt;
static int mode_w = 640, mode_h = 480, mode_bpp = 16;
static Surf *S(u32 o) { return &surfs[gr32(o + 4)]; }

static u32 new_obj(u32 vt, u32 idx) { u32 o = mem_alloc(16); gw32(o, vt); gw32(o + 4, idx); gw32(o + 8, 1); return o; }
static u32 new_surface(int w, int h, int bpp, u32 caps) {
    for (u32 k = 1; k < 1024; k++) if (!surfs[k].used) {
        Surf *s = &surfs[k];
        memset(s, 0, sizeof *s);
        s->used = 1; s->refs = 1; s->w = w; s->h = h; s->bpp = bpp; s->caps = caps;
        s->pitch = (w * (bpp / 8) + 15) & ~15;
        s->pix = mem_alloc((u32)(s->pitch * h) + 64);
        if (!s->pix) { s->used = 0; return 0; }
        memset(G8(s->pix), 0, (size_t)(s->pitch * h));
        return new_obj(surf_vt, k);
    }
    rt_log("out of surfaces");
    return 0;
}
/* The game draws a frame as several blits to the visible surface and has no flip, so a frame ends
 * when it next asks for messages. Loading screens never ask: those show on the blit itself. */
static Surf *shown;
static int dirty;
static u64 last_boundary;
static void present(Surf *s) {
    shown = s;
    dirty = 1;
    if (plat_time_us() - last_boundary > 50000 && plat_present(G8(s->pix), s->w, s->h, s->pitch, s->bpp)) dirty = 0;
}
int ddraw_frame_end(void) {
    last_boundary = plat_time_us();
    if (!dirty) return 0;
    if (plat_present(G8(shown->pix), shown->w, shown->h, shown->pitch, shown->bpp)) dirty = 0;
    return 1;
}

static void put_format(u32 p, int bpp) {
    memset(G8(p), 0, 32);
    gw32(p, 32); gw32(p + 4, bpp == 8 ? 0x60 : 0x40); gw32(p + 12, (u32)bpp);
    if (bpp == 16) { gw32(p + 16, 0xf800); gw32(p + 20, 0x7e0); gw32(p + 24, 0x1f); }
    if (bpp >= 24) { gw32(p + 16, 0xff0000); gw32(p + 20, 0xff00); gw32(p + 24, 0xff); }
}
static void put_desc(u32 p, Surf *s, u32 lp) {
    memset(G8(p + 4), 0, 104);
    gw32(p + 4, 0x100f | (lp ? 0x800 : 0)); /* CAPS|HEIGHT|WIDTH|PITCH|PIXELFORMAT */
    gw32(p + 8, (u32)s->h); gw32(p + 12, (u32)s->w); gw32(p + 16, (u32)s->pitch); gw32(p + 36, lp);
    put_format(p + 72, s->bpp);
    gw32(p + 104, s->caps);
}
F(ok) { (void)c; (void)a; return 0; }
F(addref) { (void)c; u32 r = gr32(a[0] + 8) + 1; gw32(a[0] + 8, r); return r; }
F(release) { (void)c; u32 r = gr32(a[0] + 8) - 1; gw32(a[0] + 8, r); if (!r) mem_free(a[0]); return r; }
F(qi) { rt_log("DirectDraw QueryInterface {%08x} from %08x", gr32(a[1]), c->retaddr); gw32(a[2], 0); return 0x80004002u; }

/* ---- IDirectDraw ---- */
F(dd_create_surface) { /* this, desc, out, outer */
    (void)c;
    u32 d = a[1], fl = gr32(d + 4), caps = fl & 1 ? gr32(d + 104) : 0;
    int w = fl & 4 ? (int)gr32(d + 12) : mode_w, h = fl & 2 ? (int)gr32(d + 8) : mode_h, bpp = mode_bpp;
    if (fl & 0x1000 && gr32(d + 84)) bpp = (int)gr32(d + 84);
    u32 o = new_surface(w, h, bpp, caps | (caps & 0x200 ? 0x4000 : 0));
    if (!o) return 0x8007000eu;
    Surf *s = S(o);
    s->primary = (caps & 0x200) != 0;
    if (fl & 0x20 && gr32(d + 20)) {
        s->back = new_surface(w, h, bpp, 0x4 | 0x40);
        s->caps |= 0x2018;
    }
    rt_log("surface %dx%dx%d caps %x back %u", w, h, bpp, caps, s->back != 0);
    gw32(a[2], o);
    return 0;
}
F(dd_create_clipper) { (void)c; gw32(a[2], new_obj(clip_vt, 0)); return 0; }
F(dd_create_palette) { (void)c; u32 o = new_obj(pal_vt, mem_alloc(1024)); memcpy(G8(gr32(o + 4)), G8(a[2]), 1024); gw32(a[3], o); return 0; }
F(dd_set_mode) { (void)c; rt_log("display mode %ux%ux%u", a[1], a[2], a[3]); if (a[3] != 16 && a[3] != 32) return 0x88760085u; mode_w = win32_client_w = (int)a[1]; mode_h = win32_client_h = (int)a[2]; mode_bpp = (int)a[3]; return 0; }
F(dd_get_mode) {
    (void)c;
    Surf s = {0};
    s.w = mode_w; s.h = mode_h; s.bpp = mode_bpp; s.pitch = mode_w * mode_bpp / 8;
    put_desc(a[1], &s, 0);
    gw32(a[1] + 4, 0x4100e); gw32(a[1] + 24, 60);
    return 0;
}
F(dd_caps) { (void)c; for (int k = 1; k < 3; k++) if (a[k]) { u32 n = gr32(a[k]); memset(G8(a[k] + 4), 0, n - 4); gw32(a[k] + 4, 0x40 | 0x400000); if (n >= 64) { gw32(a[k] + 60, 64 << 20); gw32(a[k] + 64, 64 << 20); } } return 0; }
F(dd_freq) { (void)c; gw32(a[1], 60); return 0; }
static u64 vb_phase(void) { return plat_time_us() * 60 % 1000000; }
F(dd_scanline) { (void)c; gw32(a[1], (u32)(vb_phase() * (u32)(mode_h + 40) / 1000000)); return 0; }
F(dd_vb_status) { (void)c; gw32(a[1], vb_phase() > 920000); return 0; }
F(dd_wait_vb) { (void)c; (void)a; u64 t = plat_time_us(); u64 n = (t * 60 / 1000000 + 1) * 1000000 / 60; plat_sleep_us(n - t); return 0; }
F(dd_enum_modes) { /* this, flags, desc, ctx, cb */
    u32 d = mem_alloc(108);
    static const int m[][3] = {{640, 480, 16}, {800, 600, 16}, {640, 480, 32}, {800, 600, 32}};
    for (int k = 0; k < 4; k++) {
        Surf s = {0};
        s.w = m[k][0]; s.h = m[k][1]; s.bpp = m[k][2]; s.pitch = s.w * s.bpp / 8;
        gw32(d, 108); put_desc(d, &s, 0); gw32(d + 4, 0x4100e);
        u32 v[2] = {d, a[3]};
        if (!rt_guest_call(c, a[4], 2, v)) break;
    }
    mem_free(d);
    return 0;
}

/* ---- IDirectDrawSurface ---- */
F(s_release) {
    (void)c;
    Surf *s = S(a[0]);
    if (--s->refs > 0) return (u32)s->refs;
    if (s->back) { Surf *b = S(s->back); mem_free(b->pix); b->used = 0; mem_free(s->back); }
    if (s == shown) dirty = 0;
    mem_free(s->pix);
    s->used = 0;
    mem_free(a[0]);
    return 0;
}
F(s_addref) { (void)c; return (u32)++S(a[0])->refs; }
static void fill(Surf *d, int x, int y, int w, int h, u32 v) {
    for (int j = 0; j < h; j++) {
        u8 *p = G8(d->pix) + (y + j) * d->pitch + x * d->bpp / 8;
        if (d->bpp == 32) for (int k = 0; k < w; k++) memcpy(p + 4 * k, &v, 4);
        else if (d->bpp == 16) for (int k = 0; k < w; k++) memcpy(p + 2 * k, &v, 2);
        else memset(p, (int)v, (size_t)w);
    }
}
static u32 blit(Surf *d, int dx, int dy, int dw, int dh, Surf *s, int sx, int sy, int sw, int sh, int keyed) {
    if (d->bpp != s->bpp || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return DDERR_INVALIDPARAMS;
    int B = d->bpp / 8;
    if (sx < 0 || sy < 0 || sx + sw > s->w || sy + sh > s->h) return 0x88760096u; /* INVALIDRECT */
    if (sw == dw && sh == dh) { /* clip */
        if (dx < 0) { sx -= dx; dw += dx; dx = 0; }
        if (dy < 0) { sy -= dy; dh += dy; dy = 0; }
        if (dx + dw > d->w) dw = d->w - dx;
        if (dy + dh > d->h) dh = d->h - dy;
        if (dw <= 0 || dh <= 0) return 0;
        int up = d == s && dy > sy;
        for (int k = 0; k < dh; k++) {
            int j = up ? dh - 1 - k : k;
            u8 *q = G8(d->pix) + (dy + j) * d->pitch + dx * B, *p = G8(s->pix) + (sy + j) * s->pitch + sx * B;
            if (!keyed) { memmove(q, p, (size_t)(dw * B)); continue; }
            for (int i = 0; i < dw; i++) { u32 v = 0; memcpy(&v, p + i * B, (size_t)B); if (v < s->key_lo || v > s->key_hi) memcpy(q + i * B, &v, (size_t)B); }
        }
        return 0;
    }
    for (int j = 0; j < dh; j++) {
        if (dy + j < 0 || dy + j >= d->h) continue;
        u8 *q = G8(d->pix) + (dy + j) * d->pitch, *p = G8(s->pix) + (sy + j * sh / dh) * s->pitch;
        for (int i = 0; i < dw; i++) {
            if (dx + i < 0 || dx + i >= d->w) continue;
            u32 v = 0;
            memcpy(&v, p + (sx + i * sw / dw) * B, (size_t)B);
            if (!keyed || v < s->key_lo || v > s->key_hi) memcpy(q + (dx + i) * B, &v, (size_t)B);
        }
    }
    return 0;
}
F(s_blt) { /* this, dstrect, src, srcrect, flags, fx */
    (void)c;
    Surf *d = S(a[0]);
    s32 r[4] = {0, 0, d->w, d->h}, q[4];
    if (a[1]) memcpy(r, G8(a[1]), 16);
    u32 e = 0;
    if (a[4] & 0x400) {
        int x = r[0] < 0 ? 0 : r[0], y = r[1] < 0 ? 0 : r[1], x2 = r[2] > d->w ? d->w : r[2], y2 = r[3] > d->h ? d->h : r[3];
        if (x2 > x && y2 > y) fill(d, x, y, x2 - x, y2 - y, gr32(a[5] + 80));
    } else if (a[2]) {
        Surf *s = S(a[2]);
        q[0] = q[1] = 0; q[2] = s->w; q[3] = s->h;
        if (a[3]) memcpy(q, G8(a[3]), 16);
        e = blit(d, r[0], r[1], r[2] - r[0], r[3] - r[1], s, q[0], q[1], q[2] - q[0], q[3] - q[1], (a[4] & 0x8000) != 0);
    } else { rt_log("Blt flags %x not supported", a[4]); e = 0x80004001u; }
    if (d->primary) present(d);
    return e;
}
F(s_bltfast) { /* this, x, y, src, srcrect, flags */
    (void)c;
    Surf *d = S(a[0]), *s = S(a[3]);
    s32 q[4] = {0, 0, s->w, s->h};
    if (a[4]) memcpy(q, G8(a[4]), 16);
    u32 e = blit(d, (s32)a[1], (s32)a[2], q[2] - q[0], q[3] - q[1], s, q[0], q[1], q[2] - q[0], q[3] - q[1], (a[5] & 1) != 0);
    if (d->primary) present(d);
    return e;
}
F(s_flip) { (void)c; Surf *s = S(a[0]); if (!s->back) return 0x8876023fu; Surf *b = S(s->back); u32 t = s->pix; s->pix = b->pix; b->pix = t; present(s); return 0; }
F(s_attached) { (void)c; Surf *s = S(a[0]); if (!s->back) { gw32(a[2], 0); return DDERR_NOTFOUND; } S(s->back)->refs++; gw32(a[2], s->back); return 0; }
F(s_get_caps) { (void)c; gw32(a[1], S(a[0])->caps); return 0; }
F(s_set_key) { (void)c; Surf *s = S(a[0]); if (a[2]) { s->key_lo = gr32(a[2]); s->key_hi = gr32(a[2] + 4); if (s->key_hi < s->key_lo) s->key_hi = s->key_lo; } return 0; }
F(s_get_key) { (void)c; gw32(a[2], S(a[0])->key_lo); gw32(a[2] + 4, S(a[0])->key_hi); return 0; }
F(s_format) { (void)c; put_format(a[1], S(a[0])->bpp); return 0; }
F(s_desc) { (void)c; put_desc(a[1], S(a[0]), 0); return 0; }
F(s_lock) { /* this, rect, desc, flags, event */
    (void)c;
    Surf *s = S(a[0]);
    u32 p = s->pix;
    if (a[1]) p += (u32)((s32)gr32(a[1] + 4) * s->pitch + (s32)gr32(a[1]) * s->bpp / 8);
    put_desc(a[2], s, p);
    return 0;
}
F(s_unlock) { (void)c; Surf *s = S(a[0]); if (s->primary) present(s); return 0; }

F(DirectDrawCreate) { (void)c; gw32(a[1], new_obj(dd_vt, 0)); return 0; }
void ddraw_init(void) {
    static const char *const n1[] = {"QueryInterface", "AddRef", "Release", "Compact", "CreateClipper", "CreatePalette", "CreateSurface", "DuplicateSurface", "EnumDisplayModes",
        "EnumSurfaces", "FlipToGDISurface", "GetCaps", "GetDisplayMode", "GetFourCCCodes", "GetGDISurface", "GetMonitorFrequency", "GetScanLine", "GetVerticalBlankStatus",
        "Initialize", "RestoreDisplayMode", "SetCooperativeLevel", "SetDisplayMode", "WaitForVerticalBlank"};
    static const HleFn f1[] = {qi, addref, release, ok, dd_create_clipper, dd_create_palette, dd_create_surface, NULL, dd_enum_modes, NULL, ok, dd_caps, dd_get_mode, NULL, NULL,
        dd_freq, dd_scanline, dd_vb_status, ok, ok, ok, dd_set_mode, dd_wait_vb};
    static const u8 k1[] = {3, 1, 1, 1, 4, 5, 4, 3, 5, 5, 1, 3, 2, 3, 2, 2, 2, 2, 2, 1, 3, 4, 3};
    dd_vt = com_vtable("IDirectDraw", n1, f1, k1, 23);
    static const char *const n2[] = {"QueryInterface", "AddRef", "Release", "AddAttachedSurface", "AddOverlayDirtyRect", "Blt", "BltBatch", "BltFast", "DeleteAttachedSurface",
        "EnumAttachedSurfaces", "EnumOverlayZOrders", "Flip", "GetAttachedSurface", "GetBltStatus", "GetCaps", "GetClipper", "GetColorKey", "GetDC", "GetFlipStatus",
        "GetOverlayPosition", "GetPalette", "GetPixelFormat", "GetSurfaceDesc", "Initialize", "IsLost", "Lock", "ReleaseDC", "Restore", "SetClipper", "SetColorKey",
        "SetOverlayPosition", "SetPalette", "Unlock", "UpdateOverlay", "UpdateOverlayDisplay", "UpdateOverlayZOrder"};
    static const HleFn f2[] = {qi, s_addref, s_release, NULL, NULL, s_blt, NULL, s_bltfast, NULL, NULL, NULL, s_flip, s_attached, ok, s_get_caps, NULL, s_get_key, NULL, ok,
        NULL, NULL, s_format, s_desc, ok, ok, s_lock, NULL, ok, ok, s_set_key, NULL, ok, s_unlock, NULL, NULL, NULL};
    static const u8 k2[] = {3, 1, 1, 2, 2, 6, 4, 6, 3, 3, 4, 3, 3, 2, 2, 2, 3, 2, 2, 3, 2, 2, 2, 3, 1, 5, 2, 1, 2, 3, 3, 2, 2, 6, 2, 3};
    surf_vt = com_vtable("IDirectDrawSurface", n2, f2, k2, 36);
    static const char *const n3[] = {"QueryInterface", "AddRef", "Release", "GetClipList", "GetHWnd", "Initialize", "IsClipListChanged", "SetClipList", "SetHWnd"};
    static const HleFn f3[] = {qi, addref, release, NULL, NULL, ok, NULL, ok, ok};
    static const u8 k3[] = {3, 1, 1, 4, 2, 3, 2, 3, 3};
    clip_vt = com_vtable("IDirectDrawClipper", n3, f3, k3, 9);
    static const char *const n4[] = {"QueryInterface", "AddRef", "Release", "GetCaps", "GetEntries", "Initialize", "SetEntries"};
    static const HleFn f4[] = {qi, addref, release, NULL, NULL, ok, ok};
    static const u8 k4[] = {3, 1, 1, 2, 5, 4, 5};
    pal_vt = com_vtable("IDirectDrawPalette", n4, f4, k4, 7);
    win32_add("DirectDrawCreate", DirectDrawCreate, 3);
}
