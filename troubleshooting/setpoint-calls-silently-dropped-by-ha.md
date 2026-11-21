# Setpoint changes never apply (heat_cool), while mode and fan mode do

## Symptom

Against a real Home Assistant instance, turning a setpoint handle in
`heat_cool` mode does nothing: the optimistic value sits on screen, HA's
state never changes, and when the override clears the dial snaps back to
the old setpoint. `climate.set_hvac_mode` and `climate.set_fan_mode` from
the same widget apply fine. Nothing is logged on the device — the calls
"go out" cleanly.

## Root cause

The service-data keys were wrong: the calls sent `temperature_low` /
`temperature_high`, but the **action's parameter names** are
`target_temp_low` / `target_temp_high` (the single-setpoint parameter
`temperature` is correct, which is why `heat`/`cool` are unaffected — and
why the bug looks mode-specific). The `target_temp_*` spelling belongs to
the **attribute** names of the state subscriptions; the action happens to
name them differently, and it's easy to reuse them.

HA's service schema rejects unknown keys outright
(`extra keys not allowed @ data['temperature_low']`), so the whole
`climate.set_temperature` call dies **server-side** — the native API
transport accepts the request, so the device sees no error at all. The
failure is only visible in HA's log (Settings → System → Logs) as an
invalid-service-call error.

## Fix

Send the action's own parameter names. A range adjustment sends the
**pair** — the new bound plus the untouched one (`target_temp_low` with
the current `target_temp_high`, and vice versa) — the way HA's own
dual-setpoint dial does: the docs state each bound is required alongside
the other when the device targets a range, and some integrations rewrite
the whole range, which would drop a single-bound call's other value.
A bound that was never pushed is skipped (only the known one is sent).

In this component: `apply_intent_()` → `call_set_temperature_()` in
`climate_display.cpp`.

## Diagnosing

- HA's log is the tell: an `Invalid service call` / `extra keys not
  allowed` error for `climate.set_temperature` while the device side logs
  nothing.
- Cross-check the exact key names against the action's YAML reference
  (home-assistant.io → Actions → `climate.set_temperature` → *Options in
  YAML*), not against the attribute names the device reads.
