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

The small radial gradient on the current-temperature pip (18 px) draws fine —
it is only the 480×480 gradient that kills the loop.

## Root cause

The software renderer (`LV_USE_DRAW_SW_COMPLEX_GRADIENTS`, the only gradient
renderer on ESP32-S3 without a GPU) evaluates the radial gradient per pixel.
Over a full 480×480 panel that takes multiple seconds per render pass on the
240 MHz core, blowing the loopTask's 5 s task-watchdog budget. Any invalidation
re-triggers it, so the device watchdog-resets in a loop. LVGL's gradient
benchmark notes assume desktop-class targets; there is no size warning in the
API.

## Fix

Drop the gradient object and fake the gradient with geometry the SW renderer
handles cheaply: **concentric solid-fill arcs** (`lv_arc` full
circles, `arc_width` ramping, `arc_opa` stacked). Solid-color blends are a
fast path; eight full circles cost microseconds. See `BakedBackground::bake_()`
in `baked_background.cpp` (today's glow: nested disks, radii from
`DialGeometry::glow_disk_radius`, opacities from `GLOW_DISK_OPAS` in the same
file; the technique is identical to the edge vignette this fix replaced).

Follow-up gotcha in the same fix: the bands' `arc_opa` values must stay
**>= ~16**. LVGL blends against the RGB565 framebuffer, whose channels carry
only 5–6 bits; a 4–8% blend of the glow tint onto the dark background rounds
back to the destination and the band silently never appears (verified on
hardware: bands at opa 6–20 rendered as pure background).

## Prevention

- Reserve complex gradients for small objects (the 18 px pip is fine); for
  panel-wide tints use solid-fill geometry instead.
- If a boot reports `CRASH DETECTED ON PREVIOUS BOOT / Reason: Task wdt`
  right after a rendering change, suspect a per-frame draw cost regression,
  not the state machine.
- On ESPHome/LVGL upgrades: re-check whether a GPU/dma2d-backed gradient path
  or a faster SW gradient blend lands for esp32s3; if so, the band
  approximation in `DialView` can go back to a real gradient.
