# `climate_display` widget renders off-center / clipped

## Symptom

The panel powers up and draws something, but the layout is broken: parts of
the dial are off-center, and the arc and labels are clipped (cut off) at the
widget's edges.

## Root cause

The component **never sets a size on the widget object itself** —
`ClimateDisplay::set_obj()` just attaches the `DialView`, and the dial
geometry is hard-coded in `dial_view.cpp`:

- the dial arc is a fixed **420×420** (`DIAL_SIZE`) centered on the widget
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

## Open improvement (component side)

This is currently a config-only fix; the component should be made robust:

- warn (or fail) in the Python `validate()` hook when neither `width` nor
  `height` is given, since the dial geometry is fixed-size, and/or
- make the dial **scale to the widget size** (recompute geometry from the
  parent's area, e.g. on `LV_EVENT_SIZE_CHANGED`) so the widget works in
  sub-page layouts too.
