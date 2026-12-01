# Climate Display

An [ESPHome external component](https://esphome.io/components/external_components/) that renders the
state of a Home Assistant climate entity on an ESP32 LVGL panel — and turns a rotary knob into a
remote for it. Drop it into any ESPHome config; no custom firmware code.

The entity lives in Home Assistant (natively, or on another ESPHome node such as an `ir_climate`
AC controller). The device subscribes to the entity's state and attributes over the **ESPHome
native API** — HA pushes every change, nothing is polled — and renders it as a Material-3-style
radial thermostat:

![The dial while heating: action label, large current temperature, target, mode and fan cards, red state glow](docs/images/thermostat-heat.png)

*Captured off the reference CrowPanel (mock mode) over USB-JTAG with
[tools/screenshot.py](tools/screenshot.py): the HVAC action ("Heating") and the panel's red state
glow, the current temperature (22.5 °C) and target (24.0), the setpoint handle and current-temperature
pip on the ring, and the mode/fan cards.*

- **Reads at a glance:** current and target temperature (a low/high range in `heat_cool`), HVAC
  mode, fan mode (when the entity exposes one) and the HVAC action. The panel border carries a
  **state glow** — red while heating, blue while cooling, amber while drying — and a red
  "HA offline" pill appears if Home Assistant is unreachable.
- **Controls:** with a rotary encoder and a press button wired up, you can select the mode, the fan
  mode and the setpoint(s) and adjust them with the knob. Each detent commits immediately (one HA
  service call per detent) and shows the new value right away — the optimistic display holds it
  until HA's confirmed state push lands (~1 s) and settles the display from there. Setpoint
  changes that come *from* Home Assistant (moved in the app, or by another controller) instead
  **animate**: the setpoint handle and its zone arc glide along the ring to the new angle, while
  knob-driven moves stay instant snaps so the knob feels tied to the handle.
- **Standby:** after 5 minutes without knob input (configurable) the panel backlight dims; any
  input wakes it. The dim/active brightness levels can be absolute values, or carried by number
  entities of the device itself — sliders in Home Assistant that the panel follows locally (they
  work with HA disconnected and in mock mode too).
- **Ambient LEDs** (optional `ambient_light:`): an addressable LED ring breathes (or spins, or
  whatever effect you pick) in your heating color while the climate is heating and in your
  cooling color while it is cooling, and stays off otherwise.
- **Mock mode** (`mock: true`) simulates HA locally, so the whole UI can be exercised on the panel
  with no server at all — handy while wiring and testing.

The UI is built on ESPHome's `lvgl:` component with a custom registered widget type, so it
participates in normal LVGL layouts and theming. It is **size-agnostic** — the dial scales to the
widget's box — and is transport-agnostic (any LVGL-driven display works). The reference hardware is
the [Elecrow CrowPanel 2.1" HMI](https://github.com/Elecrow-RD/CrowPanel-2.1inch-HMI-ESP32-Rotary-Display-480-480-IPS-Round-Touch-Knob-Screen)
(ESP32-S3, 480×480 round IPS, rotary encoder + knob press); the vendor's ESPHome examples drive the
board plumbing in [example-elecrow-crowpanels-2.1.yaml](example-elecrow-crowpanels-2.1.yaml).
The scaling is also verified on the smaller
[CrowPanel 1.46" HMI](https://github.com/Elecrow-RD/CrowPanel-1.46inch-HMI-ESP32-Rotary-Display)
(360×360 round, SPI `mipi_spi` panel) — its own reference config is
[example-elecrow-crowpanels-1.46.yaml](example-elecrow-crowpanels-1.46.yaml).

## Requirements

| | |
| --- | --- |
| **ESPHome** | **2026.9.0 – 2026.11.1** (the tested, supported line; see [Version support](#version-support)) |
| **Home Assistant** | with the device added as an ESPHome integration entry — no MQTT |
| **Panel** | any LVGL-driven `display:`; 480-class panels need **PSRAM** (the widget bakes its background images there, ~0.9 MB live at 480×480) |
| **Inputs (optional)** | a `rotary_encoder` sensor and a press `binary_sensor` for the remote-control side; the display works without them |

## Setup

### 1. Start from the example config

[example-elecrow-crowpanels-2.1.yaml](example-elecrow-crowpanels-2.1.yaml) is a complete,
validated config for the reference CrowPanel 2.1"
HMI — fonts, board plumbing (ST7701S display init, PCF8574 panel control, encoder pins) and a
fully commented widget block; [example-elecrow-crowpanels-1.46.yaml](example-elecrow-crowpanels-1.46.yaml)
is its validated sibling for
the CrowPanel 1.46" HMI (SPI `mipi_spi` display, direct-GPIO power rails, ×0.75 fonts). Set your
WiFi credentials (or switch to `!secret`), pick the fallback-hotspot
password, and point `entity_id` at your climate entity. For other boards: keep the
`climate_display` widget block and the `api:`/`lvgl:` parts, and adapt the display/input plumbing
to your panel.

The two config pieces that are easy to miss:

- A **bare `climate_display:` section** at the top level — importing the component module is what
  registers the LVGL widget type. Without it you'll get `Unknown widget type: climate_display`.
- `api:` with **`homeassistant_states: true`** (read) and **`homeassistant_services: true`**
  (write). ESPHome only auto-enables these when using the built-in HA entity platforms, which
  don't cover climate attributes.

The component comes from this repo via `external_components`:

```yaml
external_components:
  - source:
      type: git
      url: https://github.com/avirakesh/esphome-climate-display
      ref: main
    components: [climate_display]
```

### 2. Wire the knob (reference board)

On the CrowPanel the encoder is A/B on GPIO42/GPIO4 and the press switch hangs off the PCF8574
expander (P5). Two verified gotchas, already applied in the 2.1" example config: read the pins **swapped**
(A=GPIO4, B=GPIO42) so clockwise increases the count, and set **`resolution: 2`** — the knob has
two felt detents per electrical cycle. Details:
[troubleshooting/encoder-wiring.md](troubleshooting/encoder-wiring.md).

### 3. Flash, then connect it to Home Assistant

Flash with `esphome run` (or the Device Builder). Then in HA:

1. The device should appear under **Settings → Devices & Services → ESPHome** (discovered via
   zeroconf); add it.
2. On the integration entry, check **"Allow the device to perform Home Assistant actions"** —
   state subscriptions work without it, but the controls do nothing until it's on.

That's the whole handshake: HA pushes the initial state on connect and every change afterwards,
and control actions round-trip through the same subscription.

### 4. Test without HA first (optional but handy)

Set `mock: true` on the widget: the panel simulates a climate entity locally (a wandering current
temperature, mode/fan/setpoint changes applied synchronously), so you can verify mounting, fonts,
encoder direction and the standby cycle with nothing connected.

## Widget configuration reference

```yaml
lvgl:
  pages:
    - id: main_page
      bg_color: 0x161616   # de-chrome the page or a light band frames the panel
      border_width: 0
      pad_all: 0
      widgets:
        - climate_display:
            width: 100%          # required (with height): the dial scales to this box
            height: 100%
            entity_id: climate.living_room_ac
            encoder: knob             # optional: a rotary_encoder sensor
            press_button: knob_press  # optional: a binary_sensor
            backlight: display_backlight  # optional: a light to dim in standby
            font: roboto_98         # center-stack fonts (all optional; see below)
            font_decimal: roboto_40
            font_unit: roboto_32
            font_text: roboto_27
            font_chip: roboto_20
            font_mode_icon: mode_icons  # Material Symbols font: mode card shows icons
            # step: 0.5             # setpoint step per detent
            # min_temperature: 10   # dial range fallback (the entity's
            # max_temperature: 30   # min_temp/max_temp pushes override)
            # hvac_modes: [off, heat, cool]  # startup fallback (the entity's
            #                                 # hvac_modes attribute takes over)
            # fan_modes: []         # fan-control fallback (empty: hidden until
            #                       # the entity exposes fan modes)
            # rotation: 0           # tilt compensation, signed degrees
            #                       # (clockwise +) - see the notes
            # standby_timeout: 5min # 0s disables standby
            # standby_brightness: 51   # 0-255 int
            # active_brightness: 255   # unset = leave the light alone
            #                          # outside standby
            # *_brightness_number options (below) put the levels on this
            # device's number entities instead - sliders in HA, followed
            # locally (mock mode and HA-down included).
            # active_brightness_number: display_active_level
            # standby_brightness_number: display_standby_level
            # ambient_light: ambient_ring  # a light for the action LEDs
            # ambient_effect: pulse   # cue effect by name (any the light defines)
            # ambient_heat_color: 0xFF4D1A  # action colors: CSS name or 0xRRGGBB
            # ambient_cool_color: 0x1A8CFF
            # ambient_brightness: 128  # 0-255 int (unset: the light's own level)
            # ambient_brightness_number: ambient_ring_level  # or a number entity
            # mock: true            # local HA simulation (panel testing)
```

Notes:

- **Sizes:** an explicit `width`/`height` is required (config validation rejects a size-less
  widget, which would fall back to LVGL's 100×50). `100%`/`100%` is the full-panel dial; a px size
  makes a sub-panel dial. A non-square box in-scribes the dial.
- **Fonts pair with size.** The five center-stack fonts are compile-time sizes tuned for the 480 px
  design. If you scale the widget (or use a different panel), scale the font `size:`s with it
  (≈ ×0.75 for 360 on 480 — verified on the CrowPanel 1.46") — or the center stack won't fit. When
  something overflows, the device logs a `text does not fit …` warning naming what to scale.
- **Tilt compensation** (`rotation`): if the LCD sits slightly rotated in its bezel (common on round
  modules), the UI reads a few degrees tilted on the glass even though the framebuffer renders
  straight. `rotation` pre-rotates the whole dial in the framebuffer to cancel it: signed degrees,
  clockwise positive (a counter-clockwise-tilted glass takes a positive value), default 0. Tune it
  by eye on your panel — it is a property of the physical unit, not the board model. Details:
  [troubleshooting/display-appears-rotated.md](troubleshooting/display-appears-rotated.md).
- **Brightness levels** (`active_brightness`/`standby_brightness`) are an absolute 0–255 integer.
  To adjust them live, bind the device's own number entities with `active_brightness_number` /
  `standby_brightness_number` — declare them as `platform: template` numbers (0–255, `restore_value:
  true`): Home Assistant shows a slider for each, automations can set them, and the panel follows
  them locally, so this works with HA disconnected and in mock mode too. A bound number owns its
  level from its first publish; out-of-range values clamp. The standby level is always capped at
  the active one.
- **Ambient LEDs** (`ambient_light`): any light entity — e.g. an `esp32_rmt_led_strip` WS2812
  ring. The panel drives color and effect from the HVAC action: heating color while heating,
  cooling color while cooling, off otherwise. `ambient_effect` picks the effect by name
  (default `pulse`, ESPHome's built-in breathing look; an `addressable_lambda` like a rotating
  dark pixel "spin" works too, keeping the action tint). `ambient_heat_color` /
  `ambient_cool_color` set the two colors (CSS name or `0xRRGGBB`; defaults orange/red
  `0xFF4D1A` and blue `0x1A8CFF`); `ambient_brightness` sets the 0–255 level (unset: the
  light's own level stands) or `ambient_brightness_number` binds one of the device's number
  entities, like the backlight levels. The effect rides on top of that level — `pulse`'s
  breath is an envelope over it. On the CrowPanel 1.46" the ring's power sits behind a
  GPIO17 gate that must come up only after panel init — the example config drives it.

## Using the knob

The encoder and the button drive one selection state machine:

- **Rotate** (idle): highlights the first control — setpoint handle(s) first, then the mode card,
  then the fan card. **Rotate** (highlighted): cycles the highlight. **Press**: selects the
  highlighted control.
- **Rotate** (selected): adjusts the value — one step per detent, each committed immediately and
  shown optimistically until HA confirms.
- **Press**: returns to highlight mode (your dialed-in value stays shown until HA confirms it).
- **Setpoint changes from Home Assistant** (moved in the app, or by another controller) animate:
  the setpoint handle and its colored zone arc glide along the ring to the new angle. Knob-driven
  moves snap instantly, so turning always tracks the handle directly.
- After **30 s** without input the selection clears; after **5 min** (default) the panel dims to
  standby and any input wakes it.

Setpoint controls only appear where HA allows them: one handle in `heat`/`cool`, the low/high pair
in `heat_cool`, and none in the setpoint-less modes (`auto`, `dry`, `fan_only`, `off`).

## Common issues

The [troubleshooting/](troubleshooting/) directory documents every field-verified gotcha
(symptom → root cause → fix). The ones users hit first:

| Symptom | Cause / fix |
| --- | --- |
| `Unknown widget type: climate_display` | Missing bare `climate_display:` top-level section. → [entry](troubleshooting/external-components-local-path.md) |
| Red "HA offline" pill despite good WiFi | The pill tracks the native-API *client*: the device was never added to HA's ESPHome integration. → [entry](troubleshooting/ha-offline-despite-wifi.md) |
| Mode/fan/setpoint changes do nothing | "Allow the device to perform Home Assistant actions" not checked, or `homeassistant_services: true` missing |
| Dial clipped or off-center | Widget used without explicit `width`/`height`. → [entry](troubleshooting/widget-sizing.md) |
| A light band frames the screen edge | The LVGL page keeps its default light-theme chrome — set `bg_color: 0x161616`, `border_width: 0`, `pad_all: 0`. → [entry](troubleshooting/light-band-at-panel-edges.md) |
| Clockwise decreases the value, or the target moves every other detent | Encoder A/B pins need swapping; knob has 2 detents per cycle → `resolution: 2`. → [entry](troubleshooting/encoder-wiring.md) |
| A freshly pushed option reads as "invalid option" | Git external components refetch only after `refresh` (default 1 d) — delete the clone under `.esphome/external_components/` or set `refresh: 0s`. → [entry](troubleshooting/stale-git-external-component.md) |
| Text/icons overlap or overflow the dial | Font sizes didn't scale with the widget — the device logs `text does not fit …`. |
| Whole UI shifted up on the glass (screenshot looks centered) | ST7701S init must match the vendor's command-for-command, including the page-10h timing registers. → [entry](troubleshooting/image-shifted-up-on-panel.md) |

## Version support

The component rides on ESPHome's private LVGL-widget machinery, so it declares a tested support
line: **ESPHome 2026.9.0 – 2026.11.1** (declared in `components/climate_display/lvgl_compat.py`).
Policy is to stay on the latest ESPHome release: each new release is certified (full compile plus
an on-device screenshot diff) and the line extended. Pin your ESPHome version inside that range;
all of ESPHome's LVGL internals surface is aggregated in two files — `lvgl_compat.py` (config
side) and `lvgl_compat.h` (firmware side) — which are the only places an ESPHome bump can break.
Background reading: [docs/esphome-internals-dependencies.md](docs/esphome-internals-dependencies.md).

## Development

The repo doubles as its own dev environment (details in [AGENTS.md](AGENTS.md)):

```sh
# host tests for the pure view model / geometry (no firmware toolchain needed)
clang++ -std=c++17 -I components/climate_display tests/view_model_test.cpp \
    components/climate_display/view_model.cpp -o /tmp/view_model_test && /tmp/view_model_test

# config validation / firmware build (local Python env, see AGENTS.md)
.venv/bin/esphome config  config/test.yaml
.venv/bin/esphome compile config/test.yaml
```

For development screenshots without a camera, `screenshot_after: <seconds>` +
[tools/screenshot.py](tools/screenshot.py) snapshot the panel over USB-JTAG and decode it to PNG
on the host.

## License

MIT — see [LICENSE](LICENSE).
