# Translucent arc bands render as nothing (RGB565 quantization floor)

## Symptom

The state-glow vignette (concentric `lv_arc` bands, low stacked
`arc_opa` values ~4–20 to fake a soft gradient) renders **nothing at all**:
the annulus reads as pure background pixels in a JTAG screenshot, with no
assert, no crash, and no console output. Bumping the same bands' opa to
18+ makes them appear instantly.

## Root cause

LVGL blends directly into the RGB565 framebuffer (5- and 6-bit channels on
the RGB-parallel panel). Blending a low-opaque source onto a dark destination
is rounded to those 5–6 bits per layer — at opa below ~16 the delta of the
glow tint (a muted red) over the `#161616` background is smaller than one
channel step, so every layer rounds back to the destination and contributes
zero. Stacking many such layers cannot rescue it: **the rounding does not
accumulate** (each blend is quantized against the already-rounded result).

## Fix

Give each band an opa of at least ~16 and shape the gradient ramp on those
steps instead of many sub-threshold layers (the disk recipe's opacities — 18..60,
ramping the *composites*, not one ultra-thin layer per step).
The 5-bit channel spacing (~8/255 on red) is coarse enough that the steps
still read as a smooth gradient at panel scale.

Status since: the glow is no longer drawn through LVGL's blend at all —
`BakedBackground::paint_glow_()` computes the falloff per pixel into the
bake buffer and re-encodes with ordered dithering, so the faint tail
survives quantization as dither instead of needing an opa floor. The rule
itself still governs anything that *does* ride LVGL's blend (zone arcs,
cards): sub-~16 opacities on dark destinations render as nothing.

## Prevention

- When a translucent effect renders as nothing (no error anywhere), suspect
  the color-depth floor before the object tree — and check with a
  deliberately loud value (opa 200) first.
- A JTAG screenshot probe of expected-pixel values distinguishes "not drawn"
  (pure background) from "drawn wrong" (tint present but off) in one shot.
- On upgrades (LVGL or a panel with a 24-bit buffer), the floor changes with
  the buffer format; re-check whether low-opa stacking works again.
