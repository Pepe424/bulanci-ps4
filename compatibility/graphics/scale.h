#ifndef SCALE_H
#define SCALE_H
#include <stdint.h>
/* Fit w x h into dw x dh keeping its aspect ratio, black bars around. Output is 0xffRRGGBB,
 * dpitch in pixels. Edges stay crisp: pixels are only blended where they meet. */
void scale_frame(const void *src, int w, int h, int pitch, int bpp, uint32_t *dst, int dw, int dh, int dpitch);
#endif
