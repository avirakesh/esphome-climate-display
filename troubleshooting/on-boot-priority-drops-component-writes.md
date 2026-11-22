# Ambient LED ring stays dark: `on_boot` asserts never reach the GPIO

## Symptom

On the CrowPanel 1.46", an `esp32_rmt_led_strip` ring on GPIO48 stays completely
dark no matter what is commanded — while the same commands work on the vendor
Arduino demo. Logs show the widget commanding the light correctly (and the ring
animates fine in the vendor factory firmware), and a *runtime* toggle of another
plain-GPIO output (the power indicator, GPIO40) works — but a boot-time
`output.turn_on` of the ring's power-gate pin (GPIO17) shows no effect.

## Root cause

Two compounding facts:

1. **The 1.46" ring has a hardware power gate.** GPIO17 drives an NPN that
   pulls the gate of a PMOS high-side switch; the PMOS sources the pixels'
   5 V rail (`VCC_5V-RGB`). GPIO17 LOW ⇒ pixels unpowered ⇒ totally dark,
   regardless of the data line. (Vendor schematic
   `ESP32 Display-1.46-V1.0.sch`, net `GPIO17` → `R34` → `Q3.B`; also
   documented in the vendor Arduino code and third-party tutorials as the
   #1 cause of "my LEDs don't light up".)
2. **`on_boot` component-control actions at the vendor examples' priority
   (800/900) run before components' `setup()` and are silently dropped for
   raw-GPIO outputs.** ESPHome's default `on_boot` priority is 600, and
   component `setup()` runs afterwards (priority 0 in the scheduler). The
   `gpio` output platform latches nothing before its `setup()` configures
   the pad: the early `output.turn_on: ring_power` left the pad *enabled*
   but *LOW* — proven directly by reading the GPIO pad registers from a
   probe lambda (`REG_READ(GPIO_OUT_REG/…_1_REG)`): `gpio17 en=1 out=0`.
   The bug is masked on the 2.1" board because PCF8574-based outputs *do*
   latch their state in software and flush it at the expander's `setup()` —
   which is why the vendor 2.1" example works despite the same pattern.
   Arduino has no such layer: `digitalWrite` in `setup()` touches the pad
   directly.

The display itself is unaffected because its own rails are derived from the
always-on USB regulator; only the gated peripherals (ring, external 5 V
ports) notice.

## Fix

Drive the rails and the ring gate with the **components' own setup** —
`switch: platform: gpio` with `restore_mode: ALWAYS_ON` — and queue any
remaining component-control actions at `on_boot` **priority -1000** (the
scheduler's `AFTER` constant; the keyword `AFTER` itself is not accepted
by the `on_boot` schema, use the number). Both example configs and the
test configs now do this.

## Prevention

- Any action that controls another component (`output.turn_on`,
  `switch.turn_on`, `light.turn_on`, …) queued from `on_boot` at the
  default or higher priority may be dropped — use `priority: -1000` or
  let the component apply its own boot state (`restore_mode`).
- The symptom class (pin enabled, latch LOW despite a logged `turn_on`)
  generalizes: when a GPIO-level effect fails but the logs look right,
  dump `GPIO_ENABLE(_1)_REG` / `GPIO_OUT(_1)_REG` from a lambda — pad
  registers don't lie, logs do.
- When a "driver" bug is suspected on a known-good board, compare against
  the factory firmware to split hardware from software early: here the
  vendor demo lighting the ring immediately narrowed everything to the
  ESPHome-side driving.
