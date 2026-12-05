# Climate Display

An [ESPHome external component](https://esphome.io/components/external_components/) that shows the
state of a Home Assistant climate entity on an ESP32 LVGL panel — and turns a rotary knob into a
remote for it. Drop it into any ESPHome config with an LVGL display — no custom firmware code.

The climate entity lives in Home Assistant — natively, or on another ESPHome node such as an
`ir_climate` AC controller. The display device does not host a climate entity of its own: it
subscribes to the entity's state and attributes over the **ESPHome native API**, so Home Assistant
pushes every change and nothing is polled. The panel renders the entity as a Material-3-style
radial thermostat:

![The dial while heating: action label, large current temperature, target, mode and fan cards, red state glow](docs/images/thermostat-heat.png)

*Captured off the reference CrowPanel (mock mode) over USB-JTAG with
[tools/screenshot.py](tools/screenshot.py). The shot shows the HVAC action ("Heating") over the
panel's red center glow, the current temperature (22.4 °C) and target (24.0), the setpoint handle
and current-temperature pip on the ring, and the mode/fan cards.*

- **What it shows:** the current and target temperature (a low/high range in `heat_cool`), the
  HVAC mode, the fan mode when the entity exposes one, and the current HVAC action. A **state
  glow** washes the dial's center: red while heating, blue while cooling, amber while drying,
  light grey while the fan blows. If
  Home Assistant is unreachable, a red "HA offline" pill appears.
- **Control:** with a rotary encoder and a press button wired up, the knob selects the mode, the
  fan mode and the setpoints, and adjusts them.
  - Each detent commits immediately — one Home Assistant service call per detent — and the new
    value shows right away. The panel keeps it displayed until Home Assistant's confirmed push
    lands about a second later.
  - Setpoint changes pushed *from* Home Assistant (moved in the app, or by another controller)
    animate — the setpoint handle glides along the ring to its new angle — while knob-driven
    moves stay instant snaps.
- **Standby:** after 5 minutes without knob input (configurable), the panel backlight dims; any
  input wakes it. The standby and active brightness levels can be absolute values, or number
  entities of the device itself, adjustable live from Home Assistant.
- **Ambient LEDs** (optional `ambient_light:`): an addressable LED ring breathes — or spins, or
  plays any effect the light defines — in your heating color while the climate heats, in your
  cooling color while it cools, and stays off otherwise.
- **Mock mode** (`mock: true`) simulates Home Assistant locally, so the whole UI can be exercised
  on the panel with no server at all — handy while wiring and testing.

The UI is built on ESPHome's `lvgl:` component as a registered custom widget type, so it takes
part in normal LVGL layouts and theming. It is **size-agnostic** — the dial scales to the widget's
box — and works with any LVGL-driven display.

Reference hardware, each with a complete, validated example config:

- [Elecrow CrowPanel 2.1" HMI](https://github.com/Elecrow-RD/CrowPanel-2.1inch-HMI-ESP32-Rotary-Display-480-480-IPS-Round-Touch-Knob-Screen)
  — ESP32-S3, 480×480 round IPS, rotary encoder + knob press. The board plumbing follows the
  vendor's ESPHome examples: [example-elecrow-crowpanels-2.1.yaml](example-elecrow-crowpanels-2.1.yaml).
- [CrowPanel 1.46" HMI](https://github.com/Elecrow-RD/CrowPanel-1.46inch-HMI-ESP32-Rotary-Display)
  — 360×360 round, SPI `mipi_spi` panel, plus the board's ambient WS2812 LED ring:
  [example-elecrow-crowpanels-1.46.yaml](example-elecrow-crowpanels-1.46.yaml).

## Requirements

| | |
| --- | --- |
| **ESPHome** | **2026.9.0 – 2026.11.1** — the tested, supported line (see [Version support](#version-support)) |
| **Home Assistant** | the device added as an ESPHome integration entry — no MQTT |
| **Network** | `wifi:` (or `ethernet:`) |
| **Panel** | any LVGL-driven `display:`. The reference panels enable **PSRAM** (`psram: mode: octal`): the widget pre-renders its background images there — about 0.9 MB live at 480×480, ~0.5 MB at 360×360 |
| **Inputs (optional)** | a `rotary_encoder` sensor and a press `binary_sensor` for the remote-control side; the display works without them |

## Setup

### 1. Start from the example config

The two example configs are complete and validated end to end — board plumbing, fonts and a
fully commented widget block:

- [example-elecrow-crowpanels-2.1.yaml](example-elecrow-crowpanels-2.1.yaml) — the reference
  CrowPanel 2.1" HMI (ST7701S display init, PCF8574 panel control, encoder pins).
- [example-elecrow-crowpanels-1.46.yaml](example-elecrow-crowpanels-1.46.yaml) — its sibling for
  the CrowPanel 1.46" HMI (SPI `mipi_spi` display, direct-GPIO power rails, 0.75× fonts).

Set your WiFi credentials (or switch to `!secret`), choose the fallback-hotspot password, and
point `entity_id` at your climate entity. For other boards, keep the `climate_display` widget
block and the `api:`/`lvgl:` parts, and adapt the display and input plumbing to your panel.

Three config details are easy to miss:

- A **bare `climate_display:` section** at the top level. Importing the component module is what
  registers the LVGL widget type; without it, the build fails with
  `Unknown widget type: climate_display`.
- `api:` with **`homeassistant_states: true`** (for the state subscriptions) and
  **`homeassistant_services: true`** (for the control actions). ESPHome enables these
  automatically only for the built-in HA entity platforms, which do not cover climate attributes.
- The `display:` platform needs **`auto_clear_enabled: false`** and **`update_interval: never`**
  (per the ESPHome LVGL docs): LVGL drives all drawing, and a display that clears or refreshes
  on its own fights it.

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

On the CrowPanel the encoder sits on GPIO42/GPIO4 and the press switch hangs off the PCF8574
expander (P5). Two gotchas verified on hardware, already applied in the 2.1" example config:

- Read the A/B pins **swapped** (A=GPIO4, B=GPIO42) — that is the order in which clockwise turns
  increase the value.
- Set **`resolution: 2`** — the knob has two felt detents per electrical cycle.

Details: [troubleshooting/encoder-wiring.md](troubleshooting/encoder-wiring.md).

### 3. Flash

Flash with `esphome run` (or the Device Builder).

### 4. Bench-test with mock mode (optional)

Set `mock: true` on the widget. The panel simulates a climate entity locally — a wandering current
temperature, with mode/fan/setpoint changes applied immediately — so you can check mounting,
fonts, encoder direction and the standby cycle with nothing connected.

One caveat: in mock mode nothing is pushed from Home Assistant, so the configured `hvac_modes`
and `fan_modes` lists are the only source of those controls — add `heat_cool` or fan modes to
them to see the range handles and the fan card.

### 5. Connect it to Home Assistant

In Home Assistant:

1. The device should appear under **Settings → Devices & Services → ESPHome** (found via
   zeroconf); add it.
2. On the integration entry, check **"Allow the device to perform Home Assistant actions"**.
   State subscriptions work without this checkbox; the controls do nothing until it is on.

That completes the handshake. Home Assistant pushes the initial state on connect and every change
afterwards, and control actions go over the same connection.

## Widget configuration reference

```yaml
lvgl:
  pages:
    - id: main_page
      bg_color: 0x161616   # match the dial background: the page starts with a light theme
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
            font: roboto_98         # center-stack fonts (optional: omit to use
            font_decimal: roboto_40 # LVGL's default font)
            font_unit: roboto_32
            font_text: roboto_27
            font_chip: roboto_20
            font_mode_icon: mode_icons  # Material Symbols font: the mode card shows icons
            # step: 0.5             # setpoint step per detent
            # min_temperature: 10   # dial range fallback (the entity's
            # max_temperature: 30   # min_temp/max_temp pushes override)
            # hvac_modes: [off, heat, cool]  # startup fallback (the entity's
            #                                 # hvac_modes attribute takes over;
            #                                 # in mock mode this list is the
            #                                 # only source)
            # fan_modes: []         # fan-control fallback (empty: hidden until
            #                       # the entity exposes fan modes)
            # rotation: 0           # tilt compensation, signed degrees
            #                       # (clockwise +) - see the notes
            # pixel_shift_interval: 1min  # burn-in protection: the dial nudges
            #                       # 2 px along a 4-step square every interval
            #                       # (0s disables); invisible at the reference
            #                       # pairing, it keeps static content from
            #                       # burning into the panel
            # standby_timeout: 5min # 0s disables standby
            # standby_brightness: 51    # 0-255 int
            # active_brightness:        # unset: the light keeps its own
            #                           # level outside standby
            # The *_brightness_number options carry the levels on this device's
            # number entities instead - HA shows a slider for each, and the
            # panel follows them locally, so they keep working with HA
            # disconnected and in mock mode.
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

- **Sizes.** An explicit `width`/`height` is required: config validation rejects a size-less
  widget, because left unset it falls back to LVGL's default 100×50 and clips the dial.
  `100%`/`100%` fills the panel; a pixel size makes a smaller dial. On a non-square box, the
  dial is inscribed in the shorter side.
- **Fonts must scale with the widget.** The five center-stack fonts and the optional icon font
  are compile-time sizes, tuned for the 480 px design. Scale their `size:` values with the
  widget (about 0.75× for a 360 px dial; verified on the CrowPanel 1.46") or the center stack
  will not fit. All are optional — omit one to use LVGL's default font. When something
  overflows, the device logs a `text does not fit …` warning naming what to scale, icon font
  included.
- **Tilt compensation** (`rotation`). On round modules the LCD sometimes sits a few degrees
  rotated in its bezel: the framebuffer renders straight, but the UI reads tilted on the glass.
  `rotation` pre-rotates the whole dial in the framebuffer to cancel that. The value is signed
  degrees, clockwise positive — a counter-clockwise-tilted glass takes a positive value — and
  defaults to 0. Tune it by eye on your own panel; every unit sits slightly differently.
  Details: [troubleshooting/display-appears-rotated.md](troubleshooting/display-appears-rotated.md).
- **Burn-in protection** (`pixel_shift_interval`). LCD cells fatigue where the same content sits for
  hours — a static dial eventually leaves visible stripes and a ghost of itself on every later boot.
  The widget therefore nudges the whole dial 2 px along a four-step square every
  `pixel_shift_interval` (default 1 min; `0s` disables). It is invisible in practice — the page
  background matches the dial's own dark color — and it composes with `rotation`.
  What it defends against, honestly: retention shows up at content edges, where
  neighboring pixels sit at very different levels — the wiggle is what stops
  those edges from sitting in one place for hours. Uniform interiors age
  invisibly. So this guards against LCD image retention, which is usually
  recoverable; it is not a guarantee against OLED-style burn-in. Keep standby
  enabled (the panel also dims to its standby level when idle, a big part of
  the defense); for long unattended static displays, consider a shorter
  interval or a lower standby brightness.
  If retention has already happened, a full-screen color-cycle at max backlight recovers the
  panel.
  Details: [troubleshooting/ghost-image-after-long-static-display.md](troubleshooting/ghost-image-after-long-static-display.md).
- **Brightness levels** (`active_brightness` / `standby_brightness`). These are absolute
  integers 0–255. A static `standby_brightness` higher than `active_brightness` is rejected at
  config validation. To adjust the levels live, bind number entities of the device itself with
  `active_brightness_number` / `standby_brightness_number` — declare them as
  `platform: template` numbers (0–255, `restore_value: true`). Home Assistant shows a slider for
  each, automations can set them, and the panel follows them locally, so they keep working with
  Home Assistant disconnected and in mock mode. A bound number takes over its level from its
  first publish, and out-of-range values clamp; the standby slider can also be moved *above*
  the active level at runtime, in which case the panel simply caps the standby level at the
  active one.
- **Ambient LEDs** (`ambient_light`). Any light entity works — e.g. an `esp32_rmt_led_strip`
  WS2812 ring. The panel drives color and effect from the HVAC action: the heating color while
  heating, the cooling color while cooling, off otherwise.
  - `ambient_effect` picks the effect by name. The default is `pulse`, ESPHome's built-in
    breathing look; an `addressable_lambda` (for example a rotating dark pixel "spin") works too
    and keeps the action tint.
  - `ambient_heat_color` / `ambient_cool_color` set the two colors — a CSS name or `0xRRGGBB`
    (defaults: orange/red `0xFF4D1A`, blue `0x1A8CFF`).
  - `ambient_brightness` sets the overall 0–255 level; if unset, the ring keeps whatever level
    it already has. For live control, `ambient_brightness_number` binds one of the device's
    number entities instead, like the backlight levels. The effect's own animation rides on top
    of this level — `pulse` keeps breathing, just dimmer.
  - On the CrowPanel 1.46", the ring's power sits behind a GPIO17 gate that must come on only
    after the panel finishes initializing; the example config handles it.

## Using the knob

The encoder and the button drive one selection state machine:

- **Rotate** (nothing selected): highlights the first control — the setpoint handle(s) first,
  then the mode card, then the fan card.
- **Rotate** (a control highlighted): cycles the highlight.
- **Press**: selects the highlighted control.
- **Rotate** (a control selected): adjusts its value — one step per detent, each committed
  immediately and shown right away until Home Assistant confirms it.
- **Press again**: returns to highlight mode; a dialed-in value stays shown until Home Assistant
  confirms it.
- After **30 seconds** without input the selection clears. After **5 minutes** (default) the
  panel dims to standby, and any input wakes it — the waking turn/press only wakes; it does not
  move the highlight or select.

Setpoint changes that come *from* Home Assistant (moved in the app, or by another controller)
animate: the setpoint handle and its colored zone arc glide along the ring to the new angle.
Knob-driven moves snap instantly, so turning always tracks the handle directly.

Setpoint controls appear only where Home Assistant allows them: one handle in `heat`/`cool`, the
low/high pair in `heat_cool`, and none in the setpoint-less modes (`auto`, `dry`, `fan_only`,
`off`).

## Common issues

The [troubleshooting/](troubleshooting/) directory documents every gotcha we
actually hit on hardware (symptom → root cause → fix). The ones users hit first:

| Symptom | Cause / fix |
| --- | --- |
| `Unknown widget type: climate_display` | Missing bare `climate_display:` top-level section. → [entry](troubleshooting/external-components-local-path.md) |
| Red "HA offline" pill despite good WiFi | The pill follows the native-API *client* connection: the device was never added to Home Assistant's ESPHome integration. → [entry](troubleshooting/ha-offline-despite-wifi.md) |
| Mode/fan/setpoint changes do nothing | "Allow the device to perform Home Assistant actions" is not checked, or `homeassistant_services: true` is missing from the `api:` section |
| Dial clipped or off-center | Widget used without explicit `width`/`height`. → [entry](troubleshooting/widget-sizing.md) |
| A light band frames the screen edge | The LVGL page keeps its default light-theme chrome — set `bg_color: 0x161616`, `border_width: 0`, `pad_all: 0`. → [entry](troubleshooting/light-band-at-panel-edges.md) |
| Clockwise decreases the value, or the target moves every other detent | Encoder A/B pins need swapping; the knob has 2 detents per cycle, so `resolution: 2`. → [entry](troubleshooting/encoder-wiring.md) |
| A freshly pushed option reads as "invalid option" | Git external components refetch only after `refresh` (default 1 d) — delete the clone under `.esphome/external_components/` or set `refresh: 0s`. → [entry](troubleshooting/stale-git-external-component.md) |
| Text/icons overlap or overflow the dial | Font sizes didn't scale with the widget — the device logs `text does not fit …`. |
| Whole UI shifted up on the glass (screenshot looks centered) | The ST7701S init must match the vendor's command-for-command, including the page-10h timing registers. → [entry](troubleshooting/image-shifted-up-on-panel.md) |

## Version support

The component builds on ESPHome's private LVGL-widget machinery, so it declares a tested support
line: **ESPHome 2026.9.0 – 2026.11.1** (declared in
`components/climate_display/lvgl_compat.py`). The policy is to stay on the latest ESPHome
release: each new release is certified with a full compile plus an on-device screenshot diff, and
the line is extended. Pin your ESPHome version inside that range.

Everything that touches ESPHome's LVGL internals is collected in two files — `lvgl_compat.py`
(config side) and `lvgl_compat.h` (firmware side) — the only places an ESPHome upgrade can
break. Background reading:
[docs/esphome-internals-dependencies.md](docs/esphome-internals-dependencies.md).

## Development

The repo doubles as its own dev environment (details in [AGENTS.md](AGENTS.md)):

```sh
# host tests for the pure view model / geometry (no firmware toolchain needed)
clang++ -std=c++17 -I components/climate_display tests/view_model_test.cpp \
    components/climate_display/view_model.cpp -o /tmp/view_model_test && /tmp/view_model_test

# config validation / firmware build (local Python env, see AGENTS.md;
# the config/ directory is gitignored - start from an example config)
.venv/bin/esphome config  config/test.yaml
.venv/bin/esphome compile config/test.yaml
```

For development screenshots without a camera, `screenshot_after: <seconds>` +
[tools/screenshot.py](tools/screenshot.py) snapshot the panel over USB-JTAG and decode it to PNG
on the host.

## License

MIT — see [LICENSE](LICENSE).
