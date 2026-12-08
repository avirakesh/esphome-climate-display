# Crash-loop when drawing a radial gradient

## Symptom

With the current-temperature pip switched to a radial-gradient fill, the
device crash-loops as soon as LVGL renders it:

```
[E][lvgl:000]: [Error] lv_draw_sw_grad_radial_setup: Asserted at expression: r_end != 0
E (11000) task_wdt: Task watchdog got triggered. ... - loopTask (CPU 1)
```

The loop repeats every boot (assert in the render pass → abort → reboot), and
the JTAG screenshot tool reports `no 'screenshot ready' line seen` because the
device reboots before the `screenshot_after` timer fires.

## Root cause

`lv_grad_radial_init(dsc, center_x, center_y, to_x, to_y, extend)` does **not**
take the end circle's center and radius. It takes the end circle's center
(`center_x`, `center_y`) and a **point on the end circle** (`to_x`, `to_y`),
and the end radius is the distance between them:

```c
int16_t r_end = lv_sqrt32(lv_sqr(end_extent.x - end.x) + lv_sqr(end_extent.y - end.y));
LV_ASSERT(r_end != 0);   // lv_draw_sw_grad.c
```

Passing the center twice (`lv_grad_center(), ..., lv_grad_center()`) gives a
zero end radius and trips the assert.

Separate gotcha in the same area: the software renderer only draws
radial/linear/conical gradients when `LV_USE_DRAW_SW_COMPLEX_GRADIENTS` is 1
(off by default, `LV_USE_GRADIENT` alone is not enough); without it LVGL
**silently falls back to a plain horizontal gradient**.

## Fix

- Point the extent off-center so the radius is real: the pip *at the time*
  used `lv_grad_radial_init(&grad, LV_GRAD_CENTER, LV_GRAD_CENTER, lv_pct(100),
  LV_GRAD_CENTER, LV_GRAD_EXTEND_PAD)` — end circle centered in the object
  with radius `lv_pct(100) − lv_pct(50)` = 50% of the object width (the pip's
  edge). The focal circle then gets its small opaque core via
  `lv_grad_radial_set_focal()` (radius is a scalar there, not a percentage).
  (The pip is since a solid translucent fill — the recipe stands as
  knowledge for any future radial-gradient use.)
- The widget's `to_code` added the define at the time:
  `add_define("LV_USE_DRAW_SW_COMPLEX_GRADIENTS")` (same helper ESPHome's own
  `lvgl: gradients:` config uses, so no redefinition conflict). It was since
  dropped together with the gradient pip; re-add it the moment the component
  draws a radial/linear/conical gradient again.

## Prevention

- When a JTAG capture reports `no 'screenshot ready' line seen`, read the
  serial console for a crash loop before re-running the tool — LVGL asserts
  surface as `[E][lvgl:...]` lines followed by a task watchdog abort.
- On ESPHome/LVGL upgrades: re-check that
  `LV_USE_DRAW_SW_COMPLEX_GRADIENTS` is still the correct gate for radial
  gradients and that `lv_grad_radial_init`'s argument shape (center + point on
  circle, not center + radius) hasn't changed.
