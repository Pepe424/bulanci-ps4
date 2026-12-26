/* The only places where the port changes or reads the game itself: four local players
 * (the original menu stops at three), scrolling lists, and the key set of each local player for the controllers.
 * The hook_* functions run before the instruction named in tools/recompiler/bulanci.json. */
#include "bulanci.h"
#include "../input/pads.h"
#include "../win32/win32.h"
#define APP 0x004b3b88u          /* CBulanci* */
#define STRINGS 0x004afbbcu      /* localized string table */
#define EXTRA_NAME 0x004ae6b8u   /* first of the game's spare player names */
#define NAMES3 (0x004ae614u + 12) /* default names for three local players */
static u32 gr8(u32 a) { return *(u8 *)G8(a); }
static void gw8(u32 a, u32 v) { *(u8 *)G8(a) = (u8)v; }
enum { GAME = 0x284, FIRST_LOCAL = 0x36, LOCALS = 0x37, KEYSETS = 0xaa, PLAYER_KEYS = 0xdd, PLAYER = 0x23 };

static u32 call1(Cpu *c, u32 fn, u32 self, u32 n, const u32 *a) {
    u32 keep = c->ecx;
    c->ecx = self;
    u32 r = rt_guest_call(c, fn, n, a);
    c->ecx = keep;
    return r;
}

/* CStartGame1 constructor: the "on this computer" list gets a fourth entry. */
void hook_local_list(Cpu *c) {
    u32 s = mem_alloc(4), eax = c->eax;
    gw32(s, 0);
    call1(c, 0x42d510, s, 1, (u32[]){gr32(gr32(STRINGS) + 0xa4)});
    call1(c, 0x4075f0, gr32(c->esi + 0x90), 2, (u32[]){gr32(s), 0}); /* takes the string over */
    mem_free(s);
    c->eax = eax;
}
/* The controls below move down by the height of that entry. */
void hook_local_label(Cpu *c) { gw32(c->eax + 4, gr32(c->eax + 4) + 20); }
void hook_local_radio(Cpu *c) { gw32(c->ecx + 4, gr32(c->ecx + 4) + 20); }

/* End of the rule that greys out impossible local counts: four needs a new game for four. */
void hook_local_rule(Cpu *c) {
    u32 mode = gr8(gr32(c->esi + 0x88) + 0x68), total = gr8(gr32(c->esi + 0x8c) + 0x68), list = gr32(c->esi + 0x90);
    u32 ok = mode == 0 && total == 3;
    call1(c, 0x403d20, list, 2, (u32[]){3, ok});
    if (!ok && gr8(list + 0x68) == 3) call1(c, 0x403cc0, list, 1, (u32[]){mode == 0 && total ? total : 2});
}

/* Player rows {colour, key set, name}. The game stores them for 1, 2 and 3 local players only.
 * shortcut: colours and names chosen for four local players last until exit, save them if missed. */
static u32 rows4(Cpu *c) {
    static u32 rows;
    if (!rows) {
        static const u8 colour[] = {0, 2, 4, 6};
        rows = mem_alloc(24);
        for (u32 k = 0; k < 4; k++) {
            gw8(rows + 6 * k, colour[k]);
            gw8(rows + 6 * k + 1, k);
            gw32(rows + 6 * k + 2, 0);
            call1(c, 0x42d510, rows + 6 * k + 2, 1, (u32[]){k < 3 ? gr32(NAMES3 + 4 * k) : gr32(EXTRA_NAME)});
        }
    }
    return rows;
}
void hook_rows_read(Cpu *c) { if (gr8(c->esi + LOCALS) == 4) c->ebp = rows4(c); }
void hook_rows_write(Cpu *c) { if (gr8(c->esi + LOCALS) == 4) c->eax = rows4(c) + 6 * c->edi - 0x3e; }

int game_local_keys(u8 keys[4][6]) {
    u32 app = gr32(APP);
    if (!app) return 0;
    u32 g = app + GAME, n = gr8(g + LOCALS), first = gr8(g + FIRST_LOCAL), sets = gr32(g + KEYSETS);
    if (!sets || !n || first + n > 4) return 0;
    for (u32 k = 0; k < n; k++) {
        u32 set = gr8(g + PLAYER_KEYS + PLAYER * (first + k));
        if (set > 3) return 0;
        for (u32 j = 0; j < 6; j++) keys[k][j] = (u8)gr8(gr32(sets + 4 * set) + j);
    }
    return (int)n;
}

/* The list drawn last follows the controllers' shoulder buttons. */
static u32 list;
void hook_list_draw(Cpu *c) { if (gr32(c->ecx + 0x94) && gr32(gr32(c->ecx + 0x94) + 0xac)) list = c->ecx; }
void game_scroll(Cpu *c) {
    enum { LIST = 0x48077c, SCROLLBAR = 0x47fbdc, POS = 0xb0, PAGE = 12 * 15 };
    int n = pads_pages();
    if (!n || !list) return;
    u32 bar = gr32(list + 0x94);
    if (gr32(list) != LIST || gr32(bar) != SCROLLBAR) { list = 0; return; } /* closed: freeing overwrites the class */
    call1(c, 0x404f70, bar, 1, (u32[]){gr32(bar + POS) + (u32)(n * PAGE)});
}
