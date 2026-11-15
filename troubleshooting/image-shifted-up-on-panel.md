# Whole UI shifted up on the glass (framebuffer is centered)

## Symptom

On the physical panel the dial sits visibly **shifted up** — more dark
margin at the bottom of the circle than at the top. The **framebuffer is
correct**: JTAG screenshots show the UI centered (digit ink rows 204..274,
center 239/240; the temperature group x-centers on ~240). So the fault is
between the framebuffer and the glass, in the panel scanout.

**Key trap:** JTAG screenshots can *never* show this. `lv_snapshot_take`
captures the LVGL buffer *before* scanout, so every pixel-level check
reports a perfectly centered image. Only physical observation discriminates.

## Diagnosis

Draw a white frame at the extreme edges of the 480×480 framebuffer
(4 px rectangles at `y=0`, `y=476`, `x=0`, `x=476` — bare `obj` widgets
after the display widget; the `rectangle` LVGL widget does not exist in
ESPHome 2026.9.1) and look at the glass:

- **Top line missing entirely, bottom band fatter than 4 px, left/right
  even** → the framebuffer is scanned into the active area shifted up by
  ≥4 lines; the bottom of the visible window repeats the last framebuffer
  row (the fat white band). A scanout/gate-window offset, not the widget.
- Frame flush all around → scanout is clean and any perceived offset is
  mechanical (lens/bezel), not fixable in firmware.

## Root cause

The ST7701S init sequence was **missing the vendor's page-10h timing
registers** — it jumped from the page select straight to `0xCC`:

```
[0xC0, 0x3B, 0x00]   # RTN1/RTN3: gate return (non-display) periods
[0xC1, 0x0B, 0x02]   # SWEEP: gate-line inversion / sweep options
[0xC2, 0x00, 0x02]   # NOL: non-overlap periods
```

`0xC0` in particular sets how many gate lines the scan runs before source
sampling starts — i.e. where the 480 latched rows land in the panel's
gate window. Without it the panel's default places the image too high, so
the top rows fall off the visible window and the bottom rows smear into
the last scanned line. The RGB-parallel **porch settings matched the
vendor exactly** (`hsync 20/10/10`, `vsync 8/10/10`, 18 MHz) — porch
matching alone is *not* sufficient: the controller's internal gate timing
registers must match too.

## Fix

Add the three commands right after the page-10h select (`0xFF, 0x77,
0x01, 0x00, 0x00, 0x10`), in the vendor's order:

```yaml
init_sequence:
  - [0x01]
  - [0xFF, 0x77, 0x01, 0x00, 0x00, 0x10]
  - [0xC0, 0x3B, 0x00]
  - [0xC1, 0x0B, 0x02]
  - [0xC2, 0x00, 0x02]
  - [0xCC, 0x10]
  # ... rest of the vendor sequence
```

After flashing, the white frame sits symmetrically on all four sides and
the dial is centered on the glass.

## Prevention

- **Copy the vendor init sequence verbatim.** Command-set diffs against
  the vendor example (`example/esphome/Lesson04/21-lvgl-interface.yaml`)
  are cheap to compute and this one was invisible in a line-by-line read.
- When comparing, normalize comments/whitespace — and note the vendor
  keeps `0x36` MADCTL at `0x08` while ours sets `0x00` and uses
  `color_order: RGB`: that difference is color order, not position, and
  colors verified correct on the glass, so leave it.
- For any "misaligned on the glass but centered in the screenshot"
  report, reach for the physical white-frame test first — screenshots are
  blind below the framebuffer.
