# esphome-climate-display

An [ESPHome external component](https://esphome.io/components/external_components/) that renders the state of a
Home Assistant climate entity on an ESP32/ESP8266 display.

> **Status:** implementation in progress — the component scaffold and the CrowPanel test config are built and
> compile clean (`esphome compile`, ESP-IDF/esp32s3, against ESPHome **2026.9.1**); on-hardware testing is
> pending. This file is the working document for the project (agent-facing); a user-facing README will be
> written once the project shape is settled.

## What it is

An ESPHome device that shows the state of a Home Assistant climate entity on an LVGL panel **and acts as a
basic remote for it**. The climate entity lives in HA (natively, or on another ESPHome node, e.g. an
`ir_climate` AC controller). The device subscribes to the entity's state and attributes over the
**ESPHome native API** (HA pushes updates whenever they change) and renders current temperature, target
temperature, HVAC mode and action — so the room's climate state can be read at a glance without opening HA. Basic control is included from the start: a mode toggle and temperature up/down that
call HA climate actions, after which HA pushes the confirmed state back to the same subscriptions.

## What is needed (working notes)

### 1. Design decisions

**Decided:**

- **Entity source: HA, over the ESPHome native API.** The display device does not host a `climate` entity.
  It subscribes to the climate entity's state and attributes via
  [`CustomAPIDevice::subscribe_homeassistant_state()`](https://esphome.io/components/api/) — the documented
  hook for external components. HA pushes the initial state on connect and every change afterwards.
  No MQTT broker involved.
  - The user's `api:` section needs `homeassistant_states: true` (it is only auto-enabled when using the
    built-in `homeassistant` entity platforms, which don't cover climate attributes).
  - Subscriptions are per `(entity_id, attribute)`; the `APIServer` re-subscribes automatically on every
    (re)connect, so the component subscribes once in `setup()`.
  - Caveat: if HA itself is down, the display keeps its last value. MQTT remains a possible future
    alternative transport (e.g. when the broker is independent of HA).
- **Display: LVGL panel.** Rendering goes through ESPHome's `lvgl:` component (labels/widgets), not raw
  `display:` drawing.
- **Basic control (two-way).** The device is also a basic remote: a mode toggle (on/off/heat/cool) and
  temperature up/down. These call HA climate actions via `CustomAPIDevice::call_homeassistant_service()`
  (e.g. `climate.set_hvac_mode`, `climate.set_temperature`), gated by `homeassistant_services: true` in
  `api:`. The round trip closes itself: HA executes the action, the entity changes, and HA pushes the new
  state back to the same `subscribe_homeassistant_state()` callbacks — so the panel refreshes with the
  confirmed state, no optimistic UI or polling. Full remote (preset/fan controls) is out of scope for now.
  - **HA-side opt-in:** the user must check *"Allow the device to perform Home Assistant actions"* on the
    ESPHome integration's config page for this device. State subscriptions do not need this; actions do.
  - If HA is down, controls silently no-op (same failure mode as the frozen display).
- **LVGL integration: registered custom widget type.** The component registers `type: climate_display` as a
  first-class LVGL widget — the same mechanism as all built-in widgets (subclass
  [`WidgetType`](https://github.com/esphome/esphome/blob/dev/esphome/components/lvgl/widgets/__init__.py),
  which self-registers into the `WIDGET_TYPES` dict in
  [`schemas.py`](https://github.com/esphome/esphome/blob/dev/esphome/components/lvgl/schemas.py)). The user
  places it in an `lvgl:` page like any other widget, so it can sit anywhere in the layout and participates
  in LVGL theming. A `lvgl.climate_display.update` action is registered for free.
  - Consequence: the component depends on LVGL's Python internals, which are not a stable public API.
    Install docs should pin an ESPHome version (external components always should).
  - Fallback if the widget registry proves awkward: plain component that builds LVGL objects in C++ and
    attaches them to the active screen via `LvglComponent::get_screen_active()`.
- **Fields rendered (v1):** current temperature (large), target temperature, HVAC mode, HVAC action
  (cooling/heating/idle/…), plus an "HA offline" indicator. Preset mode and fan speed are out of scope for
  v1 (follow-up, mainly useful on bigger panels).
- **Input: all three — rotary, press, touch — with a deterministic mapping.** The reference board has a
  rotary encoder, a knob-press switch, and a capacitive touchscreen. Every input always does the same
  thing (no focus/selection state, which suits a single-purpose device):

  | Input | Action |
  | --- | --- |
  | Rotary (turn) | Target temperature ± step → `climate.set_temperature` (ticks are accumulated and debounced so fast turns don't spam HA) |
  | Knob press | Cycle HVAC mode → `climate.set_hvac_mode` |
  | Touch | LVGL buttons for the same actions (mode toggle, temp up/down) |

  The C++ widget consumes the `rotary_encoder` sensor and the press `binary_sensor` directly (the pattern
  Elecrow's own ESPHome examples use). LVGL's native focus-based `encoders:` indev is a possible alternative
  but not used in v1.
- **Reference hardware: [Elecrow CrowPanel 2.1inch HMI](https://github.com/Elecrow-RD/CrowPanel-2.1inch-HMI-ESP32-Rotary-Display-480-480-IPS-Round-Touch-Knob-Screen).**
  ESP32-S3R8 (8 MB PSRAM, 16 MB flash), 2.1" round 480×480 IPS, **ST7701S** RGB-parallel panel with SPI
  command channel, **CST816**-family capacitive touch, rotary encoder, knob-press switch, PCF8574 I²C
  expander for panel control lines. The vendor ships [ESPHome examples](https://github.com/Elecrow-RD/CrowPanel-2.1inch-HMI-ESP32-Rotary-Display-480-480-IPS-Round-Touch-Knob-Screen/tree/master/example/esphome)
  (display init, touch, LVGL UI) — the example config builds on those.
  - The component stays panel-agnostic (LVGL runs on any `display:` platform); the board details below drive
    only the example config and the local test target.

**Still open:** none — all design items decided, and the scaffold is implemented (see section 4 for the
version-specific findings that shaped it). Remaining work: flash the CrowPanel and verify rendering/controls
against a real HA climate entity, then write the user-facing README.

### 2. Component structure

Per the [external components docs](https://esphome.io/components/external_components/), components for a
git-hosted repo live under a `components/` directory:

```
components/
└── climate_display/
    ├── __init__.py            # config validation (CONFIG_SCHEMA), component registration
    ├── climate_display.cpp    # rendering + state subscription logic
    └── climate_display.h
```

- **Python side (`__init__.py`):** subclass `WidgetType` to register the `climate_display` LVGL widget type.
  Schema takes the climate `entity_id`, the `encoder` (a `rotary_encoder` sensor id) and `press_button`
  (a `binary_sensor` id), plus rendering knobs (temp step, min/max, `hvac_modes`, optional `font`);
  validate that the `api` component is present (error out with a hint to set `homeassistant_states: true`).
  Implementation shape (ESPHome 2026.9.1 — see section 4):
  - A **bare `climate_display:` top-level section** is required in the user's YAML: the external-components
    loader only imports the module when its domain is a top-level config key, and the import is what
    registers the widget in `WIDGET_TYPES`. The component's `CONFIG_SCHEMA` is an empty schema.
  - The widget `schema` is a **plain dict** (not `cv.Schema`/`cv.All`) because LVGL's
    `container_schema_value` does `base_schema.extend(widget_type.schema)`. Cross-field validation lives in
    the `validate(value)` override (called before defaults are applied — mirror defaults via `.get()`).
  - LVGL symbols the C++ side needs are compiled out unless enabled: `get_uses()` →
    `("label", "button", "flex", "font")`, which LVGL maps to `LV_USE_*` in the generated `lv_conf.h` plus
    `USE_LVGL_*` build defines.
  - Codegen ordering: `to_code` runs **after** the widget variable's pstorage declaration is emitted, so the
    using-directive for the namespace needs `cg.add_global(ns.using, prepend=True)`. Setters
    (`set_entity_id`, `set_font`, …) are generated after `set_obj`, so font application and input wiring
    happen in the setters, not the constructor.
- **C++ side:** a widget class deriving from both `api::CustomAPIDevice` (HA state/service channel) and
  `lvgl::LvCompound` (the LVGL object wrapper — `set_obj(lv_obj_t*)` + `obj`, the same base the built-in
  `LvPageType` uses). It builds its own child LVGL objects (labels + three buttons in a flex column) inside
  the container object it receives via `set_obj`, so the Python side stays thin.
  - No `loop()` / ESPHome `Component` registration: the offline indicator (1 s connection poll) and the
    encoder debounce (100 ms poll with a 500 ms quiet period) run on **LVGL timers**
    (`lv_timer_create(cb, period, user_data)` in LVGL 9.5).
  - **Read:** in `setup()` it calls `subscribe_homeassistant_state()` for each field — the bare state
    (HVAC mode) plus attributes `current_temperature`, `target_temperature`, `hvac_action`. Each callback
    receives the value as a `StringRef` (parse floats where needed) and updates the corresponding LVGL label.
  - **Write (touch):** LVGL button events call `call_homeassistant_service()` for the mapped climate action
    (`climate.set_hvac_mode`, `climate.set_temperature`).
  - **Write (rotary + press):** registers listeners on the `rotary_encoder` sensor (accumulate ticks,
    debounce, then `climate.set_temperature` with the adjusted value) and on the press `binary_sensor`
    (cycle to the next supported HVAC mode and call `climate.set_hvac_mode`).
  - The resulting HA state change comes back through the read subscriptions above, keeping the panel
    authoritative without optimistic UI or polling.
  - The "HA offline" indicator polls `is_connected()` on a 1 s LVGL timer (no automation trigger needed).

### 3. Requirements on the user's config

The consuming device needs:

- A **bare `climate_display:` section** (empty) — importing the component module is what registers the LVGL
  widget type, and the external-components loader only imports it when the domain is a top-level config key
  (see section 4)
- `wifi:` (or `ethernet:`)
- `api:` with `homeassistant_states: true` (read) and `homeassistant_services: true` (write) — and the
  device integrated into HA (one-click, no MQTT)
- On the HA side: *"Allow the device to perform Home Assistant actions"* checked on the ESPHome
  integration's config page (required for the control side)
- `display:` component for the panel — `auto_clear_enabled: false` and `update_interval: never` per the LVGL
  docs (CrowPanel: `st7701s`, 480×480 RGB-parallel + SPI command channel, vendor init sequence)
- `touchscreen:` component (CrowPanel: `cst816` on the I²C bus, reset via PCF8574 P0) — LVGL auto-wires any
  loaded touchscreen, so no explicit `lvgl: touchscreens:` section is needed
- The two input components the widget consumes: a `rotary_encoder` sensor (CrowPanel: A=GPIO42, B=GPIO4)
  and a press `binary_sensor` (CrowPanel: PCF8574 P5, inverted, debounced)
- `lvgl:` component with at least one page (plus the panel's fonts)
- For the CrowPanel specifically: `psram: mode: octal`, the ESP-IDF sdkconfig options and the board
  boot-sequence `on_boot:` (touch INT release → LCD power → LCD reset pulse → backlight) from the
  [vendor's ESPHome examples](https://github.com/Elecrow-RD/CrowPanel-2.1inch-HMI-ESP32-Rotary-Display-480-480-IPS-Round-Touch-Knob-Screen/tree/master/example/esphome)

**CrowPanel 2.1" pinout** (from the [product repo](https://github.com/Elecrow-RD/CrowPanel-2.1inch-HMI-ESP32-Rotary-Display-480-480-IPS-Round-Touch-Knob-Screen)):

| Signal | Pin |
| --- | --- |
| I²C SDA / SCL | GPIO38 / GPIO39 |
| Rotary encoder A / B | GPIO42 / GPIO4 (pull-ups) |
| Backlight PWM | GPIO6 |
| ST7701S SPI CLK / MOSI / CS | GPIO2 / GPIO1 / GPIO16 |
| ST7701S RGB data | R: 46, 3, 8, 18, 17 · G: 14, 13, 12, 11, 10, 9 · B: 5, 45, 48, 47, 21 |
| ST7701S DE / HSYNC / VSYNC / PCLK | GPIO40 / GPIO15 / GPIO7 / GPIO41 |
| PCF8574 @ 0x21 | P0 touch reset · P2 touch INT release · P3 LCD power · P4 LCD reset (inverted) · P5 knob press (input, external pull-up) |

> **Encoder direction (verified on hardware):** reading the encoder pins as wired
> (A=GPIO42, B=GPIO4) makes clockwise rotation *decrease* the `rotary_encoder` counter,
> inverting the widget's temperature control. The `rotary_encoder` config must read them
> swapped (`pin_a: GPIO4`, `pin_b: GPIO42`) so that clockwise increases the target.
>
> **Encoder resolution (verified on hardware):** the knob is an EC28A C15H15P3 —
> **30 detents** per turn but only **15 electrical quadrature cycles** (two felt
> detents per cycle, per the [vendor datasheet](https://github.com/Elecrow-RD/CrowPanel-2.1inch-HMI-ESP32-Rotary-Display-480-480-IPS-Round-Touch-Knob-Screen/tree/master/Datasheet)).
> With the default `resolution: 1` (one count per cycle) the target moved one step per
> *two* detents — symmetric in both directions and independent of turn speed, which is
> why it looked like a software bug. Set `resolution: 2` on the `rotary_encoder` to get
> exactly one count per felt detent.

Example usage in the consumer's YAML — board plumbing per the vendor examples:

```yaml
external_components:
  - source: github://<user>/esphome-climate-display@main
    components: [climate_display]

# Required: importing this module is what registers the LVGL widget type.
climate_display:

api:
  homeassistant_states: true
  homeassistant_services: true

sensor:
  - platform: rotary_encoder
    id: knob
    # A/B read swapped: on this board only that way does clockwise increase the count.
    pin_a: {number: 4,  mode: {input: true, pullup: true}}
    pin_b: {number: 42, mode: {input: true, pullup: true}}
    filters:
      - debounce: 20ms
      - lambda: return round(x);
    # The knob has 2 detents per electrical cycle; 2 pulses per cycle = 1 count per detent.
    resolution: 2
    internal: true

binary_sensor:
  - platform: gpio
    id: knob_press
    name: "Knob press"
    pin:
      pcf8574: pcf
      number: 5
      mode: input
      inverted: true
    filters:
      - delayed_on_off: 20ms

lvgl:
  displays:
    - my_display
  buffer_size: 50%
  pages:
    - widgets:
        - type: climate_display
          entity_id: climate.living_room_ac
          encoder: knob
          press_button: knob_press
```

### 4. Implementation findings (ESPHome 2026.9.1)

Version-specific gotchas hit while building the scaffold — re-check each when upgrading ESPHome:

- **External-components loading is purely lazy.** A component module is only imported when its domain is a
  top-level config key, and the import is what registers the widget in `WIDGET_TYPES`. The loader installs a
  lazy finder and **silently swallows import errors** — a missing bare `climate_display:` section surfaces
  later as `Unknown widget type: climate_display`, not at import time.
- **Widget `schema` must be a plain dict.** LVGL's `container_schema_value` does
  `base_schema.extend(widget_type.schema)`, which only works on plain dicts (`cv.Schema`/`cv.All` break).
  Cross-field validation goes in the `WidgetType.validate(value)` hook, which runs **before** defaults are
  applied (mirror them via `.get()`).
- **`cv.range` does not exist** — use `cv.positive_float` / `cv.float_range`.
- **LVGL feature flags are opt-in per build.** LVGL symbols (label/button/flex) are compiled out unless
  `LV_USE_*` is set in the generated `lv_conf.h`. The supported mechanism for a widget is
  `WidgetType.get_uses()` → `add_lv_use(name)` per name → `df.add_define("LV_USE_<NAME>")` +
  `cg.add_define("USE_LVGL_<NAME>")` (done in LVGL's own to_code, after all widgets are created — calling
  `add_lv_use` from a widget's own `to_code` is still in time).
- **`USE_LVGL_FONT` is only defined via `add_lv_use("font")`** — nothing defines it automatically. It guards
  `font::Font::get_lv_font()` and the `lv_font_` member in `font.h`, so the widget registers the "font" use
  unconditionally and the C++ calls `get_lv_font()` directly.
- **The `font::Font*` convenience overloads in `lvgl_esphome.h` live in `namespace esphome::lvgl`** — they
  are invisible from `esphome::climate_display` (sibling namespace: neither ordinary name lookup nor ADL
  reaches it). ESPHome's own generated code only works because `main.cpp` contains
  `using namespace esphome::lvgl;`.
- **There is no `USE_ROTARY_ENCODER` define** (2026.9.1). Don't guard encoder code with it. Guard-less
  includes are safe: `rotary_encoder.h`, `binary_sensor.h` and `font.h` are self-contained, and every method
  the widget calls (`register_listener`, `add_on_state_callback`, `get_lv_font`) is inline/template — no
  link-time dependency on those components' `.cpp`.
- **Codegen ordering:** the widget variable's pstorage declaration (`alignas(ClimateDisplay) static ...`)
  is emitted **before** the widget's `to_code` runs, so the using-directive needs
  `cg.add_global(ns.using, prepend=True)`. Note it renders unqualified
  (`using namespace climate_display;`) — fine, because `main.cpp` starts with `using namespace esphome;`.
- **`subscribe_homeassistant_state(entity_id, callback)` (2-arg) is correct for the bare state:** the 3-arg
  overload defaults to `attribute = ""`, and an empty (non-null) attribute matches raw-state messages only
  (`api_connection.cpp` state-push matching). Attribute subscriptions use the 3-arg form.
- **`api::StringRef` does not exist** — the callback value type is `esphome::StringRef` (core).
- **LVGL 9.5 `lv_timer_create` signature is `(cb, period, user_data)`** — the callback is the first
  argument (not the last, as in LVGL 8).

## Build environment

ESPHome is a Python tool that drives firmware compilation (ESP32 uses the ESP-IDF toolchain by default, which is
downloaded and managed automatically on first build — no manual toolchain setup). Three ways to get the build
environment:

### Option A: Docker (reproducible, no host dependencies)

Official image: `ghcr.io/esphome/esphome` (AMD64/ARM/ARM64). Any CLI subcommand works with the config dir mounted
at `/config`:

```sh
docker pull ghcr.io/esphome/esphome
docker run --rm -v "${PWD}":/config -it ghcr.io/esphome/esphome config config/test.yaml
docker run --rm -v "${PWD}":/config -it ghcr.io/esphome/esphome compile config/test.yaml
```

Pin a tag (e.g. `2026.9`) instead of `latest`/`stable` for reproducible builds.
**macOS caveat:** Docker on macOS cannot pass USB devices through, so USB flashing must be done from a local
install (or flash over OTA / via the web installer).

### Option B: Local Python (needed for USB flashing on macOS)

Requires Python **3.11+**. Install the CLI in an isolated environment:

```sh
# with uv (recommended)
uv tool install esphome

# or with pip in a venv
python3 -m venv .venv && source .venv/bin/activate
pip install esphome
```

### Option C: ESPHome Device Builder (GUI)

The official dashboard app (desktop or Home Assistant app) bundles its own Python environment. Good for day-to-day
work; the old built-in `esphome dashboard` command has been removed in current releases — the GUI is the Device
Builder now. CLI remains the interface for component development.

### Development workflow

1. Test YAML lives in a gitignored `config/` directory, loading this repo's components from a **local path**:

   ```yaml
   external_components:
     - source:
         type: local
         path: /absolute/path/to/esphome-climate-display/components   # or a relative path next to the YAML
   ```

2. Validate and build:

   ```sh
   esphome config   config/test.yaml   # schema validation
   esphome compile  config/test.yaml   # build firmware
   esphome run      config/test.yaml --device /dev/cu.usbmodemXXXX   # compile + flash + logs
   ```

   `compile --only-generate` is handy for checking the generated C++ without a full build.

3. Build artifacts land in `.esphome/` (next to the config) — already gitignored.

## Repository layout (target)

```
.
├── AGENTS.md
├── LICENSE
├── components/
│   └── climate_display/     # the component (this repo's main deliverable)
│       ├── __init__.py
│       ├── climate_display.cpp
│       └── climate_display.h
├── config/                  # local test configs (gitignored)
└── .esphome/                # build cache (gitignored)
```

## References

- [External Components](https://esphome.io/components/external_components/)
- [Component Architecture (dev docs)](https://developers.esphome.io/architecture/components/)
- [Development environment (dev docs)](https://developers.esphome.io/contributing/development-environment/)
- [Installing ESPHome](https://esphome.io/install/) · [Docker](https://esphome.io/install/docker/) · [CLI](https://esphome.io/guides/cli/)
- [Climate component](https://esphome.io/components/climate/) · [LVGL component](https://esphome.io/components/lvgl/) · [Touchscreen component](https://esphome.io/components/touchscreen/)
- [Native API component](https://esphome.io/components/api/) — see the `homeassistant_states` / `homeassistant_services` options and the `CustomAPIDevice` API in [`custom_api_device.h`](https://github.com/esphome/esphome/blob/dev/esphome/components/api/custom_api_device.h)
- [LVGL widget registry](https://github.com/esphome/esphome/blob/dev/esphome/components/lvgl/schemas.py) (`WIDGET_TYPES`) and the [`WidgetType` base class](https://github.com/esphome/esphome/blob/dev/esphome/components/lvgl/widgets/__init__.py)
- [Elecrow CrowPanel 2.1inch HMI](https://github.com/Elecrow-RD/CrowPanel-2.1inch-HMI-ESP32-Rotary-Display-480-480-IPS-Round-Touch-Knob-Screen) — reference hardware; see its [`example/esphome`](https://github.com/Elecrow-RD/CrowPanel-2.1inch-HMI-ESP32-Rotary-Display-480-480-IPS-Round-Touch-Knob-Screen/tree/master/example/esphome) for board-specific config
