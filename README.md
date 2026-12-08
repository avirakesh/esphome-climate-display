# Climate Display

**A small round thermostat for the air conditioning Home Assistant already controls.**

> [!IMPORTANT]
> **Vibe-coded project.** This project was wholly written using AI. I have no experience
> with LVGL and only slightly more with ESPHome. Use this component in a mission
> critical location at your own peril. For example, do _not_ make this the only interface
> for your partner to set the room temperature; I accept no responsibility for domestic
> arguments stemming from dysfunctional climate displays.
>
> Do file Github Issues if you run into any!

This [ESPHome external component](https://esphome.io/components/external_components/) turns a
little ESP32 panel — ideally a round one with a rotary knob — into a dial that shows what the
climate is doing, and lets the knob act as its remote. Whatever climate entity lives in Home
Assistant — an AC, a heat pump, an IR-controlled heater — gets drawn as a round,
Material-3-style dial. Adding it is a config change and nothing more: the widget drops into any
ESPHome config that has an LVGL display, with no firmware code to write.

Home Assistant stays the brain of the setup. The panel keeps no climate entity of its own; it
simply watches one over the **ESPHome native API**, and Home Assistant sends every change the
moment it happens. Here is the dial in the middle of a heat:

![The dial while heating: action label, large current temperature, low/high target pair, delta highlight arc, mode and fan cards, red state glow](docs/images/thermostat-heatcool-heating.png)

*Snapped straight off a bench panel with [tools/screenshot.py](tools/screenshot.py), the
dev tool described under [Development](#development) below. The room sits at 21.0 °C, two
degrees below the 23.0 · 24.5 `heat_cool` band, so the unit is heating: the red glow sits
behind the center stack, and a bright delta segment lights the ring between the white pip
and the low handle — how far off target, in one look. The mode card carries the flame +
snowflake pair and the fan card reads Auto.*

![The reference panel mounted on the wall: idle in heat_cool mode, 22.9 °C, the 23.0 · 24.5
target pair between the red and blue handles, dual-mode and Auto fan
cards](docs/images/demo.jpg)

*The same dial in the field — the 2.1" reference panel on the wall,
idle in `heat_cool` mode: the low/high target pair sits between the red and blue handles, and
the mode card shows the heat+cool pair.*

## What it does

- **Reads the room at a glance** — current and target temperature (a low/high pair in
  `heat_cool` mode), the HVAC mode, the fan mode when the entity has one, and what the system
  is doing right now.
- **Glows with the action** — while heating, the middle of the dial washes red; cooling turns it
  blue, drying amber, a plain fan light grey. Idle and off stay dark. And if Home Assistant
  becomes unreachable, a red "HA offline" pill appears so the frozen display is never a mystery.
- **Answers the knob** — with a rotary encoder and a press button wired up, the knob selects
  modes, fan modes and setpoints. Each click goes straight to Home Assistant; the panel shows
  the new value instantly, and the confirmation follows about a second later.
- **Shows the gap at a glance** — a bright arc lights the zone arc between the target and the room's
  current temperature, in the zone's own color only brighter — heat red when the room sits below
  the target, cool blue when above it. The distance you're off by, in one look. It shows only
  where there's a colored arc to light: below the setpoint in `heat`, above it in `cool`, outside
  the low/high comfort band in `heat_cool`.
- **Rides changes it didn't ask for** — a setpoint moved in the Home Assistant app (or by
  another controller) arrives as an animation: the handle glides along the ring to its new
  spot. Moves made at the knob snap instantly instead, so the dial always feels tied to the
  hand.
- **Sleeps when the room does** — the backlight dims after 5 minutes without knob input
  (adjustable, or switchable off), and any touch of the knob wakes it. Active and standby
  brightness are both configurable, as fixed values or as number entities adjustable live from
  Home Assistant.
- **Lights up the room** (optional `ambient_light:`) — an addressable LED ring breathes the
  heating color while the AC heats and the cooling color while it cools, and stays off the rest
  of the time. A spin, or any effect the light defines, can take the place of the breathing.
- **Works with nothing connected** (`mock: true`) — the panel invents a climate entity of its
  own, so the whole interface is testable on the bench: handy for checking mounting, fonts,
  encoder direction and the standby cycle before anything is wired to Home Assistant.

The widget sits inside ESPHome's `lvgl:` component just like a built-in widget, so normal LVGL
layouts and themes keep working. It is also **size-agnostic**: the dial scales to whatever box
it lands in, on any LVGL-driven display.

## Reference hardware

Two boards are fully validated end to end, each with a complete, commented example config:

- [Elecrow CrowPanel 2.1" HMI](https://github.com/Elecrow-RD/CrowPanel-2.1inch-HMI-ESP32-Rotary-Display-480-480-IPS-Round-Touch-Knob-Screen)
  — ESP32-S3, 480×480 round IPS, rotary encoder with a press knob. The board plumbing follows
  the vendor's own ESPHome examples:
  [example-elecrow-crowpanels-2.1.yaml](example-elecrow-crowpanels-2.1.yaml).
- [CrowPanel 1.46" HMI](https://github.com/Elecrow-RD/CrowPanel-1.46inch-HMI-ESP32-Rotary-Display)
  — 360×360 round, SPI display, plus the board's built-in WS2812 LED ring:
  [example-elecrow-crowpanels-1.46.yaml](example-elecrow-crowpanels-1.46.yaml).

Any other board works too, as long as ESPHome drives its display through `display:` + `lvgl:` —
keep the widget block and the `api:` part, and adapt the panel and input plumbing.

## Requirements

| | |
| --- | --- |
| **ESPHome** | **2026.9.0 – 2026.11.2** — the tested, supported line (see [Version support](#version-support)) |
| **Home Assistant** | the device added as an ESPHome integration entry — no MQTT involved |
| **Network** | `wifi:` (or `ethernet:`) |
| **Panel** | any LVGL-driven `display:`. The reference panels enable **PSRAM** (`psram: mode: octal`): the widget keeps its pre-rendered background images there — roughly 0.9 MB at 480×480, ~0.5 MB at 360×360 |
| **Inputs (optional)** | a `rotary_encoder` sensor and a press `binary_sensor` for the remote-control side; the display renders happily without them |

## Getting started

### 1. Start from an example config

The two example configs are complete and validated — board plumbing, fonts, and a fully
commented widget block. Pick the one matching the panel, then change three things: the WiFi
credentials (`!secret` also works), the fallback-hotspot password, and the `entity_id` of the
climate entity to show.

The component comes from this repo via `external_components`:

```yaml
external_components:
  - source:
      type: git
      url: https://github.com/avirakesh/esphome-climate-display
      ref: main
    components: [climate_display]
```

Three config details are easy to miss:

- A **bare `climate_display:` section** at the top level. ESPHome only loads (and with it
  registers the widget type) when the component's name appears as a top-level key — so this
  empty section is required. Without it, the build stops with
  `Unknown widget type: climate_display`.
- `api:` needs **`homeassistant_states: true`** (for the panel's state subscriptions) and
  **`homeassistant_services: true`** (for the control actions). ESPHome enables these on its
  own only for the built-in HA entity platforms, which don't cover climate attributes.
- The `display:` platform wants **`auto_clear_enabled: false`** and **`update_interval: never`**
  (as the ESPHome LVGL docs advise): LVGL does all the drawing, and a display that clears or
  refreshes on its own only fights it.

### 2. Wire the knob (reference board)

On the CrowPanel the encoder sits on GPIO42/GPIO4 and the press switch arrives through the
PCF8574 expander (P5). Two details that were verified the hard way, already applied in the 2.1"
example config:

- The A/B pins read **swapped** (A=GPIO4, B=GPIO42) — that's what makes a clockwise turn mean
  "up".
- **`resolution: 2`** — the knob has two felt detents per electrical cycle.

Full story: [troubleshooting/encoder-wiring.md](troubleshooting/encoder-wiring.md).

### 3. Flash

Flash with `esphome run`, or through the Device Builder app.

### 4. Bench-test with mock mode (optional)

Set `mock: true` on the widget and the panel makes up a climate entity: the current temperature
wanders on its own, and every mode, fan and setpoint change applies immediately. Nothing else
needs to be connected, which makes this the easy way to check the whole UI before wiring
anything to Home Assistant.

One caveat: in mock mode nothing is pushed from Home Assistant, so the configured `hvac_modes`
and `fan_modes` lists are the only source of those controls — add `heat_cool` or fan modes to
them to see the range handles and the fan card.

### 5. Connect it to Home Assistant

In Home Assistant:

1. The device should show up under **Settings → Devices & Services → ESPHome** (found by
   itself via zeroconf); add it.
2. On the integration entry, tick **"Allow the device to perform Home Assistant actions"**.
   Watching state works without this checkbox; the controls do nothing until it's on.

That's the whole setup. From the moment they connect, Home Assistant sends the panel its current
state and every change after that, and the panel's own commands ride the same wire.

## Widget options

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
            # pixel_shift_interval: 0s  # burn-in protection (opt-in): the dial
            #                       # nudges 2 px every interval so static
            #                       # content never ghosts into the panel
            #                       # (the widget insets its own box for it)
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

A few notes on the options:

- **Sizes.** An explicit `width` and `height` are required: left off, LVGL shrinks the widget
  to its 100×50 default and clips the dial, so config validation rejects a size-less widget up
  front. `100%`/`100%` fills the panel, a pixel size makes a smaller dial, and in a non-square
  box the dial fits the shorter side.
- **Fonts scale with the dial.** The five center-stack fonts and the optional icon font are
  compile-time sizes, tuned for the 480 px design. Their `size:` values need to shrink along
  with the widget (about 0.75× for a 360 px dial, verified on the CrowPanel 1.46"), or the
  center stack won't fit. Every font is optional — omitted ones fall back to LVGL's default.
  Overflow announces itself: the device logs a `text does not fit …` warning naming what to
  scale, icon font included.
- **Tilt compensation** (`rotation`). On round modules the glass sometimes sits a few degrees
  crooked in its bezel: the image sent to the panel is straight, but on the glass it looks
  tilted. `rotation` pre-rotates the dial the other way to cancel that — degrees, clockwise
  positive, default 0. It's best tuned by eye on the finished panel, since every unit sits a
  little differently in its bezel.
  Details: [troubleshooting/display-appears-rotated.md](troubleshooting/display-appears-rotated.md).
- **Burn-in protection** (`pixel_shift_interval`, opt-in). A dial frozen on screen for hours starts
  ghosting into the LCD — faint stripes and a copy of the digits on every later boot. Setting
  `pixel_shift_interval` makes the widget nudge the whole dial 2 px every interval, so no part of
  the drawing ever sits still; the nudge is invisible in practice and works alongside `rotation`.
  It is off by default (`0s`); when you enable it on a full-panel widget, the component insets the
  box a few px by itself — a shift against a panel-flush edge would otherwise leave thin stale
  lines near the rim. One honest limit: this defends against LCD image
  retention, which usually fades on its own; actual OLED burn-in is permanent, and no nudge
  undoes it. Standby dimming helps as well, so a display untouched for days wants a lower
  standby brightness. And if retention has already happened, a full-screen
  color cycle at max backlight has brought panels back.
  Details, including exactly what the nudge does and does not defend against:
  [troubleshooting/ghost-image-after-long-static-display.md](troubleshooting/ghost-image-after-long-static-display.md);
  the rim-line caveat: [troubleshooting/pixel-shift-shows-thin-edge-lines.md](troubleshooting/pixel-shift-shows-thin-edge-lines.md).
- **Brightness levels** (`active_brightness` / `standby_brightness`). Plain numbers, 0–255, and
  standby can never outshine active: config validation rejects a static pair the wrong way
  round, and at runtime a standby slider simply caps at the active level. The levels can also
  be live-adjustable: `active_brightness_number` / `standby_brightness_number` bind number
  entities of the device itself (`platform: template`, 0–255, `restore_value: true`). Home
  Assistant renders a slider per entity, but the panel reads them locally — the levels keep
  working even when Home Assistant is down. Once a bound number publishes a value it owns that
  level, and out-of-range values clamp.
- **Ambient LEDs** (`ambient_light`). Any light entity works — e.g. a WS2812 ring on an
  `esp32_rmt_led_strip`. The panel picks the color and effect from the HVAC action: the heating
  color while heating, the cooling color while cooling, off otherwise.
  - `ambient_effect` picks the effect by name. The default is `pulse`, ESPHome's built-in
    breathing look; an `addressable_lambda` (say, a rotating dark pixel "spin") works too and
    keeps the action's tint.
  - `ambient_heat_color` / `ambient_cool_color` set the two colors — a CSS name or `0xRRGGBB`
    (defaults: orange/red `0xFF4D1A`, blue `0x1A8CFF`).
  - `ambient_brightness` sets the overall 0–255 level; left unset, the ring keeps whatever
    level it already has. For live control, `ambient_brightness_number` binds one of the
    device's own number entities, like the backlight levels. The effect's own animation rides
    on top of this level — `pulse` keeps breathing, just dimmer.
  - On the CrowPanel 1.46", the ring's power sits behind a GPIO17 gate that must switch on only
    after the panel finishes initializing; the example config handles it.

## Turning the knob

The knob and its button work through one small cycle — highlight, select, adjust:

- **Rotate** while nothing is selected: highlights the first control — the setpoint handle(s)
  first, then the mode card, then the fan card.
- **Rotate** while a control is highlighted: cycles the highlight along.
- **Press**: selects the highlighted control.
- **Rotate** while a control is selected: changes its value, one step per click (detent). Each
  step goes to Home Assistant at once and shows on the panel right away, well before the
  confirmation arrives.
- **Press again**: back to highlight mode; a dialed-in value stays put while Home Assistant
  catches up.
- The selection clears after **30 seconds** without input. After **5 minutes** (default) the
  panel dims to standby, and any input wakes it — the waking turn or press only wakes; it never
  moves the highlight or selects.

Setpoint moves coming *from* Home Assistant are the animated ones: handle, colored zone arc and the
delta highlight glide along the ring to the new angle together. Moves made at the knob snap
instantly, so turning always tracks the handle directly.

Setpoint controls appear only where Home Assistant allows them: one handle in `heat`/`cool`, the
low/high pair in `heat_cool`, and none in the setpoint-less modes (`auto`, `dry`, `fan_only`,
`off`).

## When something goes wrong

The [troubleshooting/](troubleshooting/) directory documents every gotcha found on real
hardware, each as symptom → root cause → fix. The ones people hit first:

| Symptom | Cause / fix |
| --- | --- |
| `Unknown widget type: climate_display` | The bare `climate_display:` top-level section is missing. → [entry](troubleshooting/external-components-local-path.md) |
| Red "HA offline" pill despite good WiFi | The pill follows the native-API *client* connection: the device was never added to Home Assistant's ESPHome integration. → [entry](troubleshooting/ha-offline-despite-wifi.md) |
| Mode/fan/setpoint changes do nothing | "Allow the device to perform Home Assistant actions" isn't checked, or `homeassistant_services: true` is missing from the `api:` section |
| Dial clipped or off-center | The widget was used without an explicit `width`/`height`. → [entry](troubleshooting/widget-sizing.md) |
| A light band frames the screen edge | The LVGL page keeps its default light-theme chrome — set `bg_color: 0x161616`, `border_width: 0`, `pad_all: 0`. → [entry](troubleshooting/light-band-at-panel-edges.md) |
| Thin light lines inside the display near the rim, jumping position periodically | The burn-in wiggle (`pixel_shift_interval:`) with a widget box flush with the panel edge — the widget insets its own box when the wiggle is enabled. → [entry](troubleshooting/pixel-shift-shows-thin-edge-lines.md) |
| Clockwise decreases the value, or the target moves only every other detent | The encoder A/B pins need swapping; and the knob has 2 detents per cycle, so `resolution: 2`. → [entry](troubleshooting/encoder-wiring.md) |
| A freshly pushed option reads as "invalid option" | Git external components refetch only after `refresh` (default 1 d) — delete the clone under `.esphome/external_components/` or set `refresh: 0s`. → [entry](troubleshooting/stale-git-external-component.md) |
| Text or icons overlap or overflow the dial | The font sizes didn't scale with the widget — the device logs `text does not fit …`. |
| Whole UI shifted up on the glass (a screenshot looks centered) | The ST7701S init must match the vendor's command-for-command, including the page-10h timing registers. → [entry](troubleshooting/image-shifted-up-on-panel.md) |

## Version support

The widget builds on ESPHome's internal LVGL machinery, so rather than a vague "probably
works" it declares a tested support line: **ESPHome 2026.9.0 – 2026.11.2** (declared in
`components/climate_display/lvgl_compat.py`). The line tracks the latest release: when a new
one lands it gets a full compile plus a pixel-for-pixel screenshot comparison on the reference
panel, and once that passes the line extends. An ESPHome version pinned inside the tested range
is the supported setup.

Everything that touches those internals is collected in two files — `lvgl_compat.py` (config
side) and `lvgl_compat.h` (firmware side) — the only places an ESPHome upgrade can break.
Background reading: [docs/esphome-internals-dependencies.md](docs/esphome-internals-dependencies.md).

## Development

The repo doubles as its own dev environment (details in [AGENTS.md](AGENTS.md)):

```sh
# host tests for the pure view model / geometry (no firmware toolchain needed)
clang++ -std=c++17 -I components/climate_display tests/view_model_test.cpp \
    components/climate_display/view_model.cpp -o /tmp/view_model_test && /tmp/view_model_test

# config validation / firmware build of a checked-in example config
# (local Python env, see AGENTS.md; a `config/` scratch dir of local test
# configs is gitignored, so build an example config or copy one there.
# Examples pull the component from git - for local edits, copy one to
# config/ and switch its source to `type: local`, `path: ../components`)
.venv/bin/esphome config  example-elecrow-crowpanels-1.46.yaml
.venv/bin/esphome compile example-elecrow-crowpanels-1.46.yaml
```

For a screenshot without pointing a camera at the panel, set `screenshot_after: <seconds>` on
the widget: the device snapshots its own screen, and
[tools/screenshot.py](tools/screenshot.py) reads the pixels over USB-JTAG and writes a PNG on
the host. The dial screenshot at the top of this README was made that way, in mock mode — the
panel's simulated climate entity puts realistic, repeatable content on screen with no Home
Assistant involved, which is exactly what makes cross-build pixel comparisons meaningful. (The
second image is an ordinary camera photo of the panel on the wall.)

## License

MIT — see [LICENSE](LICENSE).
