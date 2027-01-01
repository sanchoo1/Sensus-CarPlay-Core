/* size.c - the larger picture. The first iPhone after the unit's start is told the size in the settings, which is then noted down for all that follow. From
 * then on the settings only scale touches, so they have to be what the connected iPhone has. */
#include "car.h"
#include "size.h"

volatile int size_wish;
volatile int carplay_scale_idx;
volatile int carplay_fps = 30;
int size_between;
static u32 unit_max_fps = 60;
static const u32 unit_size[6] = { UNIT_W, UNIT_H, 134, 86, 8, 60 };
/* Native 748x856 pixels (1:1 zero-copy decoder buffers), scaling reported physical mm proportionally (748:856 = 134:153).
 * Larger reported mm -> iOS renders UI smaller & denser (~0.153 mm/pt) with zero extra GPU/decoder cost or touch offset. */
static const u32 SCALES[SCALE_COUNT][2] = {
  { 134, 153 },                                        /* 0: 100% (stock 8.0") */
  { 154, 176 },                                        /* 1:  87% (compact) */
  { 168, 192 },                                        /* 2:  80% (balanced) */
  { 181, 207 },                                        /* 3:  74% (dense) */
  { 201, 230 },                                        /* 4:  67% (ultra-dense) */
};
static const wchar_t *const SCALE_MARK[SCALE_COUNT] = { 0, L"scale-1", L"scale-2", L"scale-3", L"scale-4" };
static u32 our_size[6] = { FULL_W, FULL_H, 134, 153, 8, 30 };      /* 748 pixels are 134 mm at 100%. The last one is target fps */
void size_rate(u32 fps) { unit_max_fps = fps ? fps : 60; }
static void scale_apply(int idx)
{
  if (idx < 0 || idx >= SCALE_COUNT) idx = 0;
  our_size[2] = SCALES[idx][0];
  our_size[3] = SCALES[idx][1];
  u32 want_fps = (u32)(carplay_fps == 60 ? 60 : 30);
  our_size[5] = want_fps > unit_max_fps ? unit_max_fps : want_fps;
}
void size_remembered(void)
{
  int idx = 0;
  for (int i = 1; i < SCALE_COUNT; i++) if (has_mark(SCALE_MARK[i])) idx = i;
  carplay_scale_idx = idx;
  carplay_fps = has_mark(L"fps-60") ? 60 : 30;
  scale_apply(idx);
  LOG("[car] remembered settings: scale preset %d (%ux%u mm), %d fps", idx, our_size[2], our_size[3], carplay_fps);
}
void carplay_scale(int idx)
{
  if (idx < 0 || idx >= SCALE_COUNT) idx = 0;
  carplay_scale_idx = idx;
  for (int i = 1; i < SCALE_COUNT; i++) keep_mark(SCALE_MARK[i], i == idx);
  LOG("[car] display scale preset -> %d (%ux%u mm); replug iPhone to apply", idx, SCALES[idx][0], SCALES[idx][1]);
  size_wish = 1;
}
void carplay_set_fps(int fps)
{
  int want = fps == 60 ? 60 : 30;
  carplay_fps = want;
  keep_mark(L"fps-60", want == 60);
  LOG("[car] frame rate -> %d fps; replug iPhone to apply", want);
  size_wish = 1;
}
int size_known(const u32 *v, int n)
{
  if (!memcmp(v, our_size, 4u * (u32)(n < 5 ? n : 5)) && (n < 6 || v[5] == our_size[5])) return 1;
  if (!memcmp(v, unit_size, 4u * (u32)n)) return 0;
  if (n >= 4 && v[0] == FULL_W && v[1] == FULL_H && (n < 5 || v[4] == our_size[4]) &&
      (n < 6 || v[5] == 30 || v[5] == 60)) {
    for (int k = 0; k < SCALE_COUNT; k++)
      if (v[2] == SCALES[k][0] && v[3] == SCALES[k][1]) return 0;      /* another scale/fps preset of ours: allow live switching on replug */
  }
  return -1;
}
int size_settings(int ours)
{
  const u32 *to = ours ? our_size : unit_size;
  LOG("[car] picture size in the settings: %ux%u (%ux%u mm, %u fps)", to[0], to[1], to[2], to[3], to[5]);
  log_sync();
  return dipo_poke(dipo.settings, to, sizeof our_size);
}

/* is.told looked for anew, and what is there is a size that we know. So before each write: a place that is only remembered may be somebody else's by now */
static int told_sure(void)
{
  u32 t[4];
  if (dipo_at->kind->told_forget) dipo_at->kind->told_forget(0);
  dipo.told = dipo_at->kind->told(dipo_word(dipo_at->client));
  return dipo.told && dipo_peek(dipo.told + 0x18, t, sizeof t) && size_known(t, 4) >= 0;
}
static int tell(int ours)                          /* 0: it cannot be written; -1: nothing was, as it is not to be found */
{
  static int said_so;
  if (!told_sure()) { if (!said_so++) LOG("[car] what the next iPhone is told is not where it was: nothing is written"); return -1; }
  const u32 *to = ours ? our_size : unit_size;
  LOG("[car] the next iPhone is told %ux%u (%ux%u mm, %u fps)", to[0], to[1], to[2], to[3], to[5]);
  log_sync();
  return dipo_poke(dipo.told + 0x18, to, 16) && dipo_poke_word(dipo.told + 0x10, to[5]);
}

static int told_ours(void) { u32 t[4]; return dipo.told && dipo_peek(dipo.told + 0x18, t, sizeof t) && size_known(t, 4) == 1; }

int size_keep(void)
{
  scale_apply(carplay_scale_idx);                      /* updated on worker thread only so our_size is never torn */
  u32 v[6], t[4];
  int wish = size_wish, alone = dipo.session <= 1 || !dipo.told || size_between;      /* no iPhone, or none has been told a size yet, though the first may be connecting */
  if (!dipo.settings || !dipo_peek(dipo.settings, v, sizeof v)) return 0;
  if (dipo_at->kind->told_late && dipo.told && dipo_peek(dipo.told + 0x18, t, sizeof t) && size_known(t, 4) < 0) {      /* nothing has been written there yet: it may be anything */
    static u32 unknown;
    if (unknown != dipo.told) { unknown = dipo.told; LOGE("[car] what iPhones are told is not a size we know, left alone: %x: %x %x %x %x", dipo.told, t[0], t[1], t[2], t[3]); }
    size_wish = 0;                                      /* no iPhone would get the size that is wished for */
    return size_known(v, 6) > 0 ? 3 : 0;
  }
  int has = size_known(v, 6), next = dipo.told && dipo_peek(dipo.told + 0x18, t, sizeof t) ? size_known(t, 4) : has;      /* this iPhone, the next one */
  if (next < 0 && dipo_at->kind->told_forget && dipo_at->kind->told_forget(0) && told_sure() && dipo_peek(dipo.told + 0x18, t, sizeof t)) next = size_known(t, 4);      /* the library has another list */
  if (has < 0 || next < 0) {
    if (!wish) return 0;
    LOGE("[car] not the size that was expected, left alone: %ux%u, %ux%u mm, %x, %u a second; next %d", v[0], v[1], v[2], v[3], v[4], v[5], next);
    return -1;
  }
  if (wish) {
    int done = dipo.told && (next != (wish > 0) || (wish > 0 && dipo_word(dipo.told + 0x10) != our_size[5])) ? tell(wish > 0) : 1;
    if (!done) return -1;
    if (done < 0) return carplay_size;                 /* at the next look */
    if (dipo.told || dipo.session <= 1) size_wish = 0;      /* or the first iPhone is just connecting: once more when it is noted down */
    next = wish > 0;
  }
  int to = alone ? next : carplay_w != FULL_W ? has : carplay_h == FULL_H ? 1 : carplay_h == (int)unit_size[1] ? 0 : has;
  if ((to != has || (to && v[5] != our_size[5])) && !size_settings(to)) return -1;
  return to ? next ? 2 : 3 : next ? 1 : 0;
}

void size_put_back(int size)
{
  if (dipo_at->kind->told_late ? told_ours() : dipo.told != 0) tell(0);      /* the next one is told so even if none is there now */
  if (size && dipo.settings) size_settings(0);
  log_sync();
}
