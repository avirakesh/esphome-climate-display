# Faint stripes and a ghost of old content on the glass

## Symptom

On the 1.46" bench panel the UI appears overlaid with thin vertical
stripes (plus an occasional thick one) **on every boot** — including after
a real power cycle. The JTAG framebuffer is byte-identical to the clean
baseline, the serial log is clean, and firmware A/Bs change nothing: ring
rail off, `rotation:` off, pre-glow firmware, PSRAM at 40 MHz, panel SPI
at 20 MHz all garble exactly the same. A solid red page looks perfect; a
flat dark-grey page shows the stripes **and the ghost of the giant `2`
from the mock dial's temperature digits** — the giveaway.

## Root cause

Not init, not firmware: **image retention (burn-in) in the LCD module**.
The bench ran the mock dial for hours — a few giant static digits at
200/255 backlight, refreshed only once a second. The liquid crystal's
cells fatigue where the same voltage pattern held for a long time, and
the fatigued cells render differently forever after. Every observation
fits:

- The ESP is right and the panel is wrong, so the JTAG framebuffer (read
  while the CPU is halted) is clean and the artifact survives a power
  cycle — it lives in the cell material, not in any buffer.
- A saturated red field masks it (all pixels fully driven); dark content
  exposes it — the "stripes" are retention bands across the gate/source
  columns, the "ghost" is the digit itself.
- It appeared "suddenly after a good yesterday" because retention
  accumulates invisibly and crosses the visibility threshold in one
  session.

## Fix

Recovery (works on temporary retention, the common case): run a
**full-screen color cycle at max backlight** — white/red/green/blue, ~1 s
per color, for an hour or two (a small lvgl page whose `bg_color` an
`interval:` action cycles; a throwaway bench config, not kept in the repo) —
then re-check a flat dark field; repeat if a ghost lingers. (Verified on
the 1.46" bench unit: after ~45 min of the cycle, the flat dark field
came back perfectly clean in one pass.)

Prevention is the component-side answer: the widget's
**`pixel_shift_interval:` option (opt-in; default 0s keeps the wiggle off)**
nudges the
whole widget 2 px along a four-step square — the phase is
`ClimateViewModel::pixel_shift(now)` (host-tested), applied via
`DialView::set_pixel_shift` using LVGL's **translate style** (part of the
object transform, composes with the `rotation:` tilt compensation, and
partial refreshes stay area-proportional). Static glyphs never stay
pinned to the same cells. When enabled, the view also insets the widget
box itself if it lacks edge clearance for the shift
([pixel-shift-shows-thin-edge-lines.md](pixel-shift-shows-thin-edge-lines.md));
where the box is inset, the 2 px step is invisible because the page
background is set to the dial's own `#161616` (the light-band gotcha fix).

### What the wiggle does — and does not — defend against

- Retention is **differential** cell stress, concentrated at content
  *edges* (adjacent cells held at very different gray levels);
  uniformly-driven regions age uniformly and stay invisible. The wiggle's
  job is to break long edge dwell, and it does — every edge sweeps a 2 px
  band each interval instead of sitting pinned for hours.
- A feature wider than the shift (a glyph stroke ~10 px wide at 2 px
  shift) keeps its interior pixels at the same value across all four
  phases. That residual aging is uniform, hence not a visible ghost —
  but the wiggle does not scramble every pixel. This is exactly how TV
  "pixel shift" works (typically 1–4 px); the distance is one constant
  (`PIXEL_SHIFT_PX` in `view_model.cpp`) if a unit ever wants a wider
  sweep.
- The defense is layered: with `standby_timeout` at its default,
  hours-long high-drive dwell is impossible anyway (the panel dims to
  ~20% after 5 min idle). For long unattended static runs keep standby
  enabled with a modest standby brightness, and optionally tighten
  `pixel_shift_interval` (e.g. 30s).
- This defends against **LCD image retention** — largely recoverable, and
  the class these reference panels are. It is not a guarantee against
  OLED-style permanent burn-in (different panel class, far stricter
  requirements) or against pathological setups (max brightness, standby
  disabled, 24/7 static content).

## Related artifact: edge lines with the pixel shift (superseded explanation)

With the wiggle active at a full-panel widget size (`100%`), this 1.46"
unit showed thin grey lines **at the visible rim** that **jump position
with the shift phase**. This entry's first explanation — partial-update
window boundaries on the windowed SPI driver — turned out **wrong**: the
2026-12-07 re-diagnosis (JTAG framebuffer captures, config matrix) shows
LVGL itself leaves ~4 px of un-repainted stale columns/rows when a box
flush with the panel edge moves, on **both** reference panel classes
(including the 2.1"'s RGB-parallel ST7701S). Same fix, better reason: keep
the widget box a few px clear of the rim (e.g. 352×352 centered on 360 px,
472×472 on 480 px — the geometry scales, the dial shrinks ~2%). The wiggle
is also now **opt-in** (`pixel_shift_interval` default `0s`). Full
symptom/matrix/fix:
[pixel-shift-shows-thin-edge-lines.md](pixel-shift-shows-thin-edge-lines.md).

## Diagnostic rule worth keeping

Garbled glass + clean JTAG framebuffer = the corruption is after the
memory: panel init/power sequencing (see
led-ring-rail-at-boot-garbles-lcd.md) **or retention**. To split them:
display a flat saturated field, then a flat dark field, then look for a
ghost of yesterday's content. Boot-sequence corruption follows the boot;
retention follows the *content history*.
