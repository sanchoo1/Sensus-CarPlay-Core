/* touch.c - see touch.h */
#include "car.h"
#include "touch.h"

static volatile int presses;
void touch_press(void) { presses++; }

/* ---- the picture's place, for touches ---- */
int touch_place(u32 *p)                                /* its corner on the screen, and how large it is for touches; 0: not known */
{
  return dipo.input && dipo.settings && dipo_peek(dipo.input + 0xC, p, 8) && dipo_peek(dipo.settings, p + 2, 8);
}
static u32 area_was[4];
void touch_area(const u32 *a)
{
  u32 v[4], thread = dipo_word(dipo.input + 8);
  if (dipo.input && dipo_peek(dipo.input + 0xC, v, 16) && memcmp(v, a, 16)) {
    if (!area_was[2]) memcpy(area_was, v, 16);
    LOG("[car] touches: from %u,%u %ux%u to %u,%u %ux%u", v[0], v[1], v[2], v[3], a[0], a[1], a[2], a[3]);
    dipo_poke(dipo.input + 0xC, a, 16);
  }
  if (thread && dipo_peek(thread + 0xF0, v, 16) && memcmp(v, a, 16)) dipo_poke(thread + 0xF0, a, 16);
}
void touch_put_back(void) { if (area_was[2]) touch_area(area_was); }
void touch_gone(void) { area_was[2] = 0; }

/* ---- fingers. DiPO.exe gets all touches itself, keeps the last 60 of them, and passes on those of one finger: which, the menu tells it, by the
 * number of the finger and the time from when it counts. We take both from what it keeps. ---- */
typedef struct { u32 finger, time, down, x, y; } touch;

/* IPILib needs its one IPI_ExternalInterface in the process and does not look whether it is there; without it the program ends at the first tap. */
static int (*finger_call(void))(BYTE, const u32 *, u32)
{
  static u32 room[512];                                /* 0x600 bytes are enough for it */
  HANDLE ipi = dll_load("IPILib.dll");
  void *(*have)(void) = dll_function(ipi, "?GetInstance@IPI_ExternalInterface@@KAPAV1@XZ");
  void (*make)(void *) = dll_function(ipi, "??_FIPI_ExternalInterface@@QAAXXZ");
  int (*name)(BYTE, const u32 *, u32) = dll_function(ipi, "?NotifyTouchEvent@IPI_DiPO@@SA?AW4IPI_RESULT@@EPAKK@Z");
  if (!have || !make || !name) return 0;
  log_sync();
  if (!have()) make(room);
  LOG("[touch] IPILib's object: %x", (u32)have());
  return have() ? name : 0;
}

/* The times are the lowest 16 bits of the unit's clock and begin anew every 65.5 seconds: here they are made whole. Compared as they
 * are, no touch arrives any more after that. */
static u32 whole(u32 time) { u32 now = GetTickCount() + 1000; return now - (u16)(now - time); }
static int apart(u32 a, u32 b) { int d = (int)(a - b); return d < 0 ? -d : d; }

/* The touches that DiPO.exe keeps, copied only when there are new ones: this is asked 125 times a second, and mostly nobody touches the screen. A new one goes
 * behind the last, so the end of the list moves; once it has KEPT_MOST of them the end stays, and the last one is another. DiPO.exe may be at work on the list
 * during a copy, so what was found changed is copied once more the next time, and is taken as it is only then. */
enum { KEPT_MOST = 60 };
static struct { u32 first, end; int settled; touch t[64]; } fingered;      /* settled: 2 once the copy is what is there */
static int kept_now(u32 first, u32 end)                /* how many there are in fingered.t */
{
  touch last;
  int n = (int)(end - first) / (int)sizeof(touch);
  if (n < 1 || n > 64) { fingered.settled = 0; return 0; }
  if (fingered.settled && (first != fingered.first || end != fingered.end)) fingered.settled = 0;
  if (fingered.settled == 2 && n >= KEPT_MOST && (!dipo_peek(end - sizeof last, &last, sizeof last) || memcmp(&last, &fingered.t[n - 1], sizeof last))) fingered.settled = 0;
  if (fingered.settled == 2) return n;
  if (!dipo_peek(first, fingered.t, (u32)n * sizeof(touch))) { fingered.settled = 0; return 0; }
  fingered.first = first; fingered.end = end; fingered.settled++;
  return n;
}

/* A touch is passed on when the page says that it was pressed. The unit does not tell the page of every swipe, so one that begins on the
 * picture is passed on without that; a tap is not, as it may be meant for something of the unit's over the picture. */
enum { OLD_TOUCH_MS = 1500, FROM_OUTSIDE_MS = 60 };
static DWORD fingers(void *unused)
{
  const touch *t = fingered.t;
  int (*name_finger)(BYTE, const u32 *, u32) = 0;
  int done = 0, waits = 0, named = 0, tried = 0, mode = PLACE_NONE;
  u32 outside = 0, outside_at = 0;                     /* this finger came in from outside the picture; up to when that was seen */
  u32 before = 0, named_at = 0, second = 0;            /* second: another finger that was down while one was passed on */
  (void)unused;
  touch_stack(4);
  for (;; Sleep(carplay_live == LIVE_YES ? 8 : 200)) {
    u32 k[4] = { 0 }, thread, now = GetTickCount();
    int n = 0, i, from = -1, last_down = -1;
    if (carplay_where != mode) { mode = carplay_where; fingered.settled = 0; done = presses; waits = 0; before = now | 1; }      /* what was touched in the other place is not for this one */
    if (carplay_live == LIVE_YES && !tried++) name_finger = finger_call();
    if (carplay_live != LIVE_YES || !name_finger) { fingered.settled = 0; waits = 0; done = presses; continue; }
    if (carplay_where != PLACE_FULL) { waits = 0; done = presses; continue; }      /* in the tile a tap is for the page, and a swipe for the unit */
    int pressed = done != presses;
    thread = dipo_word(dipo.input + 8);
    if (thread && dipo_peek(thread + 0x100, k, 16) && !k[0]) n = kept_now(k[2], k[3]);
    else fingered.settled = 0;                             /* meanwhile the list is emptied, and can come to the same length again */
    if (k[0]) {                                        /* one is being passed on, and all further ones of that number */
      touch t2;
      if (k[3] - k[2] >= sizeof t2 && k[3] - k[2] <= sizeof fingered.t && dipo_peek(k[3] - sizeof t2, &t2, sizeof t2) && t2.down) second = t2.finger;
      done = presses; waits = 0; continue;
    }
    if (second) {                                      /* the first one has let go. The other one was there with it: what it still does is no touch of its own */
      int sec_i = -1;
      for (i = n - 1; i >= 0; i--) if (t[i].finger == second) { sec_i = i; break; }
      if (sec_i >= 0 && t[sec_i].down && now - whole(t[sec_i].time) < 300) { before = whole(t[sec_i].time); done = presses; waits = 0; continue; }
      second = 0; before = now | 1;
    }
    /* Scan backward past any trailing/interleaved down==0 entries (e.g. 100 Hz IR-bezel edge channel) to find the newest real down finger. */
    for (i = n - 1; i >= 0 && (!before || (int)(whole(t[i].time) - before) > 0); i--) {
      if (t[i].down) { last_down = i; break; }
    }
    if (last_down >= 0) {
      u32 fid = t[last_down].finger;
      from = last_down;
      for (i = last_down - 1; i >= 0 && (!before || (int)(whole(t[i].time) - before) > 0); i--) {
        if (t[i].finger != fid) continue;              /* skip interleaved entries from other/ghost fingers */
        if (t[i].down) from = i;
        else break;                                    /* the up before this touch of the same finger */
      }
    }
    if (from >= 0 && (int)(now - whole(t[from].time)) > OLD_TOUCH_MS) from = -1;      /* an old one, that was not for the picture */
    int swipe = 0;
    if (from >= 0 && !pressed && now - named_at > 100) {       /* until then DiPO.exe may still have what was just passed on */
      const touch *f = &t[from];
      u32 fid = f->finger;
      for (i = from + 1; i < n; i++) if (t[i].finger == fid && t[i].down && apart(t[i].x, f->x) + apart(t[i].y, f->y) > 24) swipe = 1;
      /* What is outside the picture is kept as "up, in its corner", so a finger with that right in front of its touch came in from there. Only KEPT_MOST points are kept, of all fingers: once
       * that one is gone it is remembered, for as long as the oldest one left is of the touch that was seen then. Found by dkholode (Mjolnir 0.1.32) */
      u32 begins = whole(f->time);
      for (i = from - 1; i >= 0; i--) if (t[i].finger == fid) { if (!t[i].down) break; begins = whole(t[i].time); }
      if (i >= 0) outside = t[i].x == (u32)carplay_x && t[i].y == (u32)carplay_y && begins - whole(t[i].time) < FROM_OUTSIDE_MS ? fid : 0;
      else if (n < KEPT_MOST || fid != outside || outside_at - begins > OLD_TOUCH_MS) outside = 0;      /* nothing is missing in front of it, or it is another touch */
      if (outside) { outside_at = whole(t[last_down].time); swipe = 0; }
    }
    if (from < 0 || (!pressed && !swipe)) {
      if (pressed && ++waits > 50) {
        LOGD("[touch] a press that DiPO.exe does not have; %d kept, the last one %u ms ago, clock %u", n, n ? now - whole(t[n - 1].time) : 0, now);
        for (int d = n > 6 ? n - 6 : 0; d < n; d++)
          LOGD("[touch]   t[%d]: f=%u dt=%d down=%u", d, t[d].finger, (int)(now - whole(t[d].time)), t[d].down);
        done = presses; waits = 0;
      }
      continue;
    }
    before = whole(t[last_down].time); named_at = now; done = presses; waits = 0; outside = 0;
    if (!named++) log_sync();
    if (carplay_plane) trace(PATH_FINGER);
    /* shortcut: of a touch during which the 16 bits begin anew, what came after that and before this call is left out; matters once in thousands */
    int e = name_finger(1, &t[from].finger, t[from].time);
    fingered.settled = 0;                                  /* it empties the list */
    /* not where it was: other apps can read the log, and places on a keyboard are what was typed */
    LOGD("[touch] finger %u from %u: %d; %d kept%s", t[from].finger, t[from].time, e, n, swipe ? "; a swipe that the page was not told of" : "");
  }
  return 0;
}

void touch_start(void) { thread_start("fingers", fingers, 0, 0, 249); }
