# Light band / border around the dial at the panel edges

## Symptom

The dial renders full-size and centered, but a thin **light band** (a few
pixels wide) frames the screen edge — most visible at the corners of a
JTAG screenshot: the corners sample as `(247,247,247)` (`#F7F7F7`) while the
dial's own background is `#161616`. The dark area is **476×476**, inset ~2 px
on every side, instead of the full 480×480.

## Root cause

The default-theme chrome of two plain `lv_obj`s leaks through:

1. **The page is a bare `lv_obj`.** `LvPageType::setup()` does
   `lv_obj_create(nullptr)` — an ESPHome lvgl page is a plain object, so it
   gets LVGL's **default (light) theme** base styles: `#F7F7F7` background,
   1 px border, padding. The widget's `width/height: 100%` resolves against
   the page's **content box** (inside that padding/border), and the page's
   light background shows in the gap.
2. **The widget object is also a plain `lv_obj`.** `obj_creator` returns
   `lv_obj.create(parent)`, whose default-theme 1 px light border and
   padding draw a light line around the widget's own dark background
   (the band samples ~(231,227,231), a lighter gray than the page gap).

`DialView::attach()` set the widget's background color but never removed its
default styles, and the page was left unstyled.

## Fix

- **Component:** `DialView::attach()` now calls
  `lv_obj_remove_style_all(parent)` before painting its own background — no
  default border/padding/leftover bg on the widget object.
- **Config (the page must still be de-chromed):**

  ```yaml
  lvgl:
    pages:
      - id: main_page
        bg_color: 0x161616   # match the dial background
        border_width: 0
        pad_all: 0            # makes 100% = the full 480×480
        widgets:
          - climate_display: ...
  ```

## Prevention

- Verify edges in a JTAG screenshot: sample the corners and a ring of the
  outer pixels — all should be the dial's background color. The pixel audit
  that caught this compared corner colors before/after the fix
  (`(247,247,247)` → `(16,20,16)`).
- The RGB565 round-trip quantizes `#161616` to `(16,20,16)` (6-bit green) —
  that is expected, not a color bug.
