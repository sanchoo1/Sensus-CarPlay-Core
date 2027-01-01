/* carplay.c - the phone's CarPlay picture in full view, from the unit's own programs.
 *
 * The unit's DiPO.exe talks to the iPhone. It tells the phone how large the picture may be, puts the H.264 it gets into shared memory
 * (the "ring"), from where the unit's player takes it, and hands touches on. The menu tells it with one call what is on the screen.
 * So nothing of that is done again here. Who does what:
 *   dipo.c      finds DiPO.exe, knows its build, reads and writes its memory
 *   size.c      writes a larger picture size (the unit has 748 x 480) to where DiPO.exe takes it from when an iPhone connects
 *   page.c      which page the next iPhone is for: the car's own CarPlay needs the unit's size
 *   menu.c      makes the menu's call
 *   turn.c      whose the screen is: says "CarPlay is on the screen" so that the phone sends its picture, and lends the screen to the car
 *   ring.c      reads along in the ring, gives the pictures to a decoder of our own, and keeps large ones from the unit's player
 *   adapter.c   an adapter in the iPhone's place, which takes the screen without being asked (a 3.2)
 *   touch.c     tells DiPO.exe where the picture is, and which finger is meant for it
 *   car32.c, car30.c    what is different between the kinds of unit
 * and here is the thread that has them do it, step by step, and what the page calls.
 * An iPhone that was connected before the app was opened was told the unit's size. If the app asks for it, it is made to connect once more: rejoin30.c.
 * Everything is in memory: when the unit restarts, it is as it was. No file or setting of the unit is changed. */
#include "adapter.h"
#include "marks.h"
#include "page.h"
#include "ring.h"
#include "size.h"
#include "touch.h"
#include "turn.h"
#include "unit.h"

volatile unsigned carplay_sum;
volatile int carplay_plane, carplay_lent, carplay_route, carplay_link, carplay_size, carplay_live, carplay_x, carplay_y, carplay_w, carplay_h;
volatile int carplay_ending, carplay_where;
static volatile int wanted, wants, may_under;          /* from the page. wants: what it has said last, though the picture may have ended since */

static inline const picture_way *its_way(void) { return dipo_at->kind->way; }
int carplay_waits(void) { return its_way()->waits(); }
int carplay_wanted_full(void) { return !carplay_ending && wanted && carplay_where == PLACE_FULL; }

/* ---- what is going on in DiPO.exe ---- */
static void guided(void)                               /* DiPOAppAppState: who guides. A route in the car's own navigation ends the iPhone's, and the other way round. */
{
  u32 turns = dipo_at->kind->guides ? dipo_word(dipo_at->input + 4) : 0, route = turns ? dipo_word(turns + 8) : 0;
  if (route > 2 || (int)route == carplay_route) return;
  LOG("[car] a route is guided by %s", !route ? "nobody" : route == 1 ? "the iPhone" : "the car's own navigation, which ends one of the iPhone's");
  carplay_route = (int)route;
}

int carplay_look(void)
{
  static u32 told[4] = { 99, 99, 99, 99 };
  static int refused;                                  /* this DiPO.exe cannot be written: the page says that it is out of reach */
  if (!dipo_read()) {                                  /* the next one may be written, and has a list of its own */
    refused = 0;
    if (dipo_at->kind->told_forget) dipo_at->kind->told_forget(1);
    return 0;
  }
  turn_who_has();
  guided();
  ring_look();
  if (told[0] != dipo.session || told[1] != dipo.status || told[2] != dipo.owner || told[3] != dipo.stream)
    LOG("[car] iPhone %u, on the screen %u, owner %u, stream %u", told[0] = dipo.session, told[1] = dipo.status, told[2] = dipo.owner, told[3] = dipo.stream);
  turn_await_word();
  if (!carplay_ending) page_look(carplay_where);
  int size = refused ? 0 : size_keep();
  if (size < 0) refused = 1;
  if (refused) size = size_wish = 0;
  carplay_size = size;
  carplay_link = refused ? LINK_CLOSED : dipo.session == 3 || dipo.session == 4 ? LINK_PHONE : LINK_READY;
  return 1;
}
void carplay_between_sessions(void) { size_between = 1; if (carplay_ending) size_wish = -1; carplay_look(); size_between = 0; }

/* ---- the place of a picture that lies under the window, which has to be known before the first picture can come: from the page's thread, when the app's
 * place changes, and from ours, when the picture's does ---- */
static lock placing;
static void place_under(void)
{
  static int x, y, w, h;
  if (!its_way()->under) return;
  lock_in(&placing);
  int to_w = carplay_where == PLACE_FULL && carplay_live > 0 && !carplay_ending ? carplay_w : 0, to_h = to_w ? carplay_h : 0, to_x = to_w ? carplay_x : 0, to_y = to_w ? carplay_y : 0;
  if (to_x != x || to_y != y || to_w != w || to_h != h) its_way()->place(x = to_x, y = to_y, w = to_w, h = to_h);
  lock_out(&placing);
}

/* ---- the thread's own notes ---- */
static u32 looked;                                     /* the last carplay_look() */
/* One try to get a picture, from asking the phone to seeing something. While turn_phase is OURS:
 *   ASKED    nothing has been seen yet. The times count from `since`
 *   OPENING  the same, but the unit's filters are being made for what has come (a 3.0): nothing is overdue -> ASKED
 *   SEEN     pictures come and are decoded -> OPENING, if the iPhone begins a picture of another size; -> ASKED, while something else covers the display
 * and while it is WAITING:
 *   QUIET    nothing is known of the phone: it is asked when the menu has been quiet for a while
 *   REFUSED  it has said no, and a yes may be right behind that: it is asked at once -> ASKED
 *   RETURNED it has given the screen back before anything was seen, and may take it again by itself: asked at once, too -> ASKED
 *   LET_GO   an adapter has let go of the screen, and takes it again by itself: it is not asked -> ASKED as soon as it has. The last picture stays */
enum { QUIET, REFUSED, RETURNED, LET_GO, ASKED, OPENING, SEEN };
static struct {
  int state;
  int tries;
  u32 changed;                                         /* since when the menu has said what it says now, or nothing may be asked */
  u32 since, asked_at;                                 /* the phone was asked. since: put off while nothing can be expected */
  u32 decoded, decoded_at;                             /* video_pictures at the last look, and since when; before SEEN: `since` */
  u32 given;                                           /* ring_count.pictures then */
  u32 came;                                            /* ring_count.pictures at the last watch() */
  u32 no_after;                                        /* REFUSED, RETURNED: so many ms after it was asked */
  int returned;                                        /* so often in a row it was RETURNED */
} shot;
static void await_first(int state, u32 now)            /* ASKED, OPENING: from now on */
{
  shot.state = state; shot.since = shot.decoded_at = now;
  shot.decoded = video_pictures; shot.given = ring_count.pictures;
}
/* A step gives ON for the next one, or AGAIN: this round is over */
enum { AGAIN, ON };

/* Whose the screen is after our picture. The phone keeps it if the car's own page may be next, or an adapter would take it again with nobody here to see that. Not with the large picture: the unit's own player fails with that, and
 * guard() does not outlast this app */
static void hand_over(void)
{
  int gone = carplay_where != PLACE_FULL || carplay_ending, small = carplay_w > 0 && carplay_w <= UNIT_W && carplay_h <= UNIT_H;
  if (gone && small && (turn_pass_on() || (carplay_ending && adapter_stays()))) return;
  if (turn_give_back() && !carplay_ending) adapter_returns(GetTickCount());
}

/* The picture is over: all is given back. how: carplay_live from now on */
static __attribute__((noinline)) void end_live(int how, const char *why)
{
  const picture_way *way = its_way();
  LOG("[car] end (%d), %s: %u pictures, %u key pictures, %u kB, the largest %u bytes, emptied %u times; decoded %u, drawn %u", how, why, ring_count.pictures, ring_count.keys, ring_count.bytes >> 10, ring_count.most, ring_count.freed, video_pictures, way->shown());
  turn_lent_end(); hand_over();
  shot.state = QUIET;
  touch_put_back();
  if (way->under) { carplay_w = 0; place_under(); }    /* before the filters go: an opening one would still put the picture up */
  way->stop();
  carplay_w = 0; ring_end();
  turn_to(IDLE, why);
  carplay_live = how;
}
/* it has failed: not tried any more until the page asks for it again */
static int give_up(int how, const char *why) { wanted = 0; end_live(how, why); return AGAIN; }

/* What each step does for each picture or in each round is given its way by run() */
#define STEP static inline __attribute__((always_inline))
STEP void picture_off(const picture_way *way) { way->stop(); carplay_w = 0; ring_need_key = 1; }      /* what the decoder holds is of the old stream */

/* how many pictures a second come, are decoded and are drawn, every five seconds: whether the decoder and the screen keep up */
STEP void speed(const picture_way *way, u32 now)
{
  static u32 from, came_then, decoded_then, drawn_then;
  static int least;
  int room = way->room();
  u32 t = now - from;
  if (from && t <= 8000 && ring_count.pictures >= came_then) {
    if (room < least) least = room;
    if (t < 5000) return;
    u32 came = ring_count.pictures - came_then, decoded = video_pictures - decoded_then, drawn = way->shown() - drawn_then;
    LOG("[speed] a second: %u came, %u decoded, %u drawn; the decoder's queue had at least %d places free", came * 1000 / t, decoded * 1000 / t, drawn * 1000 / t, least);
    dim_watch(came * 1000 / t, (way->under ? came : decoded) * 1000 / t, drawn * 1000 / t);
  }
  from = now | 1; came_then = ring_count.pictures; decoded_then = video_pictures; drawn_then = way->shown(); least = room;
}

/* ---- the steps of a round, in their order ---- */

/* What DiPO.exe has noted, when there may be something new. 0: DiPO.exe has ended */
STEP int look_there(const picture_way *way, const rejoin_way *again, u32 now, int wakes, int *once_more)
{
  int news = turn_phase >= OURS && turn_news(now);
  if (again && turn_phase == OURS && shot.state != SEEN && dipo.owner == OWNER_PHONE && dipo_word(dipo.screen + 0x1C) == OWNER_CAR) news = 1;      /* asked, and it says no: what follows on that is soon */
  if (!news && now - looked < (turn_phase || wakes ? 40u : 250u)) return 1;
  looked = now;
  if (way->under) way->round(1);
  if (carplay_look()) {
    if (again) *once_more = again->due() == DUE_NOW;   /* the connected iPhone has the small size, and can connect once more */
    adapter_beat(now, 1, carplay_where && wants);
    return 1;
  }
  LOGE("[car] DiPO.exe has ended");
  map_gone(); pinch_gone(); into_gone(); menu_gone(); touch_gone(); ring_gone(); adapter_gone(0);
  carplay_link = LINK_NONE; carplay_size = 0;          /* its handle stays open: the other thread may be using it */
  if (turn_phase >= WAITING) { turn_to(WAITING, "there is nobody to give it back to"); end_live(LIVE_NO, "DiPO.exe has ended"); }
  return 0;
}

/* Up to WAITING: CarPlay is to be shown, and the iPhone is ready to be asked.
 * An iPhone that is still connecting (3) is not asked yet: its connection then takes the screen anew, and DiPO.exe has the menu switch to its
 * own CarPlay page, which ends this app (seen once in a car). The same after it has connected (4), three of eight times in cars, until its first
 * word has come: see turn_await_word(). That it was asked a second after connecting has always been well in cars, so it is not asked before that either.
 * After 5 seconds it is asked all the same. An adapter may have taken the screen by then, and is not asked. */
STEP int begin(const picture_way *way, const rejoin_way *again, u32 now, int go)
{
  enum { AT_LEAST_MS = 1000, AT_MOST_MS = 5000 };
  static u32 connecting;                               /* since when the iPhone that is still connecting is waited for; 0: none is */
  if (!go || carplay_link != LINK_PHONE) {
    connecting = 0;
    if (turn_phase) turn_to(IDLE, go ? "no iPhone" : "not wanted now");
    if (carplay_live > 0) carplay_live = LIVE_NO;
    return AGAIN;
  }
  int has = adapter_has_it();
  if (dipo.session != 4) {
    if (!connecting) { connecting = now | 1; LOG("[car] the iPhone is still connecting: it is asked after that"); }
    turn_to(CONNECTING, "the iPhone is still connecting"); carplay_live = LIVE_ASKED;
    if ((int)(now - connecting) < AT_MOST_MS) return AGAIN;
  } else if (turn_connected && !has) {
    u32 t = now - turn_connected;
    if ((int)t < AT_LEAST_MS || (t < AT_MOST_MS && !turn_word_came())) { turn_to(CONNECTING, "its first word is waited for"); carplay_live = LIVE_ASKED; return AGAIN; }
    LOG("[car] connected for %u ms; the iPhone's first word has come: %d", t, turn_word_came());
    if (turn_word_came()) adapter_waited();
  }
  connecting = turn_connected = 0;
  int due = again ? again->due() : DUE_NOT;
  if (due == DUE_NOW) {
    looked = 0;
    if ((carplay_live = again->go()) == LIVE_REJOIN) { turn_to(REJOINING, "the iPhone has the small size"); return AGAIN; }      /* else it cannot do that, and is asked as it is */
  } else if (due) { carplay_live = LIVE_NOT_BACK; return AGAIN; }      /* until it is unplugged: the next look is in time for that */
  LOG("[car] CarPlay is to be shown; size %d", carplay_size);
  shot.tries = 0; shot.changed = now - 1000; shot.returned = 0;
  video_failed = 0;                                    /* a failure of the last try does not end this one */
  if (way->anew) way->anew();
  carplay_live = LIVE_ASKED;
  if (!has && !ring_open()) return give_up(LIVE_NO_RING, "there is no ring");      /* has: the ring is read from before its first picture on */
  turn_to(WAITING, "CarPlay is to be shown");
  if (!has && turn_anew()) shot.changed = now;
  return ON;
}

/* From WAITING on: is it still to be shown, and is the iPhone still there?
 * Full view is left while the screen is lent, by the key for the home screen for one. The menu says "CarPlay" at the end all the same, and that still
 * has to be passed over. So only the picture ends here, and the rest when the loan is over and the page has had time to see that. In a tile (a 3.2) the
 * picture goes on anyway. waits: that is so now */
STEP int goes_on(const picture_way *way, int go, int once_more, int *waits)
{
  *waits = way->under && !go && carplay_lent && carplay_link == LINK_PHONE;
  if (*waits && carplay_live > 0) { LOG("[car] not in full view any more: the end of the loan is waited for"); carplay_live = LIVE_NO; }
  int away = turn_phase == LENT && carplay_link != LINK_PHONE && (go || way->under) && turn_loan_stays();
  if (way->under && go && !away && carplay_live == LIVE_NO) carplay_live = LIVE_ASKED;
  if (away && carplay_live > 0) carplay_live = LIVE_NO;
  if (!*waits && !away && (!go || carplay_link != LINK_PHONE)) { end_live(LIVE_NO, !wanted ? "stopped" : !carplay_where ? "not on the screen any more" : "the iPhone is gone"); return AGAIN; }
  if (once_more) { end_live(LIVE_ASKED, "the iPhone's picture is small, and it may connect once more now"); return AGAIN; }      /* it had to wait: a call, the camera */
  return ON;
}

/* The menu shows something else, or the loan is over */
STEP int follow_menu(const picture_way *way, u32 now, int go, int waits)
{
  if (turn_phase == OURS && dipo.status != turn_said) {      /* a call, the camera, a message. It has taken the screen back itself */
    LOG("[car] the menu now says %u, it said %u", dipo.status, turn_said);
    shot.tries = 0; shot.changed = now; shot.state = QUIET;
    if (turn_is_lent()) turn_lend(); else turn_to(WAITING, "the menu shows something else");
    if (way->under) { picture_off(way); carplay_live = LIVE_ASKED; }      /* the picture is away before the camera comes, and new filters are made for it afterwards */
  } else if (turn_phase == WAITING && turn_is_lent()) {      /* the camera once more, before the phone was asked: "CarPlay" at its end would end this app just the same */
    turn_lend();
    if (shot.state == LET_GO) shot.state = QUIET;
  }
  else if (turn_phase == LENT && looked == now) {
    turn_lent_look();
    if (turn_phase != LENT) { shot.tries = 0; shot.changed = now; }
    if (turn_phase != LENT && turn_was_alone()) {      /* it is asked as after any connection */
      if (!go) turn_loan_forget();
      turn_to(IDLE, "the iPhone was away meanwhile");
      return AGAIN;
    }
  }
  turn_loan_past(now);
  if (!waits || turn_phase != WAITING) return ON;
  if (turn_is_lent()) turn_lend();                     /* the phone is not asked before the page is in full view again */
  shot.changed = now;
  return AGAIN;
}

/* WAITING: may the phone be asked now? If the menu said "CarPlay" last and this page is there all the same for three seconds, that is out of date */
STEP int may_ask(u32 now)
{
  enum { QUIET_MS = 500, OUTDATED_MS = 3000 };
  u32 t = now - shot.changed;
  if (dipo.status == SAID_MEDIA || dipo.status == SAID_OTHER) return t > QUIET_MS;
  return dipo.status == SAID_CARPLAY && carplay_where == PLACE_FULL && t > OUTDATED_MS;
}
static __attribute__((noinline)) int ask(void)
{
  enum { TRIES = 3 };
  int back = shot.state == RETURNED, has = adapter_has_it();
  u32 no_after = shot.state == REFUSED || back ? shot.no_after : 0;
  if (!has) shot.state = QUIET;
  int took = shot.tries++ < TRIES ? turn_take(no_after, back) : TAKE_FAILED;
  if (took == TAKE_AGAIN) { shot.tries--; shot.changed = GetTickCount(); looked = shot.changed - 1000; return AGAIN; }      /* that was no try: the menu's new word is looked at first */
  adapter_asked(has);
  if (!took) {
    if (shot.tries < TRIES) {
      LOG("[car] try %u failed, retrying after brief pause", shot.tries);
      shot.changed = GetTickCount(); looked = shot.changed - 1000;
      return AGAIN;
    }
    LOGE("[car] given up after %u tries", shot.tries);
    return shot.tries > TRIES ? give_up(LIVE_NO_PICTURE, "no picture came") : give_up(LIVE_NO_ANSWER, "DiPO.exe does not answer");
  }
  if (turn_phase == OURS) await_first(ASKED, shot.asked_at = GetTickCount());      /* else the car took it at the same moment: it is lent */
  if (!has) { ring_need_key = 1; ring_lost = 0; }      /* has: its first picture may have been read already */
  return AGAIN;
}

/* No picture since the phone was asked, on a unit where it can answer no */
STEP int answered(const picture_way *way, const rejoin_way *again, u32 now)
{
  enum { RETURNS = 2 };                                /* so often in a row ANSWER_BACK is waited for */
  int is = again->answer(now - shot.since, carplay_w || way->opening());
  if (is == ANSWER_NO) {
    turn_to(WAITING, "the iPhone says no"); shot.tries = 0; shot.changed = now;
    shot.no_after = (now - shot.since) | 1; shot.state = REFUSED;
    return AGAIN;
  }
  if (is == ANSWER_BACK && shot.returned < RETURNS) {  /* a few times only: an iPhone that never sends more is given up by the tries */
    turn_to(WAITING, "the iPhone has given it back"); shot.returned++; shot.changed = now;
    shot.no_after = (now - shot.asked_at) | 1; shot.state = RETURNED;
    picture_off(way);
    return AGAIN;
  }
  return is == ANSWER_NEVER ? give_up(LIVE_NOT_BACK, "the iPhone does not answer") : ON;
}

enum { SILENT_MS = 3000, SOME = 20 };                  /* so many pictures have come, and none was decoded for so long (the first one: way->first_ms) */
/* It begins anew where a key picture is needed: the phone sends one only at the start. 0: all is well */
STEP const char *what_is_wrong(const picture_way *way, u32 now)
{
  enum { NOTHING_MS = 12000 };
  int none = shot.state != SEEN;
  if (ring_lost) return "a piece is missing";
  if (!none && !dipo.stream && dipo.owner == OWNER_PHONE) return "the stream has ended, though nobody else wants the screen";
  if (shot.state == ASKED && now - shot.since > NOTHING_MS) return "no picture came";
  if (way->under && carplay_w && way->wants_key() && now - shot.decoded_at > (shot.tries > 1 ? 3000u : 300u)) return "the decoder waits for a whole picture";
  return ring_count.pictures - shot.given > SOME && now - shot.decoded_at > (none ? way->first_ms : SILENT_MS) ? "pictures come, but none can be decoded" : 0;
}

static __attribute__((noinline)) void touches_here(void)      /* DiPO.exe is told where the picture is */
{
  const u32 a[4] = { (u32)carplay_x, (u32)carplay_y, (u32)carplay_w, (u32)carplay_h };
  touch_area(a);
  if (dipo.input && !dipo_word(dipo.input + 0x38)) dipo_poke_word(dipo.input + 0x38, 1);
}

/* OURS, and the car has the screen, though the menu has said nothing: the phone has given it away. An adapter takes it again by itself */
STEP int gave_back(u32 now)
{
  enum { BACK_MS = 1500 };
  int seen = shot.state == SEEN && now - shot.since > BACK_MS;
  if (looked == now && adapter_lets_go(now, seen)) {
    turn_to(WAITING, "it has let go of the screen");
    shot.state = LET_GO; shot.tries = 0; ring_need_key = 1; ring_lost = 0;
    return AGAIN;
  }
  return seen ? give_up(LIVE_NO, "the phone has given the screen back") : ON;
}

/* OURS: do the pictures come, and are they seen? */
STEP void watch(const picture_way *way, const rejoin_way *again, u32 now, int covered)
{
  enum { OPENING_MOST_MS = 30000, LONG_MS = 20000 };      /* one that is opening is waited for */
  static u32 reported;
  if (looked != now && ring_count.pictures == shot.came && video_pictures == shot.decoded && !ring_lost && !video_failed) return;      /* nothing new, and all times below are long */
  shot.came = ring_count.pictures;
  if (covered) { await_first(ASKED, now); return; }
  int opens = way->under && way->opening() && now - shot.asked_at < OPENING_MOST_MS;
  speed(way, now);
  if (video_pictures != shot.decoded) {
    if (shot.state != SEEN && carplay_w) touches_here();      /* before anybody is told of the picture: a tap right after that would be lost until the next look */
    shot.returned = 0; shot.decoded = video_pictures; shot.decoded_at = now; shot.given = ring_count.pictures; carplay_live = LIVE_YES;
    if (now - shot.since > LONG_MS) shot.tries = 0;
    shot.state = SEEN;
  }
  if (opens) await_first(OPENING, now); else if (shot.state == OPENING) shot.state = ASKED;      /* its times go on from the last look at the opening */
  if (carplay_w && looked == now) touches_here();
  if (now - reported > (now - shot.since < LONG_MS ? 1000u : 10000u)) {
    reported = now;
    LOGD("[ring] %u pictures, %u kB, the largest %u; decoded %u, drawn %u; used %u, %u kept from the unit's player; %u MB free", ring_count.pictures, ring_count.bytes >> 10, ring_count.most, video_pictures, way->shown(), ring_used(), ring_count.hidden, unit_free_memory());
  }
  if (video_failed) { give_up(LIVE_NO_DECODER, "there is no decoder"); return; }
  if (again && looked == now && shot.state != SEEN && answered(way, again, now) == AGAIN) return;
  if (dipo.owner == OWNER_CAR && gave_back(now) == AGAIN) return;
  const char *why = what_is_wrong(way, now);
  if (!why) return;
  LOGE("[car] once more: %s; the last picture came %u ms ago, %u MB free", why, now - ring_came, unit_free_memory());
  if (!video_pictures && ring_count.pictures - shot.given > SOME && now - shot.decoded_at > SILENT_MS) video_sorted = 1;      /* only if decoder has never produced a frame yet */
  if (way->under) way->stop();                         /* what still waits for the decoder is of the old stream */
  turn_give_back(); shot.state = QUIET; shot.changed = now; carplay_w = 0; carplay_live = LIVE_ASKED;
  ring_need_key = 1; ring_lost = 0;                    /* an adapter's next stream may begin before it is asked for */
}

/* All that is done while DiPO.exe is there, every 4 ms, on a 3.2 every 5, and as soon as a picture has come. 1: the app ends; 0: DiPO.exe has ended.
 * What a step decides follows from the last look, from the page (go) and from the state it left. So once a round has come through with all of these as they are (`settled`), the steps are passed over until
 * there is something new: in most rounds only the ring is read. While there is nothing to show, it wakes 50 times a second and not 250.
 * It is in the program twice, from this one source: worker() gives each its `way` as a constant, so the compiler leaves out of the one for a 3.2 all
 * that asks for way->under, and calls the decoder directly: a round costs a 3.2 no more than without a 3.0. */
STEP int run(const picture_way *way, u32 start)
{
  enum { PROGRAMS_MS = 2000, NOT_SETTLED = -1, IDLE_MS = 20 };
  const int SOON_MS = way->under ? 4 : 5;              /* a 3.2 is woken by each picture, so this is for the menu alone */
  const rejoin_way *again = way->under ? dipo_at->kind->again : 0;
  static int opened;
  u32 listed = 0;
  int settled = NOT_SETTLED, rest = SOON_MS;
  looked = start; shot.state = QUIET;
  for (;; ring_rest((u32)rest)) {
    u32 now = GetTickCount();
    if (marks_trying) marks_settle(now, carplay_ending);
    if (again && turn_phase == REJOINING) {            /* nothing else goes on meanwhile. Also while the app ends: without its next session the iPhone would be left with none */
      int is = again->step();
      if (is == LIVE_REJOIN) continue;
      turn_to(IDLE, "that is over"); carplay_live = is; looked = 0;
    }
    if (carplay_ending) return 1;
    if (now - listed > PROGRAMS_MS) { listed = now; dipo_programs(); }
    int go = carplay_where && wanted && (carplay_where == PLACE_FULL || !way->under), once_more = 0, waits;
    if (way->under) trace_watch(now, 0);
    if (turn_phase && way->under) { way->round(0); place_under(); }
    int wakes = adapter_wakes;
    if (!look_there(way, again, now, wakes, &once_more)) return 0;
    map_beat(now, (int)dipo.session);
    if (pinch_wakes) pinch_beat(now, (int)dipo.session);
    if (wakes > 1 && looked != now) adapter_beat(now, 0, carplay_where && wants);      /* else it was done with the look */
    if (!opened && carplay_link == LINK_PHONE) { opened = 1; ring_open(); }
    int same = settled == go && looked != now && !once_more;
    rest = !turn_phase && same && map_idle() && wakes < 2 ? IDLE_MS : SOON_MS;
    if (!turn_phase && same) continue;
    if (turn_phase != OURS || !same) {
      settled = NOT_SETTLED;
      if (turn_phase < WAITING) {
        if (looked == now && go && carplay_link == LINK_PHONE && turn_is_lent() && dipo.status <= SAID_CALL) { turn_lend_alone(); carplay_live = LIVE_ASKED; }      /* the camera was there before the iPhone */
        else if (begin(way, again, now, go) == AGAIN) { if (!turn_phase && looked) settled = go; continue; }
      }
      if (goes_on(way, go, once_more, &waits) == AGAIN) continue;
      if (follow_menu(way, now, go, waits) == AGAIN) continue;
      settled = go;
    }
    int covered = way->under && way->covered();        /* the camera, though the menu may say nothing of it: nothing is asked of the phone or the menu meanwhile */
    if (covered) shot.changed = now;
    if (turn_phase == WAITING) {
      int at_once = (shot.state == REFUSED || shot.state == RETURNED) && !covered;   /* the iPhone has said no, and a yes may be right behind it: see phone_took_it() in car30.c */
      if (shot.state == LET_GO && !adapter_comes()) { give_up(LIVE_NO, "the phone has given the screen back"); settled = NOT_SETTLED; continue; }
      if (at_once || adapter_has_it() || (shot.state != LET_GO && may_ask(now))) { ask(); settled = NOT_SETTLED; continue; }
    }
    if (dipo.status == SAID_CAMERA || dipo.status == SAID_CALL) shot.changed = now;      /* half a second after it ends */
    if (turn_phase == OURS && shot.state == ASKED) turn_hold(now - shot.since);
    ring_read(way, now);
    if (turn_phase == OURS) watch(way, again, now, covered);
    if (turn_phase != OURS) settled = NOT_SETTLED;
  }
}
static __attribute__((noinline)) int run_32(u32 now) { return run(&video_way, now); }
static __attribute__((noinline)) int run_30(u32 now) { return run(&plane_way, now); }

/* ---- the thread that does all this ---- */
/* 1: DiPO.exe has been found, and is one that is known */
static int find(u32 now)
{
  enum { EVERY_MS = 2000 };
  static u32 searched, id;
  static int may;                                      /* the page may come after us */
  int retry = may != may_under;
  if (!retry && searched && now - searched < EVERY_MS) return 0;
  may = may_under;
  searched = now | 1;
  if ((carplay_link < 0 && carplay_link != LINK_RIVAL && !retry) || !(id = dipo_programs())) return 0;
  if (dipo_rival || !dipo_alone()) { if (carplay_link != LINK_RIVAL) LOG("[car] another app shows CarPlay in this way already: nothing is changed"); carplay_link = LINK_RIVAL; return 0; }
  int link = dipo_open(id, may);
  if (link > 0) {
    const picture_way *way = its_way();
    size_rate(dipo_at->fps);
    if (way->found) way->found();
    if (way->fps) size_rate(way->fps());
  }
  carplay_link = link;
  if (link > 0 && dipo_at->kind->again) { menu_no_word(); dipo_at->kind->again->found(); }      /* our word 0 would be the camera, which can come before we have said anything */
  return link > 0;
}

static __attribute__((noinline)) void put_back(void)   /* the app ends: the unit gets its own size. noinline: it is rare */
{
  int size = carplay_size;
  if ((!size && !dipo_at->kind->told_late) || !carplay_look()) return;
  if (dipo_at->kind->again) dipo_at->kind->again->closing();
  size_put_back(size);
}

static DWORD worker(void *unused)
{
  int ready = 0;
  (void)unused;
  touch_stack(8);
  for (;; Sleep(100)) {
    u32 now = GetTickCount();
    if (marks_trying) marks_settle(now, carplay_ending);
    if (carplay_ending) break;
    if (its_way()->under) its_way()->round(1);         /* DiPO.exe has ended, and the display may not be as it was yet */
    if (find(now) && (ready = its_way()->under ? run_30(now) : run_32(now))) break;
  }
  if (ready && carplay_look()) adapter_gone(1);
  /* the unit's own CarPlay page comes next, perhaps: it needs the unit's size */
  if (ready) put_back();
  if (its_way()->under) trace_watch(GetTickCount(), 1);
  map_trying(0); map_asking(0);                        /* an orderly end: the unit did not go down */
  if (turn_phase >= WAITING) end_live(LIVE_NO, "the app ends");
  if (ready) pinch_end();
  carplay_ending = 2;                                  /* not before: carplay_end() then waits for the decoder, which end_live() stops */
  return 0;
}

/* ---- what the page calls: carplay_core.h ---- */
void carplay_start(void)
{
  lock_init(&placing); pieces_init();
  looks_remembered(); marks_map(); pinch_remembered(); size_remembered();
  if (marks_size_may()) size_wish = 1;
  page_remembered(); adapter_remembered();
  thread_start("carplay", worker, 0, 128 * 1024, 249);
  touch_start();
}
void carplay_resize(void) { size_wish = 1; }
void carplay_rate(void) { size_rate(its_way()->fps()); if (!carplay_ending && (carplay_size == 1 || carplay_size == 2)) size_wish = 1; }      /* only if the large size is wanted at all */
void carplay_show(int on) { if (on && carplay_live < 0) carplay_live = LIVE_NO; wanted = wants = on; }
void carplay_on(int place) { carplay_where = place; place_under(); }
void carplay_under(void) { may_under = 1; }
void carplay_press(void) { touch_press(); }
void carplay_end(void)
{
  display_show(0);                                     /* the driver display is the car's again */
  carplay_ending = 1;
  place_under();                                       /* the picture goes at once */
  for (int i = 0; i < its_way()->end_rounds && (carplay_ending != 2 || display_state > 0); i = carplay_rejoining ? 0 : i + 1) Sleep(20);      /* without the last step of that the iPhone would have no session */
  screen_end();
  its_way()->closed(); map_closed();                   /* not before the car's decoder is free again, and its display as it was */
}
