# Boot crash loop when the dial rebuilds inside its own size event

## Symptom

The runtime geometry corrective is implemented as an `LV_EVENT_SIZE_CHANGED`
handler on the widget object that rebuilds the dial in place (object sizes,
style offsets, background re-bake). The device crash-loops at boot. Each boot
logs one rescale line naming a box that was never configured, then the crash
report:

```
I climate_display.dial: dial rescaled to the widget box 130x130 (seeded for 480 px)
...
CRASH DETECTED ON PREVIOUS BOOT
Reason: Task wdt
```

Decoding the saved backtrace with addr2line puts the rebuild *inside LVGL's
layout pass*: `apply_box_` ← `on_size_changed_` ← `lv_event_send` ←
`lv_obj_send_event` ← `lv_obj_refr_size` ← `layout_update_core`.

Note the `130x130`: that is not any configured size. The widget's
`width`/`height` styles are applied by codegen after `set_obj()`, and boot
layout passes update sizes incrementally — the first `SIZE_CHANGED` reports a
transient default-ish box; the configured box arrives later in the same pass.

## Root cause

Two facts stack up:

1. `LV_EVENT_SIZE_CHANGED` fires synchronously **from inside** the layout
   pass. Calling `lv_obj_set_size` / style setters from the handler marks
   layout dirty again, and LVGL services that synchronously — layout
   re-entry, cascading re-layouts, more events firing while coordinates are
   half-updated.
2. Boot-time layout passes report **transient** sizes before the box settles.
   A rebuild triggered from a transient value is stale immediately: full-panel
   background re-bakes (PSRAM allocs + arc painting across 480×480) for a box
   that changes again microseconds later.

The full rebuild cost, repeated for each transient value, inside one loopTask
pass, exceeds the 5 s task-watchdog budget — watchdog reset, forever.

## Fix

Defer the rebuild out of the event and debounce it on the existing
housekeeping timer (see `DialView::on_size_changed_` /
`DialView::poll_pending_box_`):

- The event handler only records the reported box (`pending_w_`/`pending_h_`)
  — it never touches the object tree.
- The 100 ms housekeeping poll applies the rebuild (`apply_box_`) only once
  the box is **stable across one poll** and differs from the current geometry.
  Boot transients settle within the first frame, so the poll only ever sees
  the final box.
- `apply_box_` no-ops when the resolved box equals the build-time seed — the
  full-panel case still costs nothing at startup.

## Prevention

- LVGL size/scroll events fire from within layout/draw: **record state in the
  handler, act from a timer** (or `lv_async_call`). Anything bigger than
  recording state — object creation/deletion, sizing, restyling siblings — is
  unsafe there.
- Never trust the first box reported at boot: codegen applies size styles
  after object creation and layout runs later, so intermediate sizes are
  normal.
- On ESPHome/LVGL upgrades: re-check whether LVGL batches nested size
  changes (that would make the synchronous path merely wasteful instead of
  crash-looping); the debounce stays correct either way.
