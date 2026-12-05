# Fixed-delay screenshot captures shift one mock tick when boot work changes

## Symptom

The JTAG screenshot gate reports a small but real pixel diff (~0.25% — here
593 px, bbox confined to the temperature group, the ring pip and the handle
zone) between two builds that are not supposed to change any pixels. Looking
at the crops, both captures are crisp and identically styled — but the
displayed temperature differs by one tenth: 22.4 °C before, 22.5 °C after.
The same build re-captured after a reset is always pixel-identical to itself,
so the capture is not flaky — it is *deterministically off by one mock tick*.

## Root cause

With `mock: true` the simulated current temperature advances every 1000 ms
(`mock_timer_`, created by `set_mock()`), and the one-shot capture timer
fires `screenshot_after` seconds after boot (created by
`set_screenshot_after()` — the *last* setter, so it is created right after
the mock timer). The capture point therefore lands between two mock ticks
only by phase luck: whether the tick boundary at `delay × 1000 ms` fires
before the snapshot **inside the same LVGL timer-handler pass** depends on
the creation-tick skew between the two timers — and any change to boot work
*upstream of the setters* shifts that skew.

It stayed invisible for a long stretch because the earlier diffs compared
builds that changed nothing on the attach path. The change that exposed it
(the lazy background bake) moved three full-panel SW bakes (~tens of ms
each) out of `attach` — which runs as the object's first setter, **before**
the mock/screenshot timers exist — and the capture point flipped one tick
over.

## Fix

Not a code bug — a property of the gate. Two workable comparisons:

- **State-aligned diff:** re-capture the *old* build with
  `screenshot_after: N+1` — the mock runs one more tick, landing the same
  state as the new build's `N` capture. Used once: the pre-change build at
  11 s vs the lazy-bake build at 10 s diffed **0 differing pixels of
  480×480**, proving the bake restructure changed no rendering.
- **Region-masked diff:** if the mock state at the capture point can't be
  aligned, diff with the mock-dependent regions (current-temperature text,
  pip, ring-dot zone at the current temperature) excluded.

## Prevention

- Read a failing capture diff **before** believing it: crop and look. Crisp
  text of a different value (`22.4` vs `22.5`) is state skew; blurred,
  shifted, or restyled pixels are a render regression.
- The "the mock state at the capture point is reproducible across boots"
  property is *within a build* (and across builds only when the boot cost
  before the setters is unchanged). Treat any clean cross-build diff claim
  as conditional on that.
- When a change moves significant work into/out of `DialView::attach` (or
  anywhere before `set_mock()`/`set_screenshot_after()`), expect the capture
  point to drift one tick and pre-plan the aligned comparison.
