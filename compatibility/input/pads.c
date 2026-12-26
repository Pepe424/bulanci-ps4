/* Each controller plays one local player through that player's key set.
 * Outside a match any controller moves the mouse cursor. */
#include "pads.h"
static uint8_t held[MAX_PADS][6]; /* scan code each button holds down, 0 if up */
static int esc, click, page, pages;
static uint64_t page_at;
static float cx = 400, cy = 300;
static int sx = -1, sy = -1;
static uint64_t last;
static PlatEvent q[128];
static int qn, qr;
static void put(int t, int a, int b) { if (qn < 128) q[qn++] = (PlatEvent){t, a, b}; }
int pads_pages(void) { int n = pages; pages = 0; return n; }
int pads_next(PlatEvent *e) { if (qr == qn) { qr = qn = 0; return 0; } *e = q[qr++]; return 1; }

void pads_update(const PadState p[MAX_PADS], const uint8_t keys[MAX_PADS][6], int nkeys, int in_match, uint64_t now) {
    float dt = last ? (float)(now - last) / 1e6f : 0;
    if (dt > 0.05f) dt = 0.05f;
    last = now;
    int want_esc = 0, want_click = 0, want_page = 0;
    float mx = 0, my = 0;
    for (int k = 0; k < MAX_PADS; k++) {
        unsigned b = p[k].connected ? p[k].buttons : 0;
        int x = p[k].connected ? p[k].lx : 0, y = p[k].connected ? p[k].ly : 0;
        int ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
        /* The game moves in four directions: take the stick's dominant axis. */
        int sl = 0, sr = 0, su = 0, sd = 0;
        if (ax > 48 || ay > 48) { if (ax > ay) { sl = x < 0; sr = x > 0; } else { su = y < 0; sd = y > 0; } }
        int want[6] = {(b & PAD_LEFT) || sl, (b & PAD_RIGHT) || sr, (b & PAD_UP) || su, (b & PAD_DOWN) || sd,
                       (b & (PAD_CROSS | PAD_R)) != 0, (b & (PAD_SQUARE | PAD_TRIANGLE | PAD_L)) != 0};
        for (int j = 0; j < 6; j++) {
            uint8_t w = in_match && k < nkeys && want[j] ? keys[k][j] : 0;
            if (w == held[k][j]) continue;
            if (held[k][j]) put(PE_KEY, held[k][j], 0);
            if (w) put(PE_KEY, w, 1);
            held[k][j] = w;
        }
        want_esc |= (b & PAD_OPTIONS) || (!in_match && (b & PAD_CIRCLE));
        if (in_match) continue;
        want_click |= (b & PAD_CROSS) != 0;
        want_page += ((b & PAD_R) != 0) - ((b & PAD_L) != 0);
        if (ax > 20) mx += (float)x / 128.f * (float)ax / 128.f * 700.f;
        if (ay > 20) my += (float)y / 128.f * (float)ay / 128.f * 700.f;
        mx += (float)(((b & PAD_RIGHT) != 0) - ((b & PAD_LEFT) != 0)) * 260.f;
        my += (float)(((b & PAD_DOWN) != 0) - ((b & PAD_UP) != 0)) * 260.f;
    }
    want_page = (want_page > 0) - (want_page < 0);
    if (want_page != page) { page = want_page; if (page) pages = page; page_at = now + 400000; } /* a short press waits for the next drawing */
    else if (page && now >= page_at) { pages += page; page_at = now + 100000; }
    cx += mx * dt; cy += my * dt;
    if (cx < 0) cx = 0;
    if (cx > 799) cx = 799;
    if (cy < 0) cy = 0;
    if (cy > 599) cy = 599;
    if (!in_match && ((int)cx != sx || (int)cy != sy)) { sx = (int)cx; sy = (int)cy; put(PE_MOUSE_MOVE, sx, sy); }
    if (want_click != click) { click = want_click; put(PE_MOUSE_BUTTON, 0, click); }
    if (want_esc != esc) { esc = want_esc; put(PE_KEY, 1, esc); }
}
