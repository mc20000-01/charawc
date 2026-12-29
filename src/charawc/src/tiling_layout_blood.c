/*
 * C ABI shim: exposes the exact src/tiling_layout.c API, backed by the
 * Blood staticlib built from blood/src/layout.blood.
 *
 * The Blood side uses bounds-checked (ptr, len) slices and checked arithmetic;
 * this file only unpacks C's raw pointers into slices and checks for traps.
 */
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tiling.h"
#include "chara_blood.h"

_Static_assert(sizeof(struct swc_rectangle) == sizeof(chara_blood_Rect), "Rect ABI");
_Static_assert(offsetof(struct swc_rectangle, x) == offsetof(chara_blood_Rect, x), "Rect.x");
_Static_assert(offsetof(struct swc_rectangle, y) == offsetof(chara_blood_Rect, y), "Rect.y");
_Static_assert(offsetof(struct swc_rectangle, width) == offsetof(chara_blood_Rect, width), "Rect.width");
_Static_assert(offsetof(struct swc_rectangle, height) == offsetof(chara_blood_Rect, height), "Rect.height");
_Static_assert(sizeof(struct tile_item) == sizeof(chara_blood_TileItem), "TileItem ABI");
_Static_assert(sizeof(struct tile_ws) == sizeof(chara_blood_TileWs), "TileWs ABI");
_Static_assert(offsetof(struct tile_ws, scroll_return) == offsetof(chara_blood_TileWs, scroll_return), "TileWs.scroll_return");

#define RECT(r) (&(chara_blood_Rect){ .x = (r).x, .y = (r).y, \
                                     .width = (r).width, .height = (r).height })
#define ITEMS(p, n) ((chara_blood_TileItem *)(p)), (size_t)(n)
#define CITEMS(p, n) ((const chara_blood_TileItem *)(p)), (size_t)(n)
#define WS(p) ((chara_blood_TileWs *)(p)), (size_t)1
#define CWS(p) ((const chara_blood_TileWs *)(p)), (size_t)1
#define CAP(n) ((n) > TILE_MAX_WINDOWS ? (unsigned)TILE_MAX_WINDOWS : (n))

static void
check_trap(const char *fn)
{
  int32_t code = blood_last_trap_code();

  if (code != 0) {
    fprintf(stderr, "chara_blood: trap %d in %s: %s\n",
            code, fn, blood_last_trap_msg());
    abort();
  }
}

const char *
tile_layout_name(enum tile_layout layout)
{
  return blood_tile_layout_name((int32_t)layout);
}

bool
tile_layout_parse(const char *name, enum tile_layout *out)
{
  if (!name || !out)
    return false;
  int32_t v = -1;
  bool ok = blood_tile_layout_parse(name, &v, 1);
  check_trap("tile_layout_parse");
  if (ok)
    *out = (enum tile_layout)v;
  return ok;
}

const char *
tile_side_name(enum tile_side side)
{
  return blood_tile_side_name((int32_t)side);
}

bool
tile_side_parse(const char *name, enum tile_side *out)
{
  if (!name || !out)
    return false;
  int32_t v = -1;
  bool ok = blood_tile_side_parse(name, &v, 1);
  check_trap("tile_side_parse");
  if (ok)
    *out = (enum tile_side)v;
  return ok;
}

const char *
tile_dir_name(enum tile_dir dir)
{
  return blood_tile_dir_name((int32_t)dir);
}

void
tile_ws_init(struct tile_ws *ws)
{
  blood_tile_ws_init(WS(ws));
  check_trap("tile_ws_init");
}

void
tile_ws_scroll_return(struct tile_ws *ws, enum tile_layout layout)
{
  if (!ws)
    return;
  blood_tile_ws_scroll_return(WS(ws), (int32_t)layout);
  check_trap("tile_ws_scroll_return");
}

void
tile_item_init(struct tile_item *item)
{
  blood_tile_item_init(ITEMS(item, 1));
  check_trap("tile_item_init");
}

uint32_t
tile_edges(struct swc_rectangle cell, struct swc_rectangle area)
{
  uint32_t r = blood_tile_edges(RECT(cell), RECT(area));
  check_trap("tile_edges");
  return r;
}

void
tile_arrange(const struct tile_ws *ws, struct tile_item *items, unsigned n,
             struct swc_rectangle area, int32_t inner, int32_t outer)
{
  if (!n)
    return;
  n = CAP(n);
  blood_tile_arrange(CWS(ws), ITEMS(items, n), n, RECT(area), inner, outer);
  check_trap("tile_arrange");
}

int
tile_neighbour(const struct tile_item *items, unsigned n, unsigned from,
               enum tile_dir dir)
{
  int r = blood_tile_neighbour(CITEMS(items, n), n, from, (int32_t)dir);
  check_trap("tile_neighbour");
  return r;
}

int
tile_at(const struct tile_item *items, unsigned n, int32_t x, int32_t y)
{
  int r = blood_tile_at(CITEMS(items, n), n, x, y);
  check_trap("tile_at");
  return r;
}

bool
tile_resize(struct tile_ws *ws, struct tile_item *items, unsigned n, unsigned i,
            enum tile_dir dir, int32_t delta, struct swc_rectangle area,
            int32_t inner, int32_t outer)
{
  bool ok;
  if (!n)
    return false;
  n = CAP(n);
  ok = blood_tile_resize(WS(ws), ITEMS(items, n), n, i, (int32_t)dir,
                         delta, RECT(area), inner, outer);
  check_trap("tile_resize");
  return ok;
}

void
tile_equalize(struct tile_ws *ws, struct tile_item *items, unsigned n)
{
  if (!n)
    return;
  n = CAP(n);
  blood_tile_equalize(WS(ws), ITEMS(items, n), n);
  check_trap("tile_equalize");
}

void
tile_scroll(struct tile_ws *ws, struct tile_item *items, unsigned n,
            struct swc_rectangle area, int32_t inner, int32_t outer,
            int32_t delta)
{
  if (!ws)
    return;
  n = CAP(n);
  blood_tile_scroll(WS(ws), CITEMS(items, n), n, RECT(area), inner, outer, delta);
  check_trap("tile_scroll");
}

void
tile_scroll_reveal(struct tile_ws *ws, struct tile_item *items, unsigned n,
                   struct swc_rectangle area, int32_t inner, int32_t outer,
                   unsigned i)
{
  if (!ws)
    return;
  n = CAP(n);
  blood_tile_scroll_reveal(WS(ws), CITEMS(items, n), n, RECT(area), inner, outer, i);
  check_trap("tile_scroll_reveal");
}

bool
tile_scroll_snap(struct tile_ws *ws, struct tile_item *items, unsigned n,
                 struct swc_rectangle area, int32_t inner, int32_t outer)
{
  bool ok;
  if (!ws)
    return false;
  n = CAP(n);
  ok = blood_tile_scroll_snap(WS(ws), CITEMS(items, n), n, RECT(area), inner, outer);
  check_trap("tile_scroll_snap");
  return ok;
}
