# The whole UI reads a few degrees rotated on the glass

## Symptom

On the physical panel, the rendered UI (dial gap, center stack, mode/fan
cards) looks a couple of degrees tilted against the housing — text reads
slightly off-level, the bottom gap sits a hair off the knob. Nothing is
off-center or clipped, and nothing is logged. A JTAG framebuffer screenshot
(`tools/screenshot.py`) of the same session is perfectly straight.

## Root cause

Physical: the LCD module sits slightly rotated in its round bezel. The
bezel hides the glass edge, so the tilt is only visible through the
content, measured against the housing's real landmarks (the knob, the
case).

The software can be ruled out: LVGL draws on an axis-aligned pixel grid,
the framebuffer maps to the panel scan 1:1, and the only rotation in the
chain is 0/90/180/270. The framebuffer screenshot confirms it — the dial
gap is centered within a degree of vertical. The tilt is introduced after
the framebuffer, by the glass.

## Fix

When the mounting cannot be changed, the widget's `rotation:` option
pre-rotates the whole dial inside the framebuffer to cancel the physical
tilt. Positive degrees are **clockwise** (LVGL's angle convention), so a
glass rotated counter-clockwise takes a positive value. It is a
per-physical-unit value — tune it by eye on the panel (0.1-degree steps):

```yaml
- climate_display:
    ...
    rotation: 3.0   # pre-rotate the whole dial 3 deg clockwise
```

The mechanism is LVGL's object **transform style** on the widget's root
object (`DialView::set_rotation`): the whole subtree — background bake,
zone arcs, handles, labels, cards — is staged into a layer clipped to the
current refresh area and composited rotated, so partial refreshes stay
area-proportional. An unset `rotation` emits no setter and costs nothing.

`rotation` is capped at ±45 degrees: a quarter turn (90/180/270) belongs
to the display platform's own `rotation:` option, which rotates whole
buffer rows instead of staging the widget subtree per refresh.

## Two gotchas inside the fix

- The rotation style's unit is **0.1 degrees** (3600 = a full turn) — set
  300 expecting centidegrees and the dial lands 30 degrees off.
- The transform pivot style defaults to the object's **top-left corner**,
  not its center — `DialView::set_rotation` pins `transform_pivot_x/y` to
  `lv_pct(50)`; forget it and the widget rotates about its corner.
