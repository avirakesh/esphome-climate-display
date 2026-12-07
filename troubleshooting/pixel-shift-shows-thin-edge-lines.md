# Thin light lines near the screen edge that jump with the pixel shift

## Symptom

With the burn-in wiggle active at a full-panel widget box (`100%`/`100%`),
thin light-grey lines appear inside the round display near the rim — a
vertical one around 3 o'clock and a horizontal one around 6 o'clock on the
2.1" field unit — and they jump position when the shift phase changes
(`pixel_shift_interval:` elapses). The 1.46" bench unit's "rim lines at the
wiggle phase" (see
[ghost-image-after-long-static-display.md](ghost-image-after-long-static-display.md))
are the same symptom, and the mechanism first blamed there — partial-update
window boundaries on windowed-SPI drivers — is **wrong**: the artifact shows
up identically on the 2.1"'s RGB-parallel ST7701S, which has no such
windows.

## Root cause

It is an LVGL-side repaint gap, not a panel-driver effect — proven on the
1.46" bench by reading the **framebuffer itself** over JTAG
(`tools/screenshot.py`): the band is in the pixels the firmware flushes.
On a 360 px panel at shift phase (2,2), framebuffer columns 350–353 and
rows 350–353 keep stale data (mean luma ~65 vs background 17) instead of
the flat `#161616` the bake draws there. The band's content is recycled
draw data from earlier frames (bake track, card fill — e.g. RGB565-decoded
(33,36,33) is exactly `CARD_BG_COLOR` `#242424`).

The trigger is **a widget box flush with the display edge plus a non-zero
shift phase** — independent of everything else. Bench matrix (360 px panel,
mock mode, captured over JTAG; all shift configs at phase (2,2) unless
noted):

| Config | Band? |
| --- | --- |
| `100%` box + `rotation: 3.0` + translate-style wiggle | cols & rows 350–353 |
| `100%` box + `rotation: 3.0`, wiggle off (phase (0,0)) | clean |
| `100%` box, no rotation + translate-style wiggle | same band |
| `100%` box + `rotation: 3.0`, wiggle via `lv_obj_set_x/y` position move | **same band** — the translate style is not the culprit |
| `100%` box, no rotation + position-move wiggle | same band |
| `100%` box + wiggle, captured 3 s after a phase flip (settled) | band persists — not a capture race |
| `352` centered box (4 px margin) + wiggle | clean |

The page-background match (`bg_color: 0x161616`, the
[light-band](light-band-at-panel-edges.md) fix) cannot hide it: the band is
inside the widget's own area — un-repainted stale pixels — not an exposed
page strip.

## Fix

Keep the widget box a few px clear of the panel rim so every shift phase
stays fully inside the panel — e.g. `472×472, align: CENTER` on the 480 px
2.1", as `352×352` already does on the 360 px 1.46". The geometry scales to
the box, so the dial just shrinks ~2%, invisibly. (Verified on both
reference panels: inset box + active wiggle → clean framebuffer, four full
wiggle cycles.)

The widget side of the fix: `pixel_shift_interval:` is now **opt-in**
(default `0s`, was 1 min), and when it is enabled `DialView` checks the
widget box on its first settled layout and insets any flush edge to a 4 px
margin (`autoinset_wiggle_box_`), so a `100%` widget self-corrects —
bench-verified: the auto-inset output is byte-identical to the manual
`352×352` recipe at a (2,2) phase, and an already-inset box is left
untouched. Two LVGL details shaped the implementation: an `align:` style is
re-applied on layout, so `lv_obj_set_x` is an *offset* on top of the aligned
position and would double-count the centering (the position is only nudged
when no align style is set); and a rotated content box overflowing a
scrollable page shifts child coordinates, so the clearance check runs once
on the first settled box rather than every poll.
