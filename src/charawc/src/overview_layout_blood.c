/*
 * C ABI shim: exposes the exact src/overview_layout.c API, backed by
 * blood/src/overview.blood via the Blood staticlib.
 */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "overview.h"
#include "chara_blood.h"

_Static_assert(sizeof(struct ov_item) == sizeof(chara_blood_OvItem), "OvItem ABI");
_Static_assert(offsetof(struct ov_item, rect) == offsetof(chara_blood_OvItem, rect), "OvItem.rect");

#define RECT(r) (&(chara_blood_Rect){ .x = (r).x, .y = (r).y, \
                                     .width = (r).width, .height = (r).height })

double
ov_arrange(struct ov_item *items, unsigned n, struct swc_rectangle area,
           int32_t inner, int32_t outer, uint32_t footer)
{
  if (!n)
    return 1;
  if (!items)
    return 0;
  double res = blood_ov_arrange((chara_blood_OvItem *)items, (size_t)n,
                                n, RECT(area), inner, outer, footer);
  int32_t code = blood_last_trap_code();
  if (code != 0) {
    fprintf(stderr, "chara_blood: trap %d in ov_arrange: %s\n",
            code, blood_last_trap_msg());
    abort();
  }
  return res;
}
