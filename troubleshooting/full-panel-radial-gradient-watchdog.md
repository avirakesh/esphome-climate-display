# Task watchdog when drawing a full-panel radial gradient

## Symptom

The state-glow background (an edge vignette behind the dial) is built as one
full-panel object filled with a radial gradient (transparent center → tinted
edge). The panel renders a single frame (or nothing) and the device reboots;
the next boot logs:

```
CRASH DETECTED ON PREVIOUS BOOT
Reason: Task wdt
```

The small radial gradient on the current-temperature pip of the day (18 px)
draws fine — it is only the 480×480 gradient that kills the loop. (The pip is
since a solid translucent fill; the size rule still stands.)

## Root cause

The software renderer (`LV_USE_DRAW_SW_COMPLEX_GRADIENTS`, the only gradient
renderer on ESP32-S3 without a GPU) evaluates the radial gradient per pixel.
Over a full 480×480 panel that takes multiple seconds per render pass on the
240 MHz core, blowing the loopTask's 5 s task-watchdog budget. Any invalidation
re-triggers it, so the device watchdog-resets in a loop. LVGL's gradient
benchmark notes assume desktop-class targets; there is no size warning in the
API.

## Fix

Drop the gradient object and move the tint computation out of the render
pass. The glow today is neither a live object nor a gradient primitive:
`BakedBackground::paint_glow_()` (`baked_background.cpp`) computes the
radial falloff **per pixel once, straight into the bake's RGB565 buffer**
(linear alpha to `glow_reach`, Bayer-dithered re-encode) — one integer pass
at bake time, zero per-frame cost.

Interim recipe (kept for the technique): when the glow *was* drawn by LVGL's
renderer, it was faked with **concentric solid-fill arcs** (`lv_arc` full
circles, `arc_width` ramping, `arc_opa` stacked) — solid-color blends are a
fast path; eight full circles cost microseconds. That recipe survived as the
bake's arc draws until the disk staircase itself became visible, and the
per-pixel pass replaced it.

Follow-up gotcha in that interim fix: the bands' `arc_opa` values had to stay
**>= ~16**. LVGL blends against the RGB565 framebuffer, whose channels carry
only 5–6 bits; a 4–8% blend of the glow tint onto the dark background rounds
back to the destination and the band silently never appears (verified on
hardware: bands at opa 6–20 rendered as pure background). The per-pixel bake
is not subject to that floor — it dithers its own faint tail — but see
[glow-bands-invisible-low-opa.md](glow-bands-invisible-low-opa.md) for the
renderer-side rule.

## Prevention

- Reserve complex gradients for small objects (the 18 px gradient pip of the
  day was fine); for panel-wide tints use solid-fill geometry instead.
- If a boot reports `CRASH DETECTED ON PREVIOUS BOOT / Reason: Task wdt`
  right after a rendering change, suspect a per-frame draw cost regression,
  not the state machine.
- On ESPHome/LVGL upgrades: re-check whether a GPU/dma2d-backed gradient path
  or a faster SW gradient blend lands for esp32s3; if so, the bake's manual
  falloff pass can go back to a real gradient primitive.
