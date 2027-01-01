/* size.h - how large a picture the iPhone is asked for, and how many a second. The only file that writes those places. */
#pragma once
#include "internal.h"

extern volatile int size_wish;                         /* 1: the large size, -1: the unit's own, 0: nothing to do. From any thread; done at the next look */
extern int size_between;                               /* the iPhone's session has been ended by rejoin30.c, and the next one has not begun */
void size_rate(u32 fps);
void size_remembered(void);
int size_known(const u32 *v, int n);                   /* the first n of width, height, both in mm, features, pictures a second. 1: ours, 0: the unit's or another preset, -1: neither */
int size_keep(void);                                   /* after each look: does what is wished. Gives carplay_size, or -1: it cannot be written, or is not what was expected */
int size_settings(int ours);
void size_put_back(int size);                          /* the app ends. size: the last carplay_size */
enum { UNIT_W = 748, UNIT_H = 480 };
