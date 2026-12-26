#ifndef WIN32_H
#define WIN32_H
#include "../../runtime/runtime.h"
void win32_add(const char *name, HleFn fn, u32 nargs);
u32 win32_import(const char *name);
void win32_init(void);
void rt_bind_thread(Cpu *c);
/* COM objects live in guest memory: { vtable, native index }. */
u32 com_vtable(const char *prefix, const char *const *names, const HleFn *fns, const u8 *nargs, u32 n);
u32 com_unimplemented(Cpu *c, const u32 *a);
void ddraw_init(void);
void dsound_init(void);
void dinput_init(void);
u32 dsound_create(void);
void dplay_init(void);
u32 dplay_create(void);
u32 dplay_lobby_create(void);
int win32_guid_eq(u32 p, const char *hex32);
/* Input shared by the window procedure and DirectInput. */
void dinput_key(int scan, int down);
int dinput_polled(void); /* the game read the keyboard device just now: a match is running */
int ddraw_frame_end(void); /* 1 if something was drawn since the last call */
void win32_pump(void);
extern int win32_client_w, win32_client_h;
int win32_resolve(u32 wpath, char *out, size_t n, int create);
void win32_utf8(u32 wstr, char *out, size_t n);
void win32_signal_event(u32 h);
int win32_quitting(void);
#endif
