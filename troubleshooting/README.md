# Troubleshooting

Collected gotchas: symptoms, root cause, and fix. Add one file per issue,
named after the failing behavior (kebab-case), and link it from this index.

## Index

| File | Symptom | Root cause |
| --- | --- | --- |
| [external-components-local-path.md](external-components-local-path.md) | Build fails with `Could not find directory ...` (or, if the path exists but the module errors, `Unknown widget type: climate_display`) | `external_components.source.path` is an absolute local path that doesn't exist on the build machine |
| [widget-sizing.md](widget-sizing.md) | Panel renders, but the dial/labels are off-center and clipped | `climate_display` widget used without `width`/`height`, so it falls back to LVGL's default object size (100×50) while the dial is a fixed 420×420 |
| [encoder-wiring.md](encoder-wiring.md) | Clockwise rotation decreases the value; or the target moves one step per two detents | Encoder A/B pins read as wired (swap needed); knob has 2 felt detents per electrical cycle (needs `resolution: 2`) |
| [light-band-at-panel-edges.md](light-band-at-panel-edges.md) | A thin light band frames the screen edge; screenshot corners are `#F7F7F7` and the dark UI is 476×476, not 480×480 | ESPHome lvgl pages and the widget object are plain `lv_obj`s with LVGL's default light theme (light bg, border, padding) showing through around the dial |
| [openocd-telnet-memory-read.md](openocd-telnet-memory-read.md) | Over OpenOCD's telnet console, `halt` works but `mdw` prints nothing and `dump_image` writes a 0-byte file | Six stacked quirks: prompt is `> `; `dump_image` takes filename first; `init` resets the chip (wipes the buffer); a `> ` prompt is emitted per output line; `dump_image` is silent for the whole read; the buffer is in PSRAM (`0x3C…`), not SRAM |
| [radial-gradient-zero-end-radius.md](radial-gradient-zero-end-radius.md) | Device crash-loops at boot once the pip uses a radial gradient (`lv_draw_sw_grad_radial_setup: Asserted at expression: r_end != 0`) | `lv_grad_radial_init` takes a point on the end circle, not a radius — passing the center twice gives radius 0; also needs `LV_USE_DRAW_SW_COMPLEX_GRADIENTS` |
| [full-panel-radial-gradient-watchdog.md](full-panel-radial-gradient-watchdog.md) | Boot loop with `CRASH DETECTED ON PREVIOUS BOOT / Reason: Task wdt` after adding a full-panel radial-gradient background | The SW renderer evaluates the gradient per pixel; 480×480 exceeds the 5 s task-watchdog budget. Fix: concentric arc bands with solid fills |
| [glow-bands-invisible-low-opa.md](glow-bands-invisible-low-opa.md) | Translucent arc bands (opa 4–20) render as nothing — no error, pure background pixels | RGB565 framebuffer quantization: sub-~16 opa blends round back to the destination and don't accumulate across layers |
| [image-shifted-up-on-panel.md](image-shifted-up-on-panel.md) | Whole UI sits shifted up on the glass while JTAG screenshots show it perfectly centered | ST7701S init missing the vendor's page-10h timing registers (`0xC0` RTN gate non-display periods in particular), so the gate window places the image too high — porches alone matching the vendor is not enough |
| [screenshot-capture-mock-tick-skew.md](screenshot-capture-mock-tick-skew.md) | Screenshot diff of a supposedly pixel-neutral build shows ~0.25% pixels differing (crop shows a different mock temperature, e.g. 22.4 vs 22.5) | The fixed-delay capture point sits between mock ticks by phase luck; boot work before the mock/screenshot timers are created shifts it one tick |
