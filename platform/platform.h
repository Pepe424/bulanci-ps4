/* What a platform provides. Everything above this line is portable. */
#ifndef PLATFORM_H
#define PLATFORM_H
#include <stdint.h>
enum { PE_KEY = 1, PE_MOUSE_MOVE, PE_MOUSE_BUTTON, PE_CHAR, PE_QUIT };
typedef struct {
    int type;
    int a, b; /* key: DirectInput scan code, down | move: x, y in game pixels | button: 0 left 1 right, down | char: UTF-16 unit */
} PlatEvent;
int plat_init(void);
/* Show a frame. bpp is 16 (RGB565) or 32 (XRGB). Returns 0 if the display is still busy; the
 * caller then offers the newest picture again. */
int plat_present(const void *pixels, int w, int h, int pitch, int bpp);
int plat_poll(PlatEvent *e);
/* Current state of up to four controllers; leave a slot zero when nothing is connected. */
enum { PAD_UP = 1, PAD_DOWN = 2, PAD_LEFT = 4, PAD_RIGHT = 8, PAD_CROSS = 16, PAD_CIRCLE = 32, PAD_SQUARE = 64, PAD_TRIANGLE = 128,
       PAD_L = 256, PAD_R = 512, PAD_OPTIONS = 1024 };
#define MAX_PADS 4
typedef struct { int connected; unsigned buttons; int lx, ly; /* -128..127 */ } PadState;
void plat_pads(PadState pads[MAX_PADS]);
uint64_t plat_time_us(void);
void plat_sleep_us(uint64_t us);
void plat_log(const char *line);
void plat_fatal(const char *why);
_Noreturn void plat_exit(int code);
const char *plat_data_dir(void); /* read-only: holds bulanci.exe */
const char *plat_save_dir(void); /* writable: settings, temporary files, extra levels (*.eap) */
/* Pull-model stereo s16 output; fill is called from an audio thread. */
int plat_audio_start(int rate, void (*fill)(int16_t *out, int frames));
#endif
