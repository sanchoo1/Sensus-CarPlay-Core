/* inside.c - what the unit's own CarPlay library lacks: a second screen, for the iPhone's map on the driver display, and a second finger. This file's
 * code does not run in the app: into.c copies it into the unit's DiPO.exe.
 *
 * TWO FINGERS (every unit whose DipoClient.dll is known; the places are in inside->at)
 * The library tells the iPhone of a touch screen for one finger, and sends each report of it through a pointer in that screen's object. DiPO.exe itself
 * sees all fingers: it passes one on and keeps the others in a list.
 *
 *   inside_info:     the description in the answer to /info is replaced by one with two fingers, and the screen's pointer leads to us, both or neither
 *   inside_report:   the second finger is taken from DiPO.exe's list and added to the report, on the library's own thread: nothing is asked again and
 *                    again, and nothing waits
 *
 * That it can be done at this pointer was found by mazzarin (Stormbreaker, GPL 2), and so were the places in the library of an IHU 3.0.
 *
 * THE MAP
 * An iPhone draws a map of its own for a car's instrument cluster, whatever is open on the middle screen, if the car names a second screen in
 * its answer to /info. It then asks (SETUP) for a stream of type 111 beside the main one, 110. The unit's DipoClient.dll knows 110 only, and
 * leaves 111 unanswered. It keeps two pointers to functions in its server, and one in each session, which it calls on the way:
 *
 *   inside_info:     while it puts the answer to /info together, for its last entry: the second screen is added
 *   inside_session:  a phone has connected: the session's pointer is set
 *   inside_setup:    just before it answers a SETUP: the answer for 111 is added, with a port, at which reader() waits for the stream
 *
 * No code of the unit is changed. The stream's key and its decryption are the library's own functions. What was read goes into a ring in this
 * memory, from where map.c takes it.
 *
 * An IHU 3.0's library shuts its line for commands to the iPhone on the queue that its requests come in on, and looks at nothing while it does so. So what is
 * to be said goes into that queue there, and the end of the session is seen (inside_over), after which nothing touches it. mazzarin found that, all the places
 * in that library, and that a thread there has to begin in ARM code (Stormbreaker 0.1.16, resize/inside30.c, GPL 2); the map was seen in a car that way.
 *
 * Rules here: no variable, no text and no function from outside this file, as nothing of the app is there: also no division, for which the compiler
 * calls a function. All that is needed is in `inside`. */
#include "inside.h"

#define HERE __attribute__((section(".text$in_m"), used))
#define LIB(at) (p->lib + (at))
#define FN(type, at) ((type)(at))
#define MEM(at) (*(volatile u32 *)(at))
typedef u32 (*f1)(u32); typedef u32 (*f2)(u32, u32); typedef u32 (*f3)(u32, u32, u32); typedef u32 (*f4)(u32, u32, u32, u32);
typedef u64 (*g3)(u32, u32, u32); typedef u32 (*f5)(u32, u32, u32, u32, u32); typedef u32 (*f6)(u32, u32, u32, u32, u32, u32); typedef u32 (*f7)(u32, u32, u32, u32, u32, u32, u32);

enum { NO_SOCKET = -1, MAP_STREAM = 111, OP_PICTURE = 0, OP_SETTINGS = 1, UTF8 = 0x08000100 };
#define FIONBIO 0x8004667Eu

/* Where the library calls: r0 to r11 and lr are kept, the C function gets them and says where to go on. 0: back, with r0 as it has set it. */
#define HOOK(name, does) \
  __attribute__((naked, section(".text$in_m"), used)) void name(void) { \
    __asm__("push {r0-r11, lr}\n mov r4, sp\n bic r5, r4, #7\n mov sp, r5\n mov r1, r4\n mov r0, r12\n bl " #does "\n mov sp, r4\n mov r12, r0\n cbz r0, 1f\n pop {r0-r11, lr}\n bx r12\n 1: pop {r0-r11, pc}\n"); }

__attribute__((naked, section(".text$in_a"), used)) void inside_begin(void) { __asm__("bx lr\n"); }      /* the linker sorts by what is behind the $ */
__attribute__((naked, section(".text$in_z"), used)) void inside_end(void) { __asm__("bx lr\n"); }

HERE static u32 dictionary(inside *p) { return FN(f4, LIB(p->at.dict_new))(0, 0, LIB(p->at.dict_keys), LIB(p->at.dict_values)); }
HERE static u32 text(inside *p, const char *s) { return FN(f3, LIB(p->at.text_new))(0, (u32)s, UTF8); }
HERE static void drop(inside *p, u32 thing) { if (thing) FN(f1, LIB(p->at.release))(thing); }
HERE static void set_number(inside *p, u32 dict, u32 key, u32 v)
{
  if (p->at.dict_set_number) { FN(f4, LIB(p->at.dict_set_number))(dict, key, v, 0); return; }
  u32 n = FN(f4, LIB(p->at.number_new))(v, 0, 0, 0);
  if (n) FN(f3, LIB(p->at.dict_set))(dict, key, n);
  drop(p, n);
}
HERE static void number(inside *p, u32 dict, u32 key, u32 v) { set_number(p, dict, LIB(key), v); }
HERE static void word(inside *p, u32 dict, u32 key, const char *s)
{
  u32 t = text(p, s);
  if (t) FN(f3, LIB(p->at.dict_set))(dict, key, t);
  drop(p, t);
}
HERE static void number_as(inside *p, u32 dict, const char *name, u32 v)      /* under a word that the library does not have */
{
  u32 key = text(p, name);
  if (key) set_number(p, dict, key, v);
  drop(p, key);
}
HERE static u32 area(inside *p, u32 x, u32 y, u32 w, u32 h)
{
  u32 d = dictionary(p);
  if (d) { number_as(p, d, p->key_x, x); number_as(p, d, p->key_y, y); number(p, d, p->at.k_width, w); number(p, d, p->at.k_height, h); }
  return d;
}
/* The iPhone puts the turn card and the middle of the map into the safe area; the map itself fills the whole picture. One that is as wide as the
 * picture has room for a column at the side, and the map's middle moves away from it. */
HERE static int areas(inside *p, u32 screen)
{
  u32 whole = area(p, 0, 0, p->width, p->height), safe = area(p, p->safe[0], p->safe[1], p->safe[2], p->safe[3]);
  u32 list = FN(f3, LIB(p->at.list_new))(0, 0, LIB(p->at.list_values)), key = text(p, p->areas), key_safe = text(p, p->key_safe);
  int ok = whole && safe && list && key && key_safe;
  if (ok) {                                            /* all or nothing: with half of it an iPhone does not stay */
    FN(f3, LIB(p->at.dict_set))(whole, key_safe, safe); FN(f2, LIB(p->at.list_add))(list, whole); FN(f3, LIB(p->at.dict_set))(screen, key, list);
    number_as(p, screen, p->key_first, 0);
  }
  drop(p, key_safe); drop(p, key); drop(p, list); drop(p, safe); drop(p, whole);
  return ok;
}
HERE static void features(inside *p, u32 dict, u32 key)      /* the list ["altScreen", "viewAreas"] under that key, unless there is something already */
{
  if (!key || FN(f2, LIB(p->at.dict_get))(dict, key)) return;
  u32 list = FN(f3, LIB(p->at.list_new))(0, 0, LIB(p->at.list_values)), t = text(p, p->alt), t2 = text(p, p->areas);
  if (list && t && t2) { FN(f2, LIB(p->at.list_add))(list, t); FN(f2, LIB(p->at.list_add))(list, t2); FN(f3, LIB(p->at.dict_set))(dict, key, list); }
  drop(p, t2); drop(p, t); drop(p, list);
}
HERE static u32 a_list(inside *p, u32 dict, u32 key)
{
  int e = 0;
  u32 list = dict ? FN(f4, LIB(p->at.dict_typed))(dict, LIB(key), FN(u32 (*)(void), LIB(p->at.list_type))(), (u32)&e) : 0;
  return e ? 0 : list;
}

/* ---- two fingers ---- */
#define SYNC() __asm__ volatile("dmb ish" ::: "memory")
HERE static u32 own_screen(inside *p, u32 data)          /* 1: this is the library's own description */
{
  if (!data || FN(f1, LIB(p->at.data_bytes))(data) != p->at.own_bytes) return 0;
  const volatile u8 *is = (const volatile u8 *)FN(f1, LIB(p->at.data_at))(data), *own = (const volatile u8 *)LIB(p->at.own);
  for (u32 i = 0; i < p->at.own_bytes; i++) if (is[i] != own[i]) return 0;
  return 1;
}
HERE static u32 describe(inside *p, u32 answer)          /* 1: the answer has our description now */
{
  int e = 0;
  u32 list = FN(f4, LIB(p->at.dict_typed))(answer, LIB(p->at.hid), FN(u32 (*)(void), LIB(p->at.list_type))(), (u32)&e);
  u32 n = e || !list ? 0 : FN(f1, LIB(p->at.list_count))(list);
  for (u32 i = 0; i < n; i++) {
    u32 d = FN(f4, LIB(p->at.list_typed))(list, i, FN(u32 (*)(void), LIB(p->at.dict_type))(), (u32)&e);
    if (e || !d || !own_screen(p, FN(f2, LIB(p->at.dict_get))(d, LIB(p->at.screen)))) { e = 0; continue; }
    u32 ours = FN(f3, LIB(p->at.data_new))(0, (u32)p->screen, SCREEN_BYTES), is = 0;
    if (!ours) return 0;
    FN(f3, LIB(p->at.dict_set))(d, LIB(p->at.screen), ours);
    is = FN(f2, LIB(p->at.dict_get))(d, LIB(p->at.screen)) == ours;      /* it says nothing when it has no memory */
    FN(f1, LIB(p->at.release))(ours);
    return is;
  }
  return 0;
}
/* The description and the reports have to fit each other, or no touch works at all. The library ties its touch screen to the session before it answers /info: only if
 * it is as expected, for a session that we have seen from its beginning, anything is changed. The list in the answer is made anew for each. */
HERE static void two_fingers(inside *p, const u32 *r)
{
  const u32 *kept = r + 13 + p->at.stack;              /* what the function between has kept of the one that puts the answer together: r4 and on. That has the answer in r5 */
  if (r[1] != LIB(p->at.asked) || kept[p->at.from] != LIB(p->at.asks)) return;
  if (!p->client_session) { p->missed = MISSED_SESSION; return; }
  if (p->at.conn && kept[p->at.back] != LIB(p->at.answers)) { p->missed = MISSED_CALLER; return; }
  if ((p->at.conn ? MEM(kept[p->at.conn] + 8) : kept[4]) != p->client_session) { p->missed = MISSED_OTHER; return; }
  u32 client = MEM(LIB(p->at.client)), screen = client ? MEM(client + p->at.touch) : 0, ours = (u32)p->thunk[HOOK_REPORT];
  if (!screen) { p->missed = MISSED_SCREEN; return; }
  if (MEM(screen + p->at.context) != p->client_session) { p->missed = MISSED_TIE; return; }      /* this answer has no touch screen yet */
  if (p->fingers == TOLD_OWN || p->fingers == TOLD_ONE) return;      /* what an iPhone has heard stays so until it connects anew */
  if (!p->pinch && p->fingers != TOLD_TWO) { p->fingers = TOLD_OWN; return; }
  p->fingers = (MEM(screen + p->at.report) == LIB(p->at.event) || MEM(screen + p->at.report) == ours) && describe(p, kept[1]) ? TOLD_TWO : TOLD_ONE;
  SYNC();
  if (p->fingers == TOLD_TWO) MEM(screen + p->at.report) = ours;
}

typedef struct { u32 finger, time, down, x, y; } touch;
enum { T_PASSED = 0x100, T_FIRST = 0x108, T_END = 0x10C, KEPT_BYTES = 64 * sizeof(touch), LOOKED_AT = 12, OLD_MS = 150 };
/* DiPO.exe's own things can go at any moment, as when the iPhone is unplugged during a touch: they are only read through the system, which says no where a plain read would end DiPO.exe */
HERE static int look_at(inside *p, u32 at, void *to, u32 n)
{
  enum { SELF = 0x42 };                                /* this process */
  u32 got = 0;
  return at && FN(u32 (*)(u32, u32, void *, u32, u32 *), p->does[DO_READ])(SELF, at, to, n, &got);
}
/* The newest that DiPO.exe keeps of the second finger. It is at work on the list on another thread: it puts a touch behind the last, and moves the end after that. Once there are 60 it moves all of
 * them by one first, so what we copy may be the one before; never anything else. */
HERE static int second_now(inside *p, touch *is)
{
  enum { FROM = T_PASSED, FIRST = (T_FIRST - FROM) / 4, END = (T_END - FROM) / 4, WORDS = END + 1 };
  u32 input = 0, thread = 0, list[WORDS];
  touch t[LOOKED_AT];
  if (!look_at(p, p->input, &input, 4) || !input || !look_at(p, input + 8, &thread, 4) || !thread || !look_at(p, thread + FROM, list, sizeof list)) return 0;
  u32 n = list[END] - list[FIRST], many = 0, bytes = 0;
  if (!list[FIRST] || n > KEPT_BYTES) return 0;
  while (many < LOOKED_AT && bytes + sizeof(touch) <= n) { many++; bytes += sizeof(touch); }      /* no division in inside.c */
  if (!many || !look_at(p, list[END] - bytes, t, bytes)) return 0;
  while (many--) {
    is->finger = t[many].finger; is->time = t[many].time; is->down = t[many].down & 0xFF; is->x = t[many].x; is->y = t[many].y;
    if (is->finger == list[0]) continue;
    if (p->second) {
      if (is->finger != p->second) continue;            /* a third one is not for the iPhone */
      return is->down && (u16)(FN(u32 (*)(void), p->does[DO_TICKS])() - is->time) < OLD_MS;
    }
    if (!is->down) continue;                            /* skip down=0 edge/ghost channels (e.g. 100 Hz IR bezel) */
    return (u16)(FN(u32 (*)(void), p->does[DO_TICKS])() - is->time) < OLD_MS;
  }
  return 0;
}
HERE static void put(u8 *to, u32 number, u32 down, u32 x, u32 y) { to[0] = (u8)number; to[1] = (u8)down; to[2] = (u8)x; to[3] = (u8)(x >> 8); to[4] = (u8)y; to[5] = (u8)(y >> 8); }

/* deviceEvent(screen, 2: a report, how it went, report, bytes, session), on the library's thread for its touch screen */
HERE u32 inside_on_report(inside *p, u32 *r)
{
  enum { REPORT = 2 };
  const u8 *from = (const u8 *)r[3];
  if (r[1] != REPORT || r[2] || r[13] != ONE_BYTES || r[14] != p->client_session) return LIB(p->at.event);
  if (p->fingers != TOLD_TWO) return LIB(p->at.event);
  u32 down = from[0] & 1, x = from[1] | (u32)from[2] << 8, y = from[3] | (u32)from[4] << 8, there = 0;
  touch t;
  if (down) there = (u32)second_now(p, &t);
  if (there) {
    u32 placed = p->placed; SYNC();
    u32 w = p->size[0], h = p->size[1], by_x = p->scale[0], by_y = p->scale[1];
    t.x -= p->area[0]; t.y -= p->area[1];
    SYNC();
    if (!placed || !p->placed || t.x > w || t.y > h) there = 0;      /* the app is just writing it anew, or it is outside */
    else { p->second = t.finger; p->last[0] = t.x * by_x >> 16; p->last[1] = t.y * by_y >> 16; }
  } else p->second = 0;                                /* it ends with the first at the latest: DiPO.exe passes nothing on after that */
  put(p->report, 0, down, x, y); put(p->report + FINGER_BYTES, 1, there, p->last[0], p->last[1]);      /* one that is up is where it was last */
  r[13] = TWO_BYTES; r[3] = (u32)p->report;
  return LIB(p->at.event);
}

/* copyProperty(server, name, qualifier, error, ours): asked for "vehicleInformation" (on an IHU 3.0 "nightMode"), one of the last things for /info. The answer so
 * far is in the caller's caller's r5, which the function between has kept at its stack's start. */
HERE u32 inside_on_info(inside *p, u32 *r)
{
  u32 go_on = LIB(p->at.copy), *kept = r + 13 + p->at.stack;
  two_fingers(p, r);
  if (!p->on || r[1] != LIB(p->at.asked) || kept[p->at.from] != LIB(p->at.asks)) return go_on;
  if (p->at.async && (!p->client_session || kept[4] != p->client_session)) return go_on;      /* the stream could not be answered, nor its end be seen */
  u32 answer = kept[1], screens = a_list(p, answer, p->at.k_displays), d = screens ? dictionary(p) : 0;
  if (!d) { p->error = 1; return go_on; }
  number(p, d, p->at.k_type, MAP_STREAM);              /* an iPhone does without. An adapter for CarPlay without a cable may tell the screens apart by it: head units of VW say it too */
  number(p, d, p->at.k_features, 0); number(p, d, p->at.k_fps, p->fps);
  number(p, d, p->at.k_width, p->width); number(p, d, p->at.k_height, p->height); number(p, d, p->at.k_wide, p->wide_mm); number(p, d, p->at.k_high, p->high_mm);
  word(p, d, LIB(p->at.k_uuid), p->id);
  u32 key = text(p, p->key_url);
  if (key) word(p, d, key, p->url);
  drop(p, key);
  key = text(p, p->extended);
  if (key && areas(p, d)) { FN(f2, LIB(p->at.list_add))(screens, d); features(p, answer, key); } else p->error = 1;      /* an iPhone wants both or neither */
  drop(p, key);
  drop(p, d);
  p->infos++;
  return go_on;
}

HERE u32 inside_on_session(inside *p, u32 *r)           /* sessionCreated(server, session, ours): the library's client fills in the session's functions */
{
  FN(f4, LIB(p->at.made))(r[0], r[1], r[2], r[3]);
  p->client_session = r[1]; p->fingers = TOLD_NOTHING; p->missed = MISSED_NOTHING; p->second = 0;
  if (!p->room) return 0;                              /* there has been no map since DiPO.exe was started */
  if (MEM(r[1] + p->at.s_setup) != LIB(p->at.setup) || (p->at.async && MEM(r[1] + p->at.s_over) != LIB(p->at.over))) p->error = 2;
  else {
    if (p->at.async) MEM(r[1] + p->at.s_over) = (u32)p->thunk[HOOK_OVER];
    MEM(r[1] + p->at.s_setup) = (u32)p->thunk[HOOK_SETUP];
  }
  p->sessions++;
  return 0;
}

HERE static void end_as(inside *p, u32 how, u32 what, u32 part) { p->end_how = how; p->end_what = what; p->end_part = part; }
HERE static int all(inside *p, u8 *to, u32 n)
{
  u32 whole = n;
  while (n) {
    int k = (int)FN(f4, p->does[DO_RECV])(p->conn, (u32)to, n, 0);
    if (k <= 0) {
      u32 error = k ? FN(f1, p->does[DO_ERROR])(0) : 0;      /* at once, before anything else is called */
      end_as(p, p->closing ? END_OURS : k ? END_ERROR : END_CLOSED, error, whole - n);
      return 0;
    }
    to += k; n -= (u32)k;
  }
  return 1;
}
HERE static void into_ring(inside *p, u32 at, const u8 *from, u32 n)      /* n: a multiple of 4 */
{
  for (u32 i = 0; i < n; i += 4) *(volatile u32 *)(p->ring + ((at + i) & (INSIDE_RING - 1))) = *(const u32 *)(const void *)(from + i);
}

/* ---- commands to the iPhone ---- */
enum { STEP_NONE, STEP_CLOSER, STEP_FURTHER };
HERE static void send(inside *p, u32 session, u32 name_or_0, const char *word_or_0, const char *url, int step)
{
  u32 d = dictionary(p), params = dictionary(p);       /* which screen is meant is said in "params": beside the type it is not read, and the iPhone takes the middle one */
  if (d && params) {
    if (word_or_0) word(p, d, LIB(p->at.k_type), word_or_0); else FN(f3, LIB(p->at.dict_set))(d, LIB(p->at.k_type), LIB(name_or_0));
    word(p, params, LIB(p->at.k_uuid), p->id);
    if (url) word(p, params, LIB(p->at.k_url), url);
    if (step) number_as(p, params, p->key_zoom, step == STEP_FURTHER);
    FN(f3, LIB(p->at.dict_set))(d, LIB(p->at.k_params), params);
    FN(f4, LIB(p->at.send_command))(session, d, p->at.async ? (u32)p->thunk[HOOK_ANSWER] : 0, 0);
  }
  drop(p, params); drop(p, d);
}
/* show_wanted: what the map is to look like, once more now that it is there: an iPhone may leave out the layout in the first address (mib2q-carplay-rgi
 * does the same), or as it was chosen anew. key_wanted: a whole picture, as dipo_command_force_keyframe does. step_wanted: the map closer or further
 * away. The iPhone knows steps only and does not say where it stands, so they are counted here, from the stream's beginning, and an app that starts
 * later goes on from there */
HERE static void say(inside *p, u32 session)
{
  if (p->key_wanted) { p->key_wanted = 0; send(p, session, p->at.k_force_key, 0, 0, STEP_NONE); }
  if (p->show_wanted) { p->show_wanted = 0; send(p, session, 0, p->show, p->url, STEP_NONE); }
  int left = p->step_wanted ? p->zoom_to - p->zoomed : 0;
  p->step_wanted = 0;
  if (left) { send(p, session, 0, p->zoom, 0, left > 0 ? STEP_CLOSER : STEP_FURTHER); p->zoomed += left > 0 ? 1 : -1; }
}
/* Steps that come too soon after the map, or too fast, are lost: 6 seconds and 0.6 are what klusekP's receiver waits, which cites CrEaK/mh2p-cluster */
enum { ZOOM_FIRST = 6000, ZOOM_EVERY = 600 };
HERE static void say_soon(inside *p)
{
  if (p->zoomed != p->zoom_to && p->zoom_next) {
    u32 now = FN(f1, p->does[DO_TICKS])(0);
    if ((int)(now - p->zoom_next) >= 0) { p->zoom_next = (now + ZOOM_EVERY) | 1; p->step_wanted = 1; }
  }
  if (!(p->key_wanted | p->show_wanted | p->step_wanted) || p->posted) return;
  if (!p->at.async) { say(p, p->session); return; }
  if (!p->queue) return;
  p->posted = 1;
  FN(f3, LIB(p->at.async))(p->queue, (u32)p, (u32)p->thunk[HOOK_TELL]);
}
HERE u32 inside_on_tell(inside *p, u32 *r)              /* from the library's queue. The session may end on another thread: inside_on_over waits until this is through */
{
  (void)r;
  p->busy = 1; SYNC();
  u32 session = p->session;                            /* read once: from here on it is 0, or inside_on_over waits */
  if (session && MEM(session + p->at.s_events)) say(p, session); else p->key_wanted = p->show_wanted = p->step_wanted = 0;
  p->posted = 0; SYNC(); p->busy = 0;
  return 0;
}
HERE u32 inside_on_answer(inside *p, u32 *r) { (void)p; (void)r; return 0; }      /* what the iPhone says to it: the map itself shows that */
HERE u32 inside_on_over(inside *p, u32 *r)              /* sessionFinalized(session, ours) */
{
  enum { MOST_MS = 2000 };
  if (r[0] == p->session) {
    p->session = 0; SYNC();
    for (u32 ms = 0; p->busy && ms < MOST_MS; ms++) FN(f1, p->does[DO_SLEEP])(1);
  }
  return LIB(p->at.over);
}
HERE static int more(inside *p)                         /* waits for the next one, and says meanwhile what there is to say */
{
  for (;;) {
    u32 set[2] = { 1, p->conn }, time[2] = { 0, 200000 };
    say_soon(p);
    if (FN(f5, p->does[DO_SELECT])(0, (u32)set, 0, 0, (u32)time)) return all(p, p->head, 128);
  }
}

/* the stream: 128 bytes with the length, the kind at 4, then the data. Only pictures are encrypted. */
HERE u32 inside_reader(inside *p)
{
  u32 no = 0, shown = 0;
  FN(f3, p->does[DO_IOCTL])(p->listener, FIONBIO, (u32)&no);      /* the library makes it one that does not wait */
  p->conn = FN(f3, p->does[DO_ACCEPT])(p->listener, 0, 0);
  FN(f1, p->does[DO_CLOSESOCKET])(p->listener);
  p->listener = (u32)NO_SOCKET;
  if (p->conn == (u32)NO_SOCKET) return 0;             /* it never came, so it has not ended either */
  FN(f3, p->does[DO_IOCTL])(p->conn, FIONBIO, (u32)&no);
  p->start = p->put;
  p->came++;
  while (more(p)) {
    u32 n = *(u32 *)(void *)p->head, kind = p->head[4], head[2];
    if (n > INSIDE_ROOM - 4) { end_as(p, END_PIECE, n, kind); break; }
    if (!all(p, p->room, n)) break;
    if (kind == OP_PICTURE && p->sealed == 2) {        /* ChaCha20-Poly1305: a number for each picture, the 128 bytes are signed too, 16 bytes of signature behind */
      int e = 0;
      if (n < 16) { end_as(p, END_PIECE, n, kind); break; }
      n -= 16;
      FN(f3, LIB(p->at.chacha_begin))((u32)p->chacha, (u32)p->key, (u32)p->nonce);
      FN(f3, LIB(p->at.chacha_also))((u32)p->chacha, (u32)p->head, 128);
      u32 done = FN(f4, LIB(p->at.chacha_run))((u32)p->chacha, (u32)p->room, n, (u32)p->room);
      done += FN(f4, LIB(p->at.chacha_end))((u32)p->chacha, (u32)p->room + done, (u32)p->room + n, (u32)&e);
      if (e || done != n) { p->bad++; p->error = 0x100; end_as(p, END_PICTURE, n, kind); break; }
      for (int i = 0; i < 8 && !++p->nonce[i]; i++) ;
    } else if (kind == OP_PICTURE && p->sealed == 1 && FN(f4, LIB(p->at.aes_run))((u32)p->aes, (u32)p->room, n, (u32)p->room)) { p->bad++; end_as(p, END_PICTURE, n, kind); break; }
    if (kind == OP_SETTINGS && !n) continue;           /* an IHU 3.0's iPhone begins with an empty one: those before are still good */
    if (kind == OP_SETTINGS && n <= INSIDE_SETTINGS) {
      p->settings_bytes = 0;
      for (u32 i = 0; i < n; i++) p->settings[i] = p->room[i];
      __sync_synchronize();
      p->settings_bytes = n;
    }
    if (kind == OP_PICTURE && !shown++) { p->show_wanted = 1; p->zoom_next = (FN(f1, p->does[DO_TICKS])(0) + ZOOM_FIRST) | 1; say_soon(p); }
    if (kind == OP_PICTURE || kind == OP_SETTINGS) {
      u32 at = p->put, whole = (n + 3) & ~3u;
      head[0] = n; head[1] = kind;
      into_ring(p, at, (const u8 *)head, 8); into_ring(p, at + 8, p->room, whole);
      __sync_synchronize();
      p->put = at + 8 + whole;
    }
  }
  p->end_at = FN(f1, p->does[DO_TICKS])(0);
  FN(f1, p->does[DO_CLOSESOCKET])(p->conn);
  p->conn = (u32)NO_SOCKET;
  SYNC();
  p->ended++;
  return 0;
}

HERE static int still_reading(inside *p)               /* the reader before this one: its sockets are closed, so it ends */
{
  if (!p->thread) return 0;
  p->closing = 1; SYNC();
  if (p->listener != (u32)NO_SOCKET) FN(f1, p->does[DO_CLOSESOCKET])(p->listener);
  if (p->conn != (u32)NO_SOCKET) FN(f1, p->does[DO_CLOSESOCKET])(p->conn);
  if (FN(f2, p->does[DO_WAIT])(p->thread, 2000)) return 1;
  FN(f1, p->does[DO_CLOSE])(p->thread);
  p->thread = 0; p->closing = 0;
  return 0;
}

HERE static u32 open_stream(inside *p, u32 session, u32 stream)      /* gives 0, or where it failed */
{
  int e = 0;
  u32 port = 0;
  u64 id = FN(g3, LIB(p->at.dict_number))(stream, LIB(p->at.k_id), (u32)&e);
  if (e || !id) return 3;
  if (still_reading(p)) return 4;
  if (p->sealed == 1) FN(f1, LIB(p->at.aes_end))((u32)p->aes);
  p->sealed = 0;
  if (p->at.s_paired && MEM(session + p->at.s_paired)) {
    for (int i = 0; i < 8; i++) p->nonce[i] = 0;
    if (FN(f7, LIB(p->at.key_new))(session, (u32)id, (u32)(id >> 32), 0, 0, 32, (u32)p->key)) return 5;
    p->sealed = 2;
  } else {
    FN(f6, LIB(p->at.key_old))(session + p->at.s_key, 16, (u32)id, (u32)(id >> 32), (u32)p->key, (u32)p->iv);
    if (FN(f3, LIB(p->at.aes_begin))((u32)p->aes, (u32)p->key, (u32)p->iv)) return 6;
    p->sealed = 1;
  }
  p->conn = p->listener = (u32)NO_SOCKET;
  p->show_wanted = p->key_wanted = p->step_wanted = p->zoom_next = 0; p->zoomed = 0;
  if (p->at.async) {                                   /* the queue is kept as the library keeps one: the car may stop its server before the session is over. No thread of ours needs the one from before */
    u32 requests = MEM(LIB(p->at.requests)), queue = requests ? MEM(requests + 4) : 0;
    if (queue) __atomic_fetch_add((u32 *)(queue + 4), 1, __ATOMIC_SEQ_CST);
    if (p->queue) FN(f1, LIB(p->at.let_go))(p->queue);
    p->queue = queue; p->posted = 0;
  }
  p->session = session;
  if (FN(f7, LIB(p->at.listen))(*(volatile u16 *)(session + p->at.s_family), 1, 6, 0, (u32)&port, (u32)(-176 * 1024), (u32)&p->listener)) return 7;
  p->thread = FN(f6, p->does[DO_THREAD])(0, 32768, p->reader, (u32)p, 0, 0);
  if (!p->thread) { FN(f1, p->does[DO_CLOSESOCKET])(p->listener); p->listener = (u32)NO_SOCKET; return 8; }
  p->port = port;
  return 0;
}

/* The function called before a SETUP is answered: the request is in the caller's r9, on an IHU 3.0 on its stack. The answer is where its own caller wants
 * it: a pointer to that place was its third argument, sp + 0x10 there. */
HERE u32 inside_on_setup(inside *p, u32 *r)
{
  u32 go_on = LIB(p->at.setup), *kept = r + 13 + p->at.setup_stack, *above = kept + 9;
  if (r[12] != LIB(p->at.setup_from) || kept[p->at.setup_back] != LIB(p->at.setup_caller)) { p->error = 9; return go_on; }
  u32 request = r[p->at.request], answer = above[0x10 / 4], streams = a_list(p, request, p->at.k_streams);
  p->setups++;
  if (!p->on || !answer) return go_on;
  if (!streams) {
    u32 key = text(p, p->key_features);
    features(p, answer, key);
    drop(p, key);
    return go_on;
  }
  u32 n = FN(f1, LIB(p->at.list_count))(streams);
  for (u32 i = 0; i < n; i++) {
    int e = 0;
    u32 stream = FN(f4, LIB(p->at.list_typed))(streams, i, FN(u32 (*)(void), LIB(p->at.dict_type))(), (u32)&e);
    if (e || !stream || (u32)FN(g3, LIB(p->at.dict_number))(stream, LIB(p->at.k_type), (u32)&e) != MAP_STREAM) continue;
    p->asked++;
    u32 bad = open_stream(p, r[0], stream);
    if (bad) { p->error = bad; continue; }
    u32 d = dictionary(p);
    if (!d) continue;
    number(p, d, p->at.k_type, MAP_STREAM); number(p, d, p->at.k_port, p->port);
    FN(f2, LIB(p->at.add_stream))(answer, d);
    drop(p, d);
  }
  return go_on;
}

HOOK(inside_info, inside_on_info)
HOOK(inside_session, inside_on_session)
HOOK(inside_setup, inside_on_setup)
HOOK(inside_report, inside_on_report)
HOOK(inside_over, inside_on_over)
HOOK(inside_tell, inside_on_tell)
HOOK(inside_answer, inside_on_answer)
