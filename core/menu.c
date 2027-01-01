/* menu.c - the call that the menu makes. The menu's programs call each other through shared memory: a number of the function and its
 * arguments go into the callee's queue, and two events are set: one for a callee that is in a call already, one that wakes it. After the
 * answer it waits, without a limit, for the first event once more, and does nothing else until then: no iPhone, no touches, no menu.
 * Shared memory of theirs has its size in front, 4 bytes. */
#include "dipo.h"
#include "menu.h"
#include "unit.h"

typedef struct { u32 bytes, room, put, got, state, data[4]; } queue;
enum { QUEUE_ROOM = 0x10400, FREE = 0, CALLED = 1, DONE = 4 };      /* 2: it runs, 3: its answer did not fit */
static volatile queue *calls;
static HANDLE calls_lock, calls_event, calls_wake;

static int find_calls(void)
{
  static wchar_t w[80];
  const u8 *list = unit_shared(L"UI_FUNCDB_SHAREDINFO_MEMORY");
  if (!list) return 0;
  list += 4;
  int n = *(const int *)(list + 0x80), i, mine = -1;
  for (i = 0; i < n && i < 40; i++) {
    u32 id = *(const u32 *)(list + 0x2888 + 4 * i);
    if (id == dipo_number()) mine = i;
  }
  if (mine >= 0) {
    const wchar_t *wake = (const wchar_t *)(list + 0x1488 + 128 * mine);
    LOG("[car] called as %d: %S, woken by %S", mine, (const wchar_t *)(list + 0x88 + 128 * mine), wake);
    calls_wake = CreateEventW(0, 0, 0, wake);
  }
  UnmapViewOfFile(list - 4);
  if (mine < 0) { LOGE("[car] DiPO.exe is not among the %d programs that can be called", n); return 0; }
  wsprintfW(w, L"UI_FUNCDB_QUEUE_FUNCTION_%02d", mine);
  volatile queue *q = unit_shared(w);
  if (!q) return 0;
  if (q->room != QUEUE_ROOM) { LOGE("[car] its queue has another form: %x %x", q->bytes, q->room); return 0; }
  wsprintfW(w, L"UI_FUNCDB_QUEUE_SYNC_FUNCTION_%02d", mine);
  calls_lock = CreateMutexW(0, 0, w);
  wsprintfW(w, L"UI_FUNCDB_SERVER_FUNCWAIT_%02d", mine);
  calls_event = CreateEventW(0, 0, 0, w);
  if (!calls_lock || !calls_event || !calls_wake) return 0;
  calls = q;
  return 1;
}


static u32 our_word;                                   /* what menu_say() said last */
enum { NO_WORD = 99 };
static int words_stay;                                 /* 1: a word can still be read in the queue once it is answered. Seen at our own */
int menu_was_last(void) { return words_stay && calls && !calls->data[0] && calls->data[1] != our_word; }
/* 1: the menu has just said something that DiPO.exe has not come to yet: the word in the queue is neither ours nor the one that is noted. Only once
 * for each: a word that is still there at the next question has been taken in, or passed over. */
int menu_unheard(u32 noted)
{
  static u32 passed = 99;
  if (!calls || calls->data[0]) return 0;
  u32 last = calls->data[1];
  if (last == noted || last == our_word || last == passed) { passed = 99; return 0; }
  passed = last;
  LOG("[car] the menu has just said %u, which is not noted yet", last);
  return 1;
}

/* words: the function's number, and what it is given. The menu fills the queue without its lock, so one that has just changed is left alone. */
/* before: what has to be done right before the words go into the queue, so that DiPO.exe cannot come to the menu's word in between. If it gives anything but SAY_DONE, nothing is called */
int menu_call(const u32 *words, int n, int (*before)(void), const char *what)
{
  if (!calls && !find_calls()) return SAY_FAILED;
  for (int i = 0; i < 100; i++) {
    u32 put = calls->put, state = calls->state;
    Sleep(5);
    if (state != FREE || calls->state != FREE || calls->put != put || !unit_locked(calls_lock, 200)) continue;
    int ours = calls->state == FREE && calls->put == put, may = ours && before ? before() : SAY_DONE;
    if (ours && may == SAY_DONE && words[0] && (calls->state != FREE || calls->put != put)) may = SAY_NOT;      /* the menu has filled it just now: a key can wait. Not our own word, as what take_notes() has noted belongs to it */
    if (ours && may == SAY_DONE) {
      calls->got = 0; for (int k = 0; k < n; k++) calls->data[k] = words[k];
      if (!words[0]) our_word = words[1];
      calls->put = 4 * (u32)n;
      __sync_synchronize();
      calls->state = CALLED;
      SetEvent(calls_event); SetEvent(calls_wake);
    }
    ReleaseMutex(calls_lock);
    if (may != SAY_DONE) return may;
    if (!ours) continue;
    u32 t = GetTickCount();
    while (calls->state < 3 && GetTickCount() - t < 2000) Sleep(1);
    state = calls->state;
    if (state == DONE && !words[0] && words[1] && calls->data[1] == words[1]) words_stay = 1;
    WaitForSingleObject(calls_lock, 1000);             /* it has the lock until it has cleared the event for the wait after its answer */
    calls->state = FREE;
    ReleaseMutex(calls_lock);
    SetEvent(calls_event);
    if (state == DONE) LOG("[car] %s (%u), done after %u ms", what, words[1], GetTickCount() - t);
    else LOGE("[car] %s (%u), but no answer: %u", what, words[1], state);
    return state == DONE ? SAY_DONE : state == FREE ? SAY_NOT : SAY_FAILED;
  }
  LOGE("[car] its queue does not get free: %u", calls->state);
  return SAY_FAILED;
}
int menu_say(u32 what, int (*before)(void)) { const u32 words[] = { 0, what }; return menu_call(words, 2, before, "said what is on the screen"); }      /* function 0 */
int menu_word(void) { return words_stay && calls && !calls->data[0] ? (int)calls->data[1] : -1; }
int menu_ours_is_last(u32 what) { return calls->data[1] == what; }
void menu_no_word(void) { our_word = NO_WORD; }
void menu_gone(void) { calls = 0; }                    /* its handles stay open: the other thread may be using them */

/* The menu's call goes through memory that is open here too: only after a call is there anything to read in DiPO.exe */
int menu_spoke(u32 now)
{
  enum { NOTED_WITHIN_MS = 100 };
  static u32 last_call, called;
  if (calls && calls->data[1] != last_call) { last_call = calls->data[1]; called = now | 1; }
  if (!called) return 0;
  if ((int)(now - called) > NOTED_WITHIN_MS) called = 0;
  return 1;
}
