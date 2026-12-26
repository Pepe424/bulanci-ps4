/* DirectPlay 4 for one machine: a session, its local players and their message queues.
 * The game sends all its events through DirectPlay even when everyone sits at one screen.
 * Remote play is not implemented: searching for sessions finds none. */
#include "../win32/win32.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#define F(n) static u32 n(Cpu *c, const u32 *a)
#define DPERR(k) (0x88770000u + (k))
#define NOMESSAGES DPERR(190)
#define TOOSMALL DPERR(30)
#define INVALIDPLAYER DPERR(150)
#define NOSESSIONS DPERR(220)
typedef struct Msg { struct Msg *next; u32 from, to, size; u8 data[]; } Msg;
typedef struct { u32 id, event, data, dsize, sname, lname; } Player;
static Player pl[32];
static u32 dp_vt, next_id = 0x10001, session, session_size, sname, spass;
static Msg *head, **tail = &head;
static u32 nmsg;
static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;

static Player *player(u32 id) { for (int k = 0; k < 32; k++) if (id && pl[k].id == id) return &pl[k]; return NULL; }
static u32 dupw(u32 s) {
    if (!s) return 0;
    u32 n = 0;
    while (gr16(s + 2 * n)) n++;
    u32 p = mem_alloc(2 * n + 2);
    memcpy(G8(p), G8(s), 2 * n + 2);
    return p;
}
static void queue(u32 from, u32 to, const void *d, u32 n) {
    Msg *m = malloc(sizeof *m + n);
    m->next = NULL; m->from = from; m->to = to; m->size = n;
    memcpy(m->data, d, n);
    *tail = m; tail = &m->next; nmsg++;
    Player *p = player(to);
    if (p && p->event) win32_signal_event(p->event);
}
F(ok) { (void)c; (void)a; return 0; }
F(one) { (void)c; (void)a; return 1; }
F(qi) { (void)c; gw32(a[2], a[0]); return 0; }
F(enum_connections) { /* this, appguid, cb, ctx, flags */
    static const u8 sp[16] = {0xe0, 0x5e, 0xe9, 0x36, 0x77, 0x85, 0xcf, 0x11, 0x96, 0x0c, 0x00, 0x80, 0xc7, 0x53, 0x4e, 0x82}; /* TCP/IP */
    static const char nm[] = "TCP/IP";
    u32 b = mem_alloc(128);
    memset(G8(b), 0, 128);
    memcpy(G8(b), sp, 16);
    memcpy(G8(b + 16), sp, 16); /* the connection: opaque to the caller */
    for (u32 k = 0; nm[k]; k++) gw16(b + 80 + 2 * k, (u8)nm[k]);
    gw32(b + 48, 16); gw32(b + 56, b + 80);
    u32 v[6] = {b, b + 16, 32, b + 48, 1, a[3]};
    rt_guest_call(c, a[2], 6, v);
    mem_free(b);
    return 0;
}
F(enum_sessions) { (void)c; (void)a; return 0; }
F(open_session) { /* this, desc, flags */
    (void)c;
    rt_log("DirectPlay session open, flags %x", a[2]);
    if (!(a[2] & 2)) return NOSESSIONS; /* joining */
    session_size = gr32(a[1]);
    if (session_size < 80 || session_size > 256) return 0x80070057u;
    if (!session) session = mem_alloc(256);
    memcpy(G8(session), G8(a[1]), session_size);
    sname = dupw(gr32(a[1] + 48)); spass = dupw(gr32(a[1] + 52));
    gw32(session + 48, sname); gw32(session + 52, spass); gw32(session + 44, 0);
    for (u32 k = 0; k < 4; k++) if (!gr32(session + 8 + 4 * k)) gw32(session + 8 + 4 * k, 0x10203040u + k);
    memcpy(G8(a[1] + 8), G8(session + 8), 16);
    return 0;
}
F(close_session) {
    (void)c; (void)a;
    pthread_mutex_lock(&lk);
    for (int k = 0; k < 32; k++) { mem_free(pl[k].data); mem_free(pl[k].sname); mem_free(pl[k].lname); }
    memset(pl, 0, sizeof pl);
    while (head) { Msg *m = head; head = m->next; free(m); }
    tail = &head; nmsg = 0;
    pthread_mutex_unlock(&lk);
    return 0;
}
F(create_player) { /* this, id*, name, event, data, size, flags */
    (void)c;
    if (!session) return NOSESSIONS;
    int k = 0, n = 0;
    pthread_mutex_lock(&lk);
    while (k < 32 && pl[k].id) k++;
    if (k == 32) { pthread_mutex_unlock(&lk); return DPERR(0x82); }
    pl[k] = (Player){next_id++, a[3], 0, 0, 0, 0};
    if (a[5]) { pl[k].data = mem_alloc(a[5]); pl[k].dsize = a[5]; memcpy(G8(pl[k].data), G8(a[4]), a[5]); }
    if (a[2]) { pl[k].sname = dupw(gr32(a[2] + 8)); pl[k].lname = dupw(gr32(a[2] + 12)); }
    gw32(a[1], pl[k].id);
    for (int j = 0; j < 32; j++) n += pl[j].id != 0;
    gw32(session + 44, (u32)n);
    u32 m[12] = {3, 1, pl[k].id, (u32)n - 1, pl[k].data, pl[k].dsize, 16, 0, pl[k].sname, pl[k].lname, 0, 8 /* local */};
    for (int j = 0; j < 32; j++) if (pl[j].id && j != k) queue(0, pl[j].id, m, sizeof m);
    pthread_mutex_unlock(&lk);
    rt_log("DirectPlay player %x created", pl[k].id);
    return 0;
}
F(destroy_player) {
    (void)c;
    pthread_mutex_lock(&lk);
    Player *p = player(a[1]);
    if (!p) { pthread_mutex_unlock(&lk); return INVALIDPLAYER; }
    int n = 0;
    p->id = 0;
    for (int j = 0; j < 32; j++) n += pl[j].id != 0;
    gw32(session + 44, (u32)n);
    u32 m[16] = {5, 1, a[1], 0, 0, 0, 0, 16, 0, p->sname, p->lname, 0, 8};
    for (int j = 0; j < 32; j++) if (pl[j].id) queue(0, pl[j].id, m, 52);
    for (Msg **q = &head; *q;) if ((*q)->to == a[1]) { Msg *d = *q; *q = d->next; free(d); nmsg--; } else q = &(*q)->next;
    for (tail = &head; *tail; tail = &(*tail)->next) {}
    pthread_mutex_unlock(&lk);
    return 0;
}
static u32 send_(u32 from, u32 to, u32 data, u32 n) {
    u32 r = 0;
    pthread_mutex_lock(&lk);
    if (to == 0) { for (int k = 0; k < 32; k++) if (pl[k].id && pl[k].id != from) queue(from, pl[k].id, G8(data), n); }
    else if (player(to)) queue(from, to, G8(data), n);
    else r = INVALIDPLAYER;
    pthread_mutex_unlock(&lk);
    return r;
}
F(send_msg) { (void)c; return send_(a[1], a[2], a[4], a[5]); }
F(send_ex) { (void)c; if (a[9]) gw32(a[9], 0); return send_(a[1], a[2], a[4], a[5]); }
F(receive) { /* this, from*, to*, flags, data, size* */
    (void)c;
    u32 r = NOMESSAGES;
    pthread_mutex_lock(&lk);
    for (Msg **q = &head; *q; q = &(*q)->next) {
        Msg *m = *q;
        if ((a[3] & 2) && m->to != gr32(a[2])) continue;
        if ((a[3] & 4) && m->from != gr32(a[1])) continue;
        u32 cap = a[4] ? gr32(a[5]) : 0;
        gw32(a[1], m->from); gw32(a[2], m->to); gw32(a[5], m->size);
        if (cap < m->size) { r = TOOSMALL; break; }
        memcpy(G8(a[4]), m->data, m->size);
        r = 0;
        if (!(a[3] & 8)) { *q = m->next; if (tail == &m->next) tail = q; free(m); nmsg--; }
        break;
    }
    pthread_mutex_unlock(&lk);
    return r;
}
F(msg_count) { (void)c; u32 n = 0; pthread_mutex_lock(&lk); for (Msg *m = head; m; m = m->next) n += !a[1] || m->to == a[1]; pthread_mutex_unlock(&lk); gw32(a[2], n); return 0; }
F(msg_queue) { (void)c; u32 zero = 0; if (a[4]) gw32(a[4], zero); if (a[5]) gw32(a[5], zero); return 0; } /* sends complete at once */
F(get_caps) { (void)c; u32 p = a[1]; memset(G8(p + 4), 0, 36); gw32(p + 4, 2 | 4); gw32(p + 8, 65479); gw32(p + 16, 32); gw32(p + 20, 100000); gw32(p + 28, 1); gw32(p + 36, 1000); return 0; }
F(player_caps) { const u32 b[2] = {a[0], a[2]}; return get_caps(c, b); }
F(session_desc) {
    (void)c;
    if (!session) return NOSESSIONS;
    if (!a[1] || gr32(a[2]) < session_size) { gw32(a[2], session_size); return TOOSMALL; }
    memcpy(G8(a[1]), G8(session), session_size);
    return 0;
}
F(set_session_desc) { (void)c; if (!session) return NOSESSIONS; gw32(session + 4, gr32(a[1] + 4)); gw32(session + 40, gr32(a[1] + 40)); memcpy(G8(session + 64), G8(a[1] + 64), 16); return 0; }
F(get_data) { (void)c; Player *p = player(a[1]); if (!p) return INVALIDPLAYER; u32 cap = gr32(a[3]); gw32(a[3], p->dsize); if (!a[2] || cap < p->dsize) return p->dsize ? TOOSMALL : 0; memcpy(G8(a[2]), G8(p->data), p->dsize); return 0; }
F(set_data) { (void)c; Player *p = player(a[1]); if (!p) return INVALIDPLAYER; mem_free(p->data); p->data = a[3] ? mem_alloc(a[3]) : 0; p->dsize = a[3]; if (a[3]) memcpy(G8(p->data), G8(a[2]), a[3]); return 0; }
F(enum_players) { /* this, guid, cb, ctx, flags: cb(id, type, name, flags, ctx) */
    u32 n = mem_alloc(16);
    for (int k = 0; k < 32; k++) if (pl[k].id) {
        gw32(n, 16); gw32(n + 4, 0); gw32(n + 8, pl[k].sname); gw32(n + 12, pl[k].lname);
        u32 v[5] = {pl[k].id, 1, n, 8, a[3]};
        if (!rt_guest_call(c, a[2], 5, v)) break;
    }
    mem_free(n);
    return 0;
}
/* Lobby: only builds opaque address blobs for InitializeConnection. */
static u32 lobby_vt;
F(compound_address) { /* this, elements, count, addr, size* */
    (void)c;
    u32 cap = gr32(a[4]);
    gw32(a[4], 32);
    if (!a[3] || cap < 32) return TOOSMALL;
    memset(G8(a[3]), 0, 32);
    return 0;
}
u32 dplay_lobby_create(void) { u32 o = mem_alloc(8); gw32(o, lobby_vt); return o; }
u32 dplay_create(void) { u32 o = mem_alloc(8); gw32(o, dp_vt); return o; }
void dplay_init(void) {
    static const struct { const char *n; HleFn f; u8 k; } t[] = {
        {"QueryInterface", qi, 3}, {"AddRef", one, 1}, {"Release", ok, 1}, {"AddPlayerToGroup", 0, 3}, {"Close", close_session, 1}, {"CreateGroup", 0, 6},
        {"CreatePlayer", create_player, 7}, {"DeletePlayerFromGroup", 0, 3}, {"DestroyGroup", 0, 2}, {"DestroyPlayer", destroy_player, 2}, {"EnumGroupPlayers", 0, 6},
        {"EnumGroups", 0, 5}, {"EnumPlayers", enum_players, 5}, {"EnumSessions", enum_sessions, 6}, {"GetCaps", get_caps, 3}, {"GetGroupData", 0, 5}, {"GetGroupName", 0, 4},
        {"GetMessageCount", msg_count, 3}, {"GetPlayerAddress", 0, 4}, {"GetPlayerCaps", player_caps, 4}, {"GetPlayerData", get_data, 5}, {"GetPlayerName", 0, 4},
        {"GetSessionDesc", session_desc, 3}, {"Initialize", ok, 2}, {"Open", open_session, 3}, {"Receive", receive, 6}, {"Send", send_msg, 6}, {"SetGroupData", 0, 5},
        {"SetGroupName", 0, 4}, {"SetPlayerData", set_data, 5}, {"SetPlayerName", 0, 4}, {"SetSessionDesc", set_session_desc, 3}, {"AddGroupToGroup", 0, 3},
        {"CreateGroupInGroup", 0, 7}, {"DeleteGroupFromGroup", 0, 3}, {"EnumConnections", enum_connections, 5}, {"EnumGroupsInGroup", 0, 6},
        {"GetGroupConnectionSettings", 0, 5}, {"InitializeConnection", ok, 3}, {"SecureOpen", 0, 5}, {"SendChatMessage", 0, 5}, {"SetGroupConnectionSettings", 0, 4},
        {"StartSession", 0, 3}, {"GetGroupFlags", 0, 3}, {"GetGroupParent", 0, 3}, {"GetPlayerAccount", 0, 5}, {"GetPlayerFlags", 0, 3}, {"GetGroupOwner", 0, 3},
        {"SetGroupOwner", 0, 3}, {"SendEx", send_ex, 10}, {"GetMessageQueue", msg_queue, 6}, {"CancelMessage", ok, 3}, {"CancelPriority", ok, 4}};
    enum { N = sizeof t / sizeof *t };
    const char *n[N]; HleFn f[N]; u8 k[N];
    for (u32 j = 0; j < N; j++) { n[j] = t[j].n; f[j] = t[j].f; k[j] = t[j].k; }
    dp_vt = com_vtable("IDirectPlay4", n, f, k, N);
    static const char *const ln[] = {"QueryInterface", "AddRef", "Release", "Connect", "CreateAddress", "EnumAddress", "EnumAddressTypes", "EnumLocalApplications", "GetConnectionSettings",
        "ReceiveLobbyMessage", "RunApplication", "SendLobbyMessage", "SetConnectionSettings", "SetLobbyMessageEvent", "CreateCompoundAddress", "ConnectEx", "RegisterApplication", "UnregisterApplication", "WaitForConnectionSettings"};
    static const HleFn lf[] = {qi, one, ok, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, compound_address, 0, 0, 0, 0};
    static const u8 lk_[] = {3, 1, 1, 4, 7, 5, 5, 4, 4, 6, 5, 5, 4, 4, 5, 5, 3, 3, 2};
    lobby_vt = com_vtable("IDirectPlayLobby3", ln, lf, lk_, 19);
}
