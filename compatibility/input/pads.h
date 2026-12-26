#ifndef PADS_H
#define PADS_H
#include "../../platform/platform.h"
/* Turn controller states into the game's key and mouse events. Feed once per poll, then drain.
 * keys: each local player's left, right, up, down, fire, change weapon (nkeys players). */
void pads_update(const PadState pads[MAX_PADS], const uint8_t keys[MAX_PADS][6], int nkeys, int in_match, uint64_t now_us);
int pads_next(PlatEvent *e);
/* Pages to scroll a list since the last call: L1/L2 up, R1/R2 down, repeating while held. */
int pads_pages(void);
#endif
