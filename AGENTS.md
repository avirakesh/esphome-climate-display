# esphome-climate-display

An [ESPHome external component](https://esphome.io/components/external_components/) that renders the state of a
Home Assistant climate entity on an ESP32/ESP8266 display.

> **Status:** implementation in progress — the component (a Material-3-style radial thermostat with a local
> `mock` mode for panel testing) and the CrowPanel test config are built and compile clean (`esphome compile`,
> ESP-IDF/esp32s3, against ESPHome **2026.9.1**), and the firmware has been flashed to the reference CrowPanel
> (currently running the `mock: true` config); on-hardware testing against a real HA climate entity is pending.
> This file is the working document for the project (agent-facing); a user-facing README will be written once
> the project shape is settled.

## Troubleshooting

A [`troubleshooting/`](troubleshooting/) directory collects the gotchas hit so far — one file per issue
(named after the failing behavior, kebab-case), each documenting **symptom → root cause → fix**, indexed in
its [README](troubleshooting/README.md).

- **Before debugging a symptom** (odd panel rendering, a build/config failure, weird input behavior), check
  the troubleshooting index first — the symptom is likely already documented, and the field report usually
  saves the round-trip of guessing.
- **When you hit and resolve a new gotcha**, add it to the directory: one file per issue with the
  symptom/root-cause/fix structure (follow an existing file as the template), and link it from the index in
  `troubleshooting/README.md`. If the gotcha is version- or environment-specific (e.g. an ESPHome/LVGL
  quirk), also add a bullet in section 4 so it gets re-checked on upgrades.

## What it is

An ESPHome device that shows the state of a Home Assistant climate entity on an LVGL panel **and acts as a
basic remote for it**. The climate entity lives in HA (natively, or on another ESPHome node, e.g. an
`ir_climate` AC controller). The device subscribes to the entity's state and attributes over the
**ESPHome native API** (HA pushes updates whenever they change) and renders it as a Material-3-style radial
thermostat: the current temperature, the target temperature (or the low/high range in `heat_cool` mode), the
HVAC mode, the fan mode (when the entity exposes one) and the HVAC action — so the room's climate state can
be read at a glance without opening HA.
Control is included from the start: mode and fan mode selection and setpoint adjustment, driven by an optional
rotary encoder and an optional press button, which call HA climate actions; HA then pushes the confirmed state
back to the same subscriptions.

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
    (re)connect, so the component subscribes once (in `set_entity_id()`, which the generated code calls
    during object construction).
  - Caveat: if HA itself is down, the display keeps its last value. MQTT remains a possible future
    alternative transport (e.g. when the broker is independent of HA).
- **Display: LVGL panel.** Rendering goes through ESPHome's `lvgl:` component (labels/widgets), not raw
  `display:` drawing.
- **Basic control (two-way).** The device is also a basic remote: mode selection (the entity's `hvac_modes`
  attribute; the configured `hvac_modes` list is only the startup fallback), fan mode selection (the entity's
  `fan_modes` attribute; the fan control only exists when the entity exposes fan modes — the configured
  `fan_modes` list is the startup fallback, empty by default, and also the only source in mock mode) and
  setpoint adjustment — a single target setpoint in `heat`/`cool`, or the low/high pair in
  `heat_cool` (per the HA climate docs no setpoint is settable in the other modes: `auto` "cannot
  set a temperature", `dry` targets humidity, `fan_only`/`off` have none — those modes show no
  setpoint control at all). These call HA climate actions via `CustomAPIDevice::call_homeassistant_service()`
  (`climate.set_hvac_mode`, `climate.set_fan_mode`, or `climate.set_temperature` with `temperature` /
  `temperature_low` / `temperature_high`), gated by `homeassistant_services: true` in `api:`. The round trip
  closes itself: HA executes the action, the entity changes, and HA pushes the new state back to the same
  `subscribe_homeassistant_state()` callbacks — so the panel refreshes with the confirmed state, no
  optimistic UI or polling. Full remote (preset controls) is out of scope for now.
  - **HA-side opt-in:** the user must check *"Allow the device to perform Home Assistant actions"* on the
    ESPHome integration's config page for this device. State subscriptions do not need this; actions do.
  - If HA is down, controls silently no-op (same failure mode as the frozen display).
- **LVGL integration: registered custom widget type.** The component registers `climate_display` as a
  first-class LVGL widget type — the same mechanism as all built-in widgets (subclass
  [`WidgetType`](https://github.com/esphome/esphome/blob/dev/esphome/components/lvgl/widgets/__init__.py),
  which self-registers into the `WIDGET_TYPES` dict in
  [`schemas.py`](https://github.com/esphome/esphome/blob/dev/esphome/components/lvgl/schemas.py)). The user
  places it in an `lvgl:` page like any other widget, so it can sit anywhere in the layout and participates
  in LVGL theming. The widget refreshes itself from the HA state subscriptions (section 2), so no external
  update action is needed.
  - Consequence: the component depends on LVGL's Python internals, which are not a stable public API.
    Install docs should pin an ESPHome version (external components always should).
  - Fallback if the widget registry proves awkward: plain component that builds LVGL objects in C++ and
    attaches them to the active screen via `LvglComponent::get_screen_active()`.
- **UI: a Material-3-style radial thermostat.** A 270° temperature dial with setpoint handles
  (one handle in `heat`/`cool`, low and high handles in `heat_cool`, none in the setpoint-less
  modes `auto`/`dry`/`fan_only`/`off`) and a soft-edged
  current-temperature pip on the ring (radial gradient: opaque core, transparent edge; above
  the zone arcs, below the handles), on a fixed dark
  background (`#161616`, the track a darker `#0F0F0F`) carrying a **state glow**:
  when the HVAC action is heating/cooling/drying, a round edge vignette tints the
  panel border (heating red `#883F35`, cooling blue `#095677`, drying amber; hidden
  for idle/off/fan/unknown). It is drawn as concentric solid-fill arc bands with
  stacked opacities — a true full-panel radial gradient blows the task watchdog
  ([troubleshooting/full-panel-radial-gradient-watchdog.md](troubleshooting/full-panel-radial-gradient-watchdog.md))
  — and the whole background (panel fill + glow + dial track) is pre-baked into
  one RGB565 image per glow variant, shown through a canvas: live full-panel
  arcs make interaction sluggish (every partial refresh re-draws them).
  The center stack (per the reference screenshot in
  `config/`): the HVAC action above the current temperature (large digits, with the smaller decimal
  digit and the °C unit stacked in a right-hand column, ink-aligned via the font's glyph metrics),
  and the target (or the low–high range, "22.0 · 26.0") below it in a row; the HVAC mode and the fan
  mode (when the entity exposes fan modes) sit in filled rounded-rectangle cards in the dial's
  bottom gap — the mode at the reference's "−" position (left) and the fan at its "+" position
  (right), centered as a pair (the mode card centers alone while the fan card is hidden); a red
  "HA offline" pill shows when the API is disconnected. The center-stack text uses five optional
  fonts (`font`,
  `font_decimal`, `font_unit`, `font_text`, `font_chip` for the mode/fan card labels; the test
  config defines Roboto 98/40/32/27/20 scaled from the screenshot's
  Montserrat — Roboto's tabular default digits keep the temperature group
  from re-centering as digits change); with the optional
  `font_mode_icon` set the mode card shows a colored **Material 3 icon** and the fan card prefixes its
  text with a neutral Material 3 fan glyph (`mode_fan`, or `mode_fan_off` while the fan mode is off) (Material Symbols
  codepoints mapped per HVAC mode — flame for `heat`, snowflake for `cool`, power for `off`,
  a red flame + blue snowflake pair for `heat_cool`, the auto_mode sparkle-circle for `auto`, air for `fan_only`,
  a yellow sun for `dry`; tinted with the handle-ring zone colors, `off` dim, `dry` amber, the rest neutral) instead of its
  text label, falling back to text for unmapped modes. The test config pulls
  the font straight from Google's material-design-icons repo via the font
  component's URL source (nothing vendored; first build downloads the 15 MB
  variable TTF and caches it — ESPHome 2026.9.1 has no axis pinning, so the
  default, outlined instance renders; to get filled icons or offline builds,
  bake a static FILL=1 subset with fontTools instancer+subset and point
  `file:` at that). The dial's
  temperature range follows
  the entity's `min_temp` / `max_temp` (pushed from HA), falling back to the configured
  `min_temperature` / `max_temperature`. Preset mode is out of scope (follow-up, mainly useful on bigger
  panels).
- **Input: two — rotary and press — drive one selection state machine.** The reference board has a
  rotary encoder and a knob-press switch. The two inputs are interchangeable
  front ends for a single `IDLE` → `HIGHLIGHT` → `SELECTED` state machine (implemented in the pure
  `ClimateViewModel`):
  - `IDLE` — nothing is highlighted. Rotation starts highlighting the first control.
  - `HIGHLIGHT` — one control is highlighted (outlined). Rotation cycles the highlight to the next control;
    press selects the highlighted control.
  - `SELECTED` — one control is selected (solid white outline; the mode/fan cards brighten their fill
    and the setpoint handles grow slightly, so the active control is obvious). Rotation nudges its value: encoder ticks are
    accumulated and committed after a 500 ms pause so fast turns don't spam HA, and the uncommitted change is
    shown live while a commit would actually take effect. Press returns to `HIGHLIGHT`, committing any
    uncommitted encoder ticks so a quick unselect doesn't revert the dialed-in value.
  - The selectable controls depend on the HVAC mode: the mode card plus the single target handle in
    `heat`/`cool`, or the mode card plus the low/high handles in `heat_cool` — no setpoint control in
    the setpoint-less modes (`auto`/`dry`/`fan_only`/`off`, whose target row the view hides too) —
    plus the fan card when the entity exposes fan modes.
    After 30 s without any input the display returns to `IDLE`.

  The C++ widget consumes the `rotary_encoder` sensor and the press `binary_sensor` directly (the pattern
  Elecrow's own ESPHome examples use). LVGL's native focus-based `encoders:` indev is a possible alternative
  but not used.
- **Reference hardware: [Elecrow CrowPanel 2.1inch HMI](https://github.com/Elecrow-RD/CrowPanel-2.1inch-HMI-ESP32-Rotary-Display-480-480-IPS-Round-Touch-Knob-Screen).**
  ESP32-S3R8 (8 MB PSRAM, 16 MB flash), 2.1" round 480×480 IPS, **ST7701S** RGB-parallel panel with SPI
  command channel, **CST816**-family capacitive touch, rotary encoder, knob-press switch, PCF8574 I²C
  expander for panel control lines. The vendor ships [ESPHome examples](https://github.com/Elecrow-RD/CrowPanel-2.1inch-HMI-ESP32-Rotary-Display-480-480-IPS-Round-Touch-Knob-Screen/tree/master/example/esphome)
  (display init, touch, LVGL UI) — the example config builds on those.
  - The component is *transport*-agnostic (LVGL runs on any `display:` platform) but **not yet geometry-
    agnostic**: the dial is hardcoded for 480×480 (see the sizing gotcha in Troubleshooting), so the
    widget must fill a panel that size; other sizes need the `dial_view.cpp` geometry derived from the
    parent instead. The board details below drive only the example config and the local test target.

**Still open:** none — all design items decided, and the component is implemented (see section 4 for the
version-specific findings that shaped it). The UI can be exercised without a real HA server via the widget's
`mock: true` option (a local HA simulation), which is what the reference CrowPanel currently runs. Remaining
work: verify rendering/controls against a real HA climate entity, then write the user-facing README.

### 2. Component structure

Per the [external components docs](https://esphome.io/components/external_components/), components for a
git-hosted repo live under a `components/` directory:

```
components/
└── climate_display/
    ├── __init__.py             # widget registration (WidgetType subclass), config validation
    ├── climate_display.h/.cpp  # wiring layer: HA subscriptions, service calls, input plumbing
    ├── view_model.h/.cpp       # pure state machine: climate state + interaction state + intents
    ├── dial_view.h/.cpp        # the LVGL view: dial arc, temp pip, setpoint handles, labels
    └── screenshot.h/.cpp       # dev-only: one-shot capture of the screen to a kept-alive buffer (compile-switched)
```

- **Python side (`__init__.py`):** subclass `WidgetType` to register the `climate_display` LVGL widget type.
  Schema takes the climate `entity_id`, the optional inputs `encoder` (a `rotary_encoder` sensor id) and
  `press_button` (a `binary_sensor` id), plus knobs (temp step, min/max, `hvac_modes`, `fan_modes`, optional
  `font`, optional `mock` for a local HA simulation, and optional dev-only `screenshot_after` — see the
  screenshot module below); the `required_component` hook requires the `api`
  component (the C++ `static_assert`s in `custom_api_device.h` catch missing `homeassistant_states` /
  `homeassistant_services` flags).
  Implementation shape (ESPHome 2026.9.1 — see section 4):
  - A **bare `climate_display:` top-level section** is required in the user's YAML: the external-components
    loader only imports the module when its domain is a top-level config key, and the import is what
    registers the widget in `WIDGET_TYPES`. The component's `CONFIG_SCHEMA` is an empty schema.
  - The widget `schema` is a **plain dict** (not `cv.Schema`/`cv.All`) because LVGL's
    `container_schema_value` does `base_schema.extend(widget_type.schema)`. Cross-field validation lives in
    the `validate(value)` override (called before defaults are applied — mirror defaults via `.get()`).
  - LVGL symbols the C++ side needs are compiled out unless enabled: `get_uses()` →
    `("arc", "label", "button", "flex", "canvas", "image", "font")`, which LVGL maps to `LV_USE_*` in the
    generated `lv_conf.h` plus `USE_LVGL_*` build defines ("image" accompanies "canvas" — see section 4).
  - Codegen ordering: `to_code` runs **after** the widget variable's pstorage declaration is emitted, so the
    using-directive for the namespace needs `cg.add_global(ns.using, prepend=True)`. Setters
    (`set_entity_id`, `set_font`, …) are generated after `set_obj`, so font application and input wiring
    happen in the setters, not the constructor.
- **C++ side:** three layers, each with a single responsibility:
  - **`ClimateDisplay`** (derives from both `api::CustomAPIDevice` — the HA state/service channel — and
    `lvgl::LvCompound` — the LVGL object wrapper, the same base the built-in `LvPageType` uses) is the thin
    wiring layer. It owns the HA read/write channel and the input plumbing, but no rendering or interaction
    logic. `set_obj()` attaches the `DialView` and starts the housekeeping timer; `set_entity_id()` registers
    the state subscriptions (the generated code emits the setters after `set_obj`).
  - **`ClimateViewModel`** (pure C++ — no LVGL or ESPHome dependencies, and it takes `now` as a parameter)
    holds the climate state (authoritative: only ever set from HA state pushes) and the interaction state
    machine, computes what the view should show (including live previews of uncommitted adjustments), and
    emits `Intent`s for the write path.
  - **`DialView`** (owns all the LVGL objects) builds and positions the
    background canvas (first child, behind everything: panel fill, state-glow
    bands and dial track, pre-baked into one PSRAM RGB565 draw buf per glow
    variant — the plain variant bakes at attach as the guaranteed base, the
    heat/cool/dry bakes are lazy on first use so the eager PSRAM cost stays
    one buffer instead of four; an action change is a
    `lv_canvas_set_draw_buf` pointer swap, the canvas itself never hides
    because the track lives in the bake), the zone arcs, the
    current-temperature pip, setpoint handles, labels,
    the mode/fan cards (filled rounded rectangles in the dial's bottom gap) and the offline pill,
    and renders the view-model state. `render()` gates every write against a
    cached last-drawn value: LVGL's setters always refresh (see section 4), so
    unchanged writes would repaint the whole dial on every encoder detent.
  - No `loop()` / ESPHome `Component` registration: a single housekeeping **LVGL timer** (100 ms poll) drives
    the debounced encoder commit, the idle timeout and the connection poll (1 s), and a separate mock timer
    (1 s) advances the simulated temperature in mock mode (`lv_timer_create(cb, period, user_data)` in LVGL 9.5).
  - **Single-task invariant (load-bearing):** everything the component touches runs on ESPHome's one
    main-loop task — `LvglComponent::loop()` drives the LVGL timers, `APIServer::loop()` delivers HA state
    pushes, and the encoder/press callbacks fire from the input components' loops — so the view model, the
    view's caches and the LVGL object tree need no locking; any future code path that runs off that task
    (another core, an ISR, a task-based driver) must add synchronization.
  - **Read:** `subscribe_()` (called from `set_entity_id()`) subscribes to the bare state (HVAC mode) and the
    attributes `current_temperature`, `temperature`, `target_temp_low`, `target_temp_high`, `hvac_action`,
    `hvac_modes`, `fan_mode`, `fan_modes` and `min_temp` / `max_temp`. Each callback receives the value as a
    `StringRef` (parse floats where needed; `hvac_modes` / `fan_modes` arrive as a Python repr of a list — see
    section 4) and pushes it into the view model.
  - **Write (any input):** the view model emits an `Intent`; `apply_intent_()` calls the matching HA service —
    `climate.set_hvac_mode`, `climate.set_fan_mode`, or `climate.set_temperature` with `temperature` /
    `temperature_low` / `temperature_high` — via `call_homeassistant_service()`. In mock mode the intent is
    applied to the local simulated state instead, and the offline pill stays hidden.
  - The resulting HA state change comes back through the read subscriptions above, keeping the panel
    authoritative without optimistic UI or polling.
  - The "HA offline" pill is shown/hidden from the connection poll (`is_connected()`, 1 s).
  - **Screenshot (dev-only, compile-switched):** the `screenshot_after: <seconds>` widget option compiles
    `screenshot.h/.cpp` in (guarded by `CLIMATE_DISPLAY_SCREENSHOT`, which the codegen only emits when the
    option is set — with it absent there is no flash cost). A one-shot LVGL timer fires that many seconds
    after boot, calls `lv_snapshot_take(screen, LV_COLOR_FORMAT_RGB565)`, stores the `lv_draw_buf_t*` in a
    member (never freed), and logs `screenshot ready: addr=… w=… h=… stride=… cf=rgb565 swap=… bytes=…`.
    A host script (`tools/screenshot.py`) reads that line over the serial console, halts the CPU over JTAG
    (OpenOCD), reads the buffer back, and decodes it to a PNG — no on-device PNG encoding, no serial pixel
    transfer. The `swap` field mirrors `LV_COLOR_16_SWAP` (1 ⇒ low-byte-first). The host-side JTAG quirks
    that made this fiddly are in section 4 and
    [troubleshooting/openocd-telnet-memory-read.md](troubleshooting/openocd-telnet-memory-read.md).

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
- **PSRAM budget:** the widget bakes the full-panel background as one RGB565 image per glow tint
  (2·W·H bytes each — 4 variants at 480×480 ≈ 1.76 MB worst case, allocated from PSRAM; the plain
  variant bakes at attach and each glow variant lazily on first use, so a typical session holds ~2
  live ≈ 0.9 MB, on top of the LVGL draw buffers). Enable `psram:` on 480-class panels; a failed bake
  is logged (`climate_display.dial`) and degrades to the previous background.
- (Optional) the two input components the widget can consume: a `rotary_encoder` sensor (CrowPanel:
  A=GPIO42, B=GPIO4) and a press `binary_sensor` (CrowPanel: PCF8574 P5, inverted, debounced) — together
  they provide the remote control; the display still renders state if neither is set
- `lvgl:` component with at least one page (plus the panel's fonts) — a page is
  a bare `lv_obj` with LVGL's default **light-theme** chrome (light background,
  border, padding), so a full-dial page must set its `bg_color` to the dial's
  background and zero `border_width`/`pad_all`, or a light band frames the panel
  edge ([troubleshooting/light-band-at-panel-edges.md](troubleshooting/light-band-at-panel-edges.md))
- the widget itself must set **`width: 100%` and `height: 100%`**: the dial geometry is fixed-size and
  centered on the widget, so an unset widget size falls back to LVGL's 100×50 and clips the dial. The
  widget's `validate()` now rejects a size-less config outright
  ([troubleshooting/widget-sizing.md](troubleshooting/widget-sizing.md))
- For the CrowPanel specifically: `psram: mode: octal`, the ESP-IDF sdkconfig options and the board
  boot-sequence `on_boot:` (LCD power → LCD reset pulse → backlight) from the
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
| PCF8574 @ 0x21 | P3 LCD power · P4 LCD reset (inverted) · P5 knob press (input, external pull-up) |

> **Encoder wiring gotchas (verified on hardware):** read the pins swapped
> (`pin_a: GPIO4`, `pin_b: GPIO42`) so clockwise increases the count, and set
> `resolution: 2` (the knob has two felt detents per electrical cycle). Full
> symptom/cause/fix: [troubleshooting/encoder-wiring.md](troubleshooting/encoder-wiring.md).

Example usage in the consumer's YAML — board plumbing per the vendor examples
(a complete validated config, fonts and icon-font sourcing included:
[`example.yaml`](example.yaml)):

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
    - id: main_page
      # De-chrome the page (bare lv_obj with the default light theme) so the
      # dial is full-bleed — see the light-band gotcha in Troubleshooting.
      bg_color: 0x161616
      border_width: 0
      pad_all: 0
      widgets:
        - climate_display:
            width: 100%   # required: the fixed-size dial is centered on the
            height: 100%  # widget, which must fill the display (enforced)
            entity_id: climate.living_room_ac
            encoder: knob             # optional: a rotary_encoder sensor
            press_button: knob_press  # optional: a binary_sensor
            # hvac_modes: [off, heat, cool, heat_cool]  # optional fallback (default: [off, heat, cool]);
            #                                            # the entity's own list takes over once HA pushes it
            # fan_modes: [off, low, medium, high]       # optional fallback (default: [] — fan control hidden
            #                                            # until the entity pushes its fan_modes); the only
            #                                            # source in mock mode
            # mock: true                                # optional: simulate HA locally (panel testing)
```

### 4. Implementation findings (ESPHome 2026.9.1)

Version-specific gotchas hit while building the scaffold — re-check each when upgrading ESPHome:

- **External-components loading is purely lazy.** A component module is only imported when its domain is a
  top-level config key, and the import is what registers the widget in `WIDGET_TYPES`. The loader installs a
  lazy finder and **silently swallows import errors** — a missing bare `climate_display:` section (or a bad
  `source.path`) surfaces later as `Unknown widget type: climate_display`, not at import time.
  [troubleshooting/external-components-local-path.md](troubleshooting/external-components-local-path.md) has
  the field report.
- **Widget `schema` must be a plain dict.** LVGL's `container_schema_value` does
  `base_schema.extend(widget_type.schema)`, which only works on plain dicts (`cv.Schema`/`cv.All` break).
  Cross-field validation goes in the `WidgetType.validate(value)` hook, which runs **before** defaults are
  applied (mirror them via `.get()`).
- **`cv.range` does not exist** — use `cv.positive_float` / `cv.float_range`.
- **LVGL feature flags are opt-in per build.** LVGL symbols (arc/label/button) are compiled out unless
  `LV_USE_*` is set in the generated `lv_conf.h`. The supported mechanism for a widget is
  `WidgetType.get_uses()` → `add_lv_use(name)` per name → `df.add_define("LV_USE_<NAME>")` +
  `cg.add_define("USE_LVGL_<NAME>")` (done in LVGL's own to_code, after all widgets are created — calling
  `add_lv_use` from a widget's own `to_code` is still in time).
  - `LV_USE_FLEX` / `LV_USE_GRID` are in LVGL's standard define list but are emitted as `0` in the
    generated `lv_conf.h` unless a widget registers them (the widget registers "flex" in `get_uses()`
    for the target row) — the flex API is not available by default.
- **Radial gradients need `LV_USE_DRAW_SW_COMPLEX_GRADIENTS`** (the widget's `to_code` calls
  `lvgl.defines.add_define` for it; `LV_USE_GRADIENT` alone only draws linear gradients — radial
  silently render as horizontal). And `lv_grad_radial_init(dsc, cx, cy, to_x, to_y, extend)` takes a
  **point on the end circle**, not a radius — the radius is `|(to_x,to_y) − (cx,cy)|`; passing the
  center twice asserts `r_end != 0` and crash-loops the render pass.
  [troubleshooting/radial-gradient-zero-end-radius.md](troubleshooting/radial-gradient-zero-end-radius.md).
- **A full-panel radial gradient trips the task watchdog** (ESP32-S3 SW renderer): the per-pixel
  radial blend over 480×480 exceeds the 5 s loopTask budget and reboot-loops
  (`CRASH DETECTED ON PREVIOUS BOOT / Reason: Task wdt`), even though the same gradient on the
  18 px pip is fine. The state glow instead fakes the gradient with concentric solid-fill arc
  draws (`GLOW_BANDS` in `dial_view.cpp`, rendered once into the baked background image).
  [troubleshooting/full-panel-radial-gradient-watchdog.md](troubleshooting/full-panel-radial-gradient-watchdog.md).
- **Arc/blend opacities below ~16 render as nothing on the RGB565 panel**: the per-layer blend is
  quantized to 5–6-bit channels, so a sub-threshold tint over the dark background rounds back to
  the destination and does not accumulate across stacked bands (no error, no crash — pure
  background). Keep every glow band's `arc_opa` ≥ ~16 and ramp the composites, not one ultra-thin
  layer per step. [troubleshooting/glow-bands-invisible-low-opa.md](troubleshooting/glow-bands-invisible-low-opa.md).
- **The CrowPanel ST7701S init sequence must match the vendor command-for-command** (panel-specific, not
  ESPHome-version-specific — re-verify when changing panel/driver): the page-10h timing registers
  `0xC0 [3B,00]` (RTN gate non-display periods), `0xC1`, `0xC2` decide *where the image lands in the gate
  window* — omitting them shifts the whole UI up on the glass while the framebuffer (and JTAG screenshots,
  which capture pre-scanout) stay perfectly centered. Matching the RGB-parallel porches alone is not
  enough. The one deliberate deviation: we set MADCTL `0x36` to `0x00` and use `color_order: RGB`
  (vendor `0x08`) — color order, not position. [troubleshooting/image-shifted-up-on-panel.md](troubleshooting/image-shifted-up-on-panel.md).
- **`LV_USE_CANVAS` alone doesn't compile**: `lv_canvas_t` embeds an `lv_image_t` (guarded by
  `LV_USE_IMAGE`), so the widget registers **both** "canvas" and "image" in `get_uses()` —
  otherwise `lv_canvas_private.h` fails with `field 'img' has incomplete type`.
- **LVGL setters always refresh, regardless of equality**: `lv_obj_set_style_*` (via
  `lv_obj_refresh_style`) and `lv_label_set_text` invalidate their object even when the written
  value is identical, and a partial refresh re-draws **every** object whose box intersects the
  dirty rect. Combined with full-panel-spanning live objects (the original glow bands) this made
  every small update a full-screen repaint — sluggish knob interaction on the ESP32-S3. The fix:
  bake the static background into canvas images, and gate every `render()` write against a cached
  last-drawn value (the cache owner must be the *only* writer of the object's state — a raw
  `lv_obj_add_flag(HIDDEN)` beside a cached placement path desyncs it and a later re-show is
  skipped, losing handles on a mode round trip). (`lv_obj_add/clear_flag` are internally
  change-guarded and cheap; unguarded flag writes are fine.)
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
- **Attribute values arrive as Python `str()` of the value.** The HA-side integration
  (`homeassistant/components/esphome/manager.py`, `_send_home_assistant_state`) serializes every
  attribute with `str(...)`, so non-scalar attributes are pushed as a **Python repr, not JSON**: a
  climate entity's `hvac_modes` (a list) arrives as `['off', 'heat', 'cool']` (single quotes).
  The widget parses it by collecting the quoted items (`parse_quoted_list` in
  `climate_display.cpp`) and ignores empty parses.
- **Pushed state is null-terminated only when non-empty** (2026.9.1):
  `APIConnection::on_home_assistant_state_response` null-terminates `msg.state` in place *only if
  non-empty*, so an **empty** `StringRef` payload's `c_str()` may read past the field — convert
  payloads with `StringRef::str()` (length-based) when handing them to `std::string` APIs. Also:
  `strtof` parses `str(nan)`/`str(inf)`, so a `pos != 0` parse check does not reject non-finite
  payloads — add `std::isfinite`.
- **`subscribe_homeassistant_state(entity_id, callback)` (2-arg) is correct for the bare state:** the 3-arg
  overload defaults to `attribute = ""`, and an empty (non-null) attribute matches raw-state messages only
  (`api_connection.cpp` state-push matching). Attribute subscriptions use the 3-arg form.
- **`api::StringRef` does not exist** — the callback value type is `esphome::StringRef` (core).
- **LVGL 9.5 `lv_timer_create` signature is `(cb, period, user_data)`** — the callback is the first
  argument (not the last, as in LVGL 8).
- **Screenshot capture uses `lv_snapshot_take` + a one-shot `lv_timer`.** This LVGL 9.5 build has no
  `LV_TIMER_ONCE` flag and no `lv_timer_set_flag`, so the one-shot idiom is
  `lv_timer_set_repeat_count(timer, 1)` (fires once, then stops). `add_lv_use("snapshot")` is required to
  compile `lv_snapshot_take` in (`LV_USE_SNAPSHOT 1` in the generated `lv_conf.h`).
- **The snapshot buffer lives in PSRAM (`0x3C000000+`), not internal SRAM.** With PSRAM enabled, the
  `lv_draw_buf_t` data for a 480×480 RGB565 snapshot is allocated in PSRAM; the logged `addr` is a `0x3C…`
  value. Reading an internal-SRAM address (`0x3fc80000`) over JTAG returns nothing on this board.
- **Reading the buffer off the device is over JTAG (OpenOCD telnet), not serial.** A serial pixel
  transfer was tried first and abandoned (the device hung at startup with it compiled in; the console
  produced 0 bytes). The working path halts the CPU and reads the kept-alive buffer over the
  USB-Serial-JTAG. The host tooling quirks that cost real time:
  - Use the **Espressif OpenOCD fork**, not brew's upstream 0.12.0 — the upstream build lacks the built-in
    `esp_usb_jtag` (USB-Serial-JTAG) interface driver. Build: `cmake -B build -DCMAKE_BUILD_TYPE=Release
    -Duse_internal_jimtcl=ON -DGCC_WERROR=OFF` then `cmake --build build -j` (the `GCC_WERROR=OFF` is
    needed for an AppleClang VLA-folding warning in `src/target/xtensa/xtensa.c`; re-clone the `jimtcl`
    submodule if a stale dir blocks `git submodule update`).
  - Drive it over the **telnet console** (port 4444), not `-c "cmd"` chaining (which exits early after
    `init` in this build).
  - The telnet prompt is **`> `**, not `-> `; the console also emits telnet IAC negotiation bytes on
    connect (harmless to skip) and **prints a `> ` after every line** of multi-line output — so a client
    must drain until a **quiet period**, not match the first prompt.
  - `dump_image` is **`dump_image <filename> <address> <size>`** (filename first), and it is **silent for
    the whole read** — detect completion by polling the file size, not the console.
  - **Do not call `init`** — it performs a hardware reset and would wipe the kept-alive buffer. The target
    is already examined at OpenOCD startup, so `halt` → `dump_image` → `resume` is the whole sequence.
  - The RGB565→RGB888 decode must honour `LV_COLOR_16_SWAP`: when it is 1 the pixel is stored
    **low-byte-first** (`p = data[i] | (data[i+1] << 8)`); getting the swap backwards renders a magenta
    background instead of the dark theme.
  Full symptom/cause/fix: [troubleshooting/openocd-telnet-memory-read.md](troubleshooting/openocd-telnet-memory-read.md).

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

### Option B: Local Python (needed for USB flashing)

Requires Python **3.11+**. The CLI lives in an isolated Python environment.

**Look for an existing environment first — don't create a new one if one already works.** Check the
project and parent directories for a virtual environment (`.venv/`, `venv/`, or `env/`, identified by
a `pyvenv.cfg` inside) that has `esphome` installed, and reuse it; build and flash with its `esphome`
(e.g. `.venv/bin/esphome ...`). For this project the environment is the `.venv/` at the repo root
(created locally, gitignored). Only create one if none exists:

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

2. Validate and build (using the local `.venv` from the project or a parent directory — see Build
   environment above):

   ```sh
   .venv/bin/esphome config   config/test.yaml   # schema validation
   .venv/bin/esphome compile  config/test.yaml   # build firmware
   .venv/bin/esphome run      config/test.yaml --device /dev/ttyACM0   # compile + flash + logs
   ```

   The ESP32-S3's USB serial port appears as `/dev/ttyACM0` on Linux (macOS: `/dev/cu.usbmodemXXXX`).
   `esphome upload config/test.yaml --device ...` flashes the pre-built binary without recompiling (there is
   no `esphome flash` command in 2026.9.1). `compile --only-generate` is handy for checking the generated C++
   without a full build.

3. The pure `ClimateViewModel` has host tests (`tests/`) — `view_model.cpp` has no ESPHome/LVGL includes, so
   they compile and run natively:

   ```sh
   clang++ -std=c++17 -I components/climate_display tests/view_model_test.cpp \
       components/climate_display/view_model.cpp -o /tmp/view_model_test && /tmp/view_model_test
   ```

4. Build artifacts land in `.esphome/` (next to the config) — already gitignored.

## Repository layout (target)

```
.
├── AGENTS.md
├── LICENSE
├── example.yaml             # full reference consumer config (CrowPanel; validated)
├── components/
│   └── climate_display/     # the component (this repo's main deliverable)
│       ├── __init__.py
│       ├── climate_display.h
│       ├── climate_display.cpp
│       ├── view_model.h
│       ├── view_model.cpp
│       ├── dial_view.h
│       ├── dial_view.cpp
│       ├── screenshot.h
│       └── screenshot.cpp
├── tools/
│   └── screenshot.py        # dev-only host script: read the buffer over JTAG (OpenOCD) → PNG
├── tests/
│   └── view_model_test.cpp  # host tests for the pure view model (no ESPHome/LVGL): compile + run natively
├── troubleshooting/         # collected gotchas: symptom → root cause → fix (see its README index)
├── config/                  # local test configs (gitignored)
├── .venv/                   # local Python build env (gitignored)
└── .esphome/                # build cache (gitignored)
```

## References

- [External Components](https://esphome.io/components/external_components/)
- [Component Architecture (dev docs)](https://developers.esphome.io/architecture/components/)
- [Development environment (dev docs)](https://developers.esphome.io/contributing/development-environment/)
- [Installing ESPHome](https://esphome.io/install/) · [Docker](https://esphome.io/install/docker/) · [CLI](https://esphome.io/guides/cli/)
- [Climate component](https://esphome.io/components/climate/) · [LVGL component](https://esphome.io/components/lvgl/)
- [Native API component](https://esphome.io/components/api/) — see the `homeassistant_states` / `homeassistant_services` options and the `CustomAPIDevice` API in [`custom_api_device.h`](https://github.com/esphome/esphome/blob/dev/esphome/components/api/custom_api_device.h)
- [LVGL widget registry](https://github.com/esphome/esphome/blob/dev/esphome/components/lvgl/schemas.py) (`WIDGET_TYPES`) and the [`WidgetType` base class](https://github.com/esphome/esphome/blob/dev/esphome/components/lvgl/widgets/__init__.py)
- [Elecrow CrowPanel 2.1inch HMI](https://github.com/Elecrow-RD/CrowPanel-2.1inch-HMI-ESP32-Rotary-Display-480-480-IPS-Round-Touch-Knob-Screen) — reference hardware; see its [`example/esphome`](https://github.com/Elecrow-RD/CrowPanel-2.1inch-HMI-ESP32-Rotary-Display-480-480-IPS-Round-Touch-Knob-Screen/tree/master/example/esphome) for board-specific config
