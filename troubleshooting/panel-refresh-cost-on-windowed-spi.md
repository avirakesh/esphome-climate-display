# Panel refresh cost on the windowed-SPI panel (what repaints, and when)

## Symptom

No failure — the reference measurement for questions like "what does this
panel refresh at idle?", "why the `lvgl took a long time` warning at boot?",
"what does a wiggle phase change / background swap actually write?". The
numbers come from a temporary flush-callback wrapper that logs every write
window: `config/flush_window_diag.h` (scratch, keep out of git), installed
from `on_boot` at priority −2000 so the display object already exists.

## Measured (mock mode, 352×352 centered widget)

- **Idle steady state: zero flushes.** Over 45 s of idle mock, no
  `flush window` line at all. The screen is fully event-driven —
  `update_interval: never` works as documented; the LVGL timers (housekeeping,
  ambient sync, pixel-shift feed) are equality-gated and repaint nothing
  when nothing changed.
- **Boot / geometry-rescale settles with full-panel repaints:** pairs of
  `360x180` flushes (the two panel halves; the 50% LVGL buffer splits a
  full-screen refresh), ~29 ms each — one full repaint ≈ 58 ms of SPI time
  at the 20 MHz `data_rate` this diagnostic ran with. These repeat while the
  start-up re-bake and the deferred `apply_box_` rebuild settle.
- **Mock mode's first ~30 s** dirties the center stack (`148x138` @ 8–9 ms)
  and the temperature pip (small ~`20x18` windows marching along the ring)
  as the simulated temperature ramps — expected, transient.
- **A wiggle phase change** invalidates the widget subtree (the translate
  style change), i.e. a re-composite of the dial region — not just the
  2 px edge strips. At the 1 min default that is a handful of 8–29 ms
  windows per minute.

## What this tells you

- Idle SPI load is nil; any "the bus seems busy" suspicion means something
  *is* changing on screen — find the writer, not the refresh timer.
- Full repaints (bake swap, rescale, pixel-shift phase change) cost ~60 ms
  on this driver; interaction-sized partials (a mode card, a digit) are
  single-digit ms. The setpoint-glide sweep cost will live between those.
- Flush durations scale with `data_rate`: these numbers are the 20 MHz
  diagnostic run; the production 40 MHz halves them.
- If a `lvgl took a long time for an operation` warning appears, first
  check whether it lands only during boot settling (this pattern) —
  transient re-bakes legitimately exceed the 50 ms component budget.
