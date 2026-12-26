#ifndef BULANCI_H
#define BULANCI_H
#include <stdint.h>
/* Keys of each local player: left, right, up, down, fire, change weapon. Returns the player count. */
int game_local_keys(uint8_t keys[4][6]);
struct Cpu;
/* Scroll the visible list by the pages asked for on a controller. Call from the message loop. */
void game_scroll(struct Cpu *c);
#endif
