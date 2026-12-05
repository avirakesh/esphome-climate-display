# `climate_display` widget renders off-center / clipped

## Symptom

The panel powers up and draws something, but the layout is broken: parts of
the dial are off-center, and the arc and labels are clipped (cut off) at the
widget's edges.

## Root cause

At the time this was hit, the component **never set a size on the widget
object itself** —
`ClimateDisplay::set_obj()` just attached the `DialView`, and the dial
geometry was hard-coded in `dial_view.cpp`:

- the dial arc is a fixed **420×420** centered on the widget (today's
  equivalent: `DialGeometry::dial_size`, 420 at the 480 px design base)
- every label/card is positioned relative to the **widget's center**

So the layout only looks right when the widget occupies the whole display
(480×480 on the CrowPanel). If the widget's `width`/`height` are omitted in
the YAML, LVGL falls back to its **default object size (100×50)**: the
420×420 dial overflows the 100×50 box and gets clipped at the widget bounds,
and all the center-aligned labels pile up in the middle of the page — exactly
the "off-center + clipped" symptom.

```yaml
# Broken: widget falls back to LVGL's default 100×50
- climate_display:
    align: CENTER
    ...

# Fixed: widget fills the page
- climate_display:
    width: 100%
    height: 100%
    ...
```

## Fix

Give the widget an explicit size — for a full-page dial, `100%`/`100%` of the
page:

```yaml
- climate_display:
    width: 100%
    height: 100%
```

(`align: CENTER` is then redundant: a full-size widget has nothing to align.)

## Component-side follow-up (done)

The config-time half landed first: the widget's `validate()` hook **fails the
config** when `width` or `height` is not set, with a message naming the fix.
The scaling half is done too: `DialGeometry` now scales every dimension to
the widget's box — seeded from the 480 px design base and corrected at
runtime from `LV_EVENT_SIZE_CHANGED` (deferred and debounced; see
[resize-rebuild-inside-layout-crash.md](resize-rebuild-inside-layout-crash.md))
— so a px-sized widget renders a working sub-panel dial.

The explicit-size requirement stays: without it the 100×50 fallback would
just draw a tiny dial, which is never what was meant. Fonts are
compile-time sizes and must be scaled with the widget (ratio table in
the 2.1" example config's font section); when they were not, the device logs a
`text does not fit` warning naming what overflows.
