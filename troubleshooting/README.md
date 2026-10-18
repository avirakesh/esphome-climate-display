# Troubleshooting

Collected gotchas: symptoms, root cause, and fix. Add one file per issue,
named after the failing behavior (kebab-case), and link it from this index.

## Index

| File | Symptom | Root cause |
| --- | --- | --- |
| [external-components-local-path.md](external-components-local-path.md) | Build fails with `Could not find directory ...` (or, if the path exists but the module errors, `Unknown widget type: climate_display`) | `external_components.source.path` is an absolute local path that doesn't exist on the build machine |
| [widget-sizing.md](widget-sizing.md) | Panel renders, but the dial/labels are off-center and clipped | `climate_display` widget used without `width`/`height`, so it falls back to LVGL's default object size (100×50) while the dial is a fixed 400×400 |
| [encoder-wiring.md](encoder-wiring.md) | Clockwise rotation decreases the value; or the target moves one step per two detents | Encoder A/B pins read as wired (swap needed); knob has 2 felt detents per electrical cycle (needs `resolution: 2`) |
