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
`interval:` action cycles — see the bench `test-146-recover` config) —
then re-check a flat dark field; repeat if a ghost lingers. (Verified on
the 1.46" bench unit: after ~45 min of the cycle, the flat dark field
came back perfectly clean in one pass.)

Prevention is the component-side answer: the widget's
**`pixel_shift_interval:` option (default 1min; 0s disables)** nudges the
whole widget 2 px along a four-step square — the phase is
`ClimateViewModel::pixel_shift(now)` (host-tested), applied via
`DialView::set_pixel_shift` using LVGL's **translate style** (part of the
object transform, composes with the `rotation:` tilt compensation, and
partial refreshes stay area-proportional). Static glyphs never stay
pinned to the same cells. The 2 px step is invisible on the reference
configs because the page background is set to the dial's own `#161616`
(the light-band gotcha fix) — the band exposed at one edge is the same
color the bake draws.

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

## Related panel-side artifact: window-boundary lines with the pixel shift

With the wiggle active at a full-panel widget size (`100%`), this 1.46"
unit shows thin grey lines **at the visible rim** that **jump position
with the shift phase** (four possible spots over 4 min). The framebuffer
is again byte-clean at the edges — same fingerprint as above, a
different mechanism: the widget's box edge *is* the panel edge, so every
phase change writes a full-length partial-update window (ST77961
`CASET`/`RASET` column window) and the boundary stresses a visible line
on this driver — the same window-boundary sensitivity that produced the
burn-in bands. Fix (config, not code): keep the widget box a few px
clear of the rim — e.g. 352×352 centered on a 360 px panel (4 px margin;
the ±2 px phases ride inside it). The geometry scales to the box, so the
dial just shrinks ~2%. This applies to windowed SPI drivers
(`mipi_spi`/`ili9xxx`); the 2.1"'s RGB-parallel ST7701S takes
full-frame DMA writes and has no window boundaries, so `100%` is fine
there. (Verified on the affected unit: at 352×352 centered, the rim
lines are gone through full wiggle cycles.)

## Diagnostic rule worth keeping

Garbled glass + clean JTAG framebuffer = the corruption is after the
memory: panel init/power sequencing (see
led-ring-rail-at-boot-garbles-lcd.md) **or retention**. To split them:
display a flat saturated field, then a flat dark field, then look for a
ghost of yesterday's content. Boot-sequence corruption follows the boot;
retention follows the *content history*.
