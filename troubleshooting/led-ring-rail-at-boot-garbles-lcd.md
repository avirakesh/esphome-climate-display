# LCD garbles when the CrowPanel 1.46" LED-ring rail powers up at boot

## Symptom

On the CrowPanel 1.46", with the ambient ring's power gate (`switch` on
GPIO17) asserted ON at component-setup time (`restore_mode: ALWAYS_ON`),
roughly **half of all boots** bring up a garbled round display — while a
JTAG framebuffer read (`tools/screenshot.py`) shows LVGL rendered a
perfectly correct image. Turning the gate off restores a correct display
(0/5 corrupt); the ring itself remains dark. Non-deterministic: the same
binary is fine on some boots.

## Root cause

Powering the gated pixel rail (`VCC_5V-RGB`: GPIO17 → NPN → PMOS → 8
WS2812 pixels + bulk cap, per the vendor V1.0 schematic) *while the SPI
(ST77961, 40 MHz) panel is initializing* corrupts the panel's internal
state on some boots — a supply/transient coupling into the panel, not a
software fault (the framebuffer stays clean; only the glass shows
garbage). The vendor Arduino demo avoids this by strict sequencing:
rails first, delays, then panel init, then ring data — an ESPHome
component's `setup()` does not preserve that ordering.

(The exact coupling path is not characterized; what is proven is the
ordering: gate-on-before/during init corrupts, gate-on-after init does
not, on both test and example builds.)

## Fix

Keep the ring gate OFF at setup (`restore_mode: ALWAYS_OFF`) and switch
it on from `on_boot` **after** everything is up — `priority: -1000` plus
a short settle delay (the configs use ~1.5 s total, after the panel
init and first paint). The light's `pulse` effect re-streams pixel
frames every `update_interval` (500 ms), so the ring lights within half
a second of the gate closing; no component-side re-command is needed.
Result: 0/5 corrupt boots with display and breathing ring both working.

## Prevention

- On boards that gate peripheral power rails with a GPIO, bring the
  rail up **after** the display is initialized — never in the same
  setup-time window as the panel init.
- A garbled panel + clean JTAG framebuffer = the render path is fine;
  look at panel-side power/init sequencing, not at LVGL.
- Non-determinism that survives re-flashing is physical (power,
  timing), not config content — bisect by feature (here: flip the one
  rail off) before theorizing.
