/* DirectInput: one keyboard device fed by the platform's key events. */
#include "../win32/win32.h"
#include "../../platform/platform.h"
#include <pthread.h>
#include <string.h>
static u8 keys[256];
static struct { u32 key, data, time, seq; } buf[256];
static u32 buf_r, buf_w, seq, event, dev_vt, di_vt;
static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;
void dinput_key(int scan, int down) {
    if (scan <= 0 || scan > 255) return;
    pthread_mutex_lock(&lk);
    if (keys[scan] != (down ? 0x80 : 0)) {
        keys[scan] = down ? 0x80 : 0;
        if (buf_w - buf_r == 256) buf_r++;
        buf[buf_w % 256].key = (u32)scan; buf[buf_w % 256].data = keys[scan];
        buf[buf_w % 256].time = (u32)(plat_time_us() / 1000) + 100000; buf[buf_w++ % 256].seq = ++seq;
    }
    pthread_mutex_unlock(&lk);
    if (event) win32_signal_event(event);
}
#define F(n) static u32 n(Cpu *c, const u32 *a)
F(ok) { (void)c; (void)a; return 0; }
F(addref) { (void)c; (void)a; return 2; }
F(release) { (void)c; (void)a; return 0; }
F(qi) { (void)c; gw32(a[2], a[0]); return 0; }
F(create_device) { (void)c; u32 o = mem_alloc(8); gw32(o, dev_vt); gw32(a[2], o); return 0; }
static u64 polled;
int dinput_polled(void) { return polled && plat_time_us() - polled < 200000; }
F(get_state) { (void)c; polled = plat_time_us(); win32_pump(); pthread_mutex_lock(&lk); memset(G8(a[2]), 0, a[1]); memcpy(G8(a[2]), keys, a[1] < 256 ? a[1] : 256); pthread_mutex_unlock(&lk); return 0; }
F(get_data) { /* this, size, data, count*, flags */
    (void)c;
    win32_pump();
    pthread_mutex_lock(&lk);
    u32 n = 0, cap = gr32(a[3]), r = buf_r;
    for (; n < cap && r != buf_w; n++, r++)
        if (a[2]) { u32 p = a[2] + n * a[1]; gw32(p, buf[r % 256].key); gw32(p + 4, buf[r % 256].data); gw32(p + 8, buf[r % 256].time); gw32(p + 12, buf[r % 256].seq); }
    if (!(a[4] & 1)) buf_r = r;
    pthread_mutex_unlock(&lk);
    gw32(a[3], n);
    return 0;
}
F(set_event) { (void)c; event = a[1]; return 0; }
F(DirectInputCreateW) { (void)c; u32 o = mem_alloc(8); gw32(o, di_vt); gw32(a[2], o); return 0; }
void dinput_init(void) {
    static const char *const n1[] = {"QueryInterface", "AddRef", "Release", "CreateDevice", "EnumDevices", "GetDeviceStatus", "RunControlPanel", "Initialize"};
    static const HleFn f1[] = {qi, addref, release, create_device, NULL, ok, NULL, ok};
    static const u8 k1[] = {3, 1, 1, 4, 5, 2, 3, 3};
    di_vt = com_vtable("IDirectInput", n1, f1, k1, 8);
    static const char *const n2[] = {"QueryInterface", "AddRef", "Release", "GetCapabilities", "EnumObjects", "GetProperty", "SetProperty", "Acquire", "Unacquire",
        "GetDeviceState", "GetDeviceData", "SetDataFormat", "SetEventNotification", "SetCooperativeLevel", "GetObjectInfo", "GetDeviceInfo", "RunControlPanel", "Initialize"};
    static const HleFn f2[] = {qi, addref, release, NULL, NULL, NULL, ok, ok, ok, get_state, get_data, ok, set_event, ok, NULL, NULL, NULL, ok};
    static const u8 k2[] = {3, 1, 1, 2, 4, 3, 3, 1, 1, 3, 5, 2, 2, 3, 4, 2, 3, 4};
    dev_vt = com_vtable("IDirectInputDevice", n2, f2, k2, 18);
    win32_add("DirectInputCreateW", DirectInputCreateW, 4);
}
