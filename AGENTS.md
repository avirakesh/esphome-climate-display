# esphome-climate-display

An [ESPHome external component](https://esphome.io/components/external_components/) that renders the state of a
Home Assistant climate entity on an ESP32/ESP8266 display.

> **Status:** implementation in progress. The component (a Material-3-style radial thermostat with a
> local `mock` mode for panel testing, plus the standby dimming/wake cycle) and the CrowPanel example
> configs are built and compile clean (`esphome compile`, ESP-IDF/esp32s3, against ESPHome
> **2026.11.2** / LVGL 9.6.0, zero warnings). On-panel status:
>
> - **CrowPanel 2.1" (reference):** flashed, currently running a real-HA config; the standby dim → wake
>   cycle was verified with a 45 s timeout. First real-HA field test done: HA integration/offline diagnosis
>   and mode/fan-mode control verified on the panel; it surfaced the setpoint service-parameter bug (fixed —
>   troubleshooting/setpoint-calls-silently-dropped-by-ha.md; the pair-send fix awaits on-panel
>   re-verification).
> - **CrowPanel 1.46" HMI (second test panel):** ESP32-S3, 360×360 round, SPI `mipi_spi`/ST77961 (the
>   deprecated `ili9xxx` platform's CUSTOM-mode init sequence ported command-for-command, JTAG
>   screenshot-diff verified); test config
>   `config/test-146.yaml` (one of this repo's local, gitignored test configs). Runs the component in
>   mock mode end-to-end (JTAG screenshot verified the
>   rescaled dial, mode/fan cards and center stack at 360 px) — the first exercise of the off-design
>   rescale path, which surfaced the canvas draw-buf use-after-free (fixed —
>   troubleshooting/canvas-drawbuf-freed-before-repoint.md). The board's ambient WS2812 ring is wired into
>   the component (`ambient_light:` action LEDs, verified breathing on-panel in mock mode); that
>   integration surfaced two board gotchas, both fixed and documented
>   (troubleshooting/on-boot-priority-drops-component-writes.md,
>   troubleshooting/led-ring-rail-at-boot-garbles-lcd.md). Same board verified the `rotation:` tilt
>   compensation (§1): mock-mode JTAG screenshot shows the dial-gap edges shifted exactly +3° with
>   `rotation: 3.0` — the bench value this unit needs (its glass sits ~3° CCW in the bezel); the 2.1"'s
>   real-HA config awaits its own tuned value. The same board later showed every-boot "stripes + a ghost
>   of the dial's digits" with a byte-clean JTAG framebuffer — diagnosed as **LCD image retention** from
>   hours of static mock content, not a boot/firmware fault
>   (troubleshooting/ghost-image-after-long-static-display.md); the mitigation is the new
>   `pixel_shift_interval:` burn-in wiggle (implemented; on-panel proof: a `3s`-interval build captures
>   byte-equal to the baseline translated exactly (0,2), and the default 1min build captures
>   byte-identical to it) and the unit itself recovered — ~45 min of a max-backlight color cycle left
>   the flat dark field perfectly clean. The 2.1" field unit then showed thin light lines inside the
>   rim that jumped with the wiggle phase: re-diagnosed (JTAG framebuffer, config matrix) as LVGL
>   leaving ~4 px of stale un-repainted columns/rows when a box flush with the panel edge shifts —
>   panel-class-independent, the earlier windowed-SPI attribution retracted. The wiggle is now
>   **opt-in** (default 0s) and, when on, the widget auto-insets a flush box to a 4 px edge margin
>   (`DialView::autoinset_wiggle_box_`; 1.46" bench: 100% + wiggle → one 360→352 correction with a
>   screenshot byte-identical to the manual-352 recipe, an already-inset box untouched; examples
>   back to 100%) — troubleshooting/pixel-shift-shows-thin-edge-lines.md; on-panel re-verify the
>   2.1"'s wiggle with the auto-inset when convenient).
> - **Delta highlight arc** (new, §1): on-panel verified on the 1.46" — mock-mode JTAG screenshot
>   (heating, current 22.5 vs target 24.0) shows the delta segment on the ring between the
>   current-temperature pip and the setpoint handle, drawn above the zone arcs in the zone's own
>   brighter tint (heat red below the setpoint, cool blue above). Restricted to the colored zone
>   arcs (never over the bare track): the rule now lives in the view model (`delta_highlight()`) and
>   the full case matrix — heat/cool both sides, heat_cool band, setpoint-less modes, missing
>   current/setpoint, optimistic dial-across-current, mode preview, and mock heat/cool/heat_cool
>   session walks — is host-tested (tests/view_model_test.cpp); on-panel captures stay byte-identical
>   across the extractions. The README hero (`docs/images/thermostat-heatcool-heating.png`) is a
>   1.46" capture of a
>   mock `heat_cool` session pinned to demo.jpg's state (23.0 · 24.5 band, current 21.0 → the delta arc
>   and heating glow on show; dial at `rotation: 0` — the JTAG capture reads the framebuffer, where the
>   bench unit's tilt compensation would show up as a crooked dial).
>
> This file is the working document for the project (agent-facing); the user-facing README lives at
> README.md — keep it in sync with AGENTS.md.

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

## Commit messages

- **Follow the pattern of the existing commits** (`git log` is the reference): capitalized imperative subject
  (no scope prefix, no trailing period), a prose body wrapped at ~72 characters explaining what changed and
  why it matters, and the `Co-Authored-By:` attribution trailer.
- **Describe the change and its guarantees, never the process that produced them.** The message states what
  now works, what rule enforces it, and why it matters — no review/audit/debug history ("the audit caught…",
  "verified by…", "the reported bug…"). Same house rule as code comments: document invariants, not provenance.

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
back to the same subscriptions. When the knob goes idle for 5 minutes the device dims its backlight (standby);
any input wakes it.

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
- **Basic control (two-way).** The device is also a basic remote:
  - **What it controls:** mode selection (the entity's `hvac_modes` attribute; the configured `hvac_modes`
    list is only the startup fallback), fan mode selection (the entity's `fan_modes` attribute; fan control
    only exists when the entity exposes fan modes — the configured `fan_modes` list is the startup fallback,
    empty by default, and also the only source in mock mode) and setpoint adjustment — a single target
    setpoint in `heat`/`cool`, or the low/high pair in `heat_cool`. No setpoint is settable in the other
    modes (per the HA climate docs: `auto` "cannot set a temperature", `dry` targets humidity,
    `fan_only`/`off` have none) — those modes show no setpoint control at all. Full remote (preset
    controls) is out of scope for now.
  - **How:** the actions go through `CustomAPIDevice::call_homeassistant_service()` — `climate.set_hvac_mode`,
    `climate.set_fan_mode`, or `climate.set_temperature` with the **action's own parameter names** —
    `temperature`, or `target_temp_low` / `target_temp_high` sent as a pair (the untouched bound rides
    along, like HA's dual-setpoint dial); *not* the attribute names — see
    [troubleshooting/setpoint-calls-silently-dropped-by-ha.md](troubleshooting/setpoint-calls-silently-dropped-by-ha.md))
    — gated by `homeassistant_services: true` in `api:`.
  - **The round trip closes itself:** HA executes the action, the entity changes, and HA pushes the new
    state back to the same `subscribe_homeassistant_state()` callbacks — nothing is polled. The push takes
    ~1 s to land, so the committed value is displayed optimistically (by the view model's pending override,
    see section 2) until the confirmed state arrives.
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
    Install docs should pin an ESPHome version (external components always should); the supported
    line is declared in `lvgl_compat.py` (see the version-tolerance decision below).
  - Fallback if the widget registry proves awkward: plain component that builds LVGL objects in C++ and
    attaches them to the active screen via `LvglComponent::get_screen_active()` (option E of the
    internals report, incl. the page-switch caveat: re-attach, or ride the display's persistent
    top/bottom layers via plain LVGL calls).
- **Version tolerance (decided 2026-11-20; full analysis:
  [`docs/esphome-internals-dependencies.md`](docs/esphome-internals-dependencies.md)).** Full
  ESPHome-version independence is off the table — widget registration rides LVGL's private Python
  machinery, the bundled LVGL version is pinned by the `lvgl:` component, and external components
  have no min-version mechanism. The approach:
  - Maintain a **declared, tested supported line** (`lvgl_compat.SUPPORTED_FROM/THROUGH`, currently
    **2026.9.0–2026.11.2**) and **stay on the latest ESPHome release by default** (decided 2026-11-20):
    a new release is certified by full compile plus an on-device cross-build screenshot diff on the
    reference panel, then the line is extended.
  - 2026.11.0 was certified this way (2026-11-20); it needed one component fix —
    [troubleshooting/screenshot-png-colors-scrambled.md](troubleshooting/screenshot-png-colors-scrambled.md)
    — and bumped the bundled LVGL 9.5→9.6, so gate C++ on `LVGL_VERSION_MAJOR/MINOR`.
  - 2026.11.1 was certified this way (2026-11-29): a patch release touching none of this component's
    surfaces (LVGL still 9.6.0, its Python internals untouched — `lvgl_compat.py` imports all green),
    configs + compiles of both test panels clean, and the cross-build screenshot diff on the 1.46"
    (2026.11.0 vs 2026.11.1, same config/mock state) came back **byte-identical** (259200/259200
    framebuffer bytes equal).
  - 2026.11.2 was certified this way (2026-12-05): a patch release whose only two LVGL changes both sit
    off this component's surfaces (`encoders.py` — the native LVGL indev this widget does not use — and
    the draw-buffer allocation rounding inside `lvgl_esphome.cpp`; LVGL still 9.6.0, the `api:`/`light:`/
    `number:`/input components the widget consumes are byte-identical between the two releases — wheel-
    level diff), `lvgl_compat.py` imports all green, configs + compiles of both test panels clean, and the
    cross-build screenshot diff on the 1.46" (2026.11.1 vs 2026.11.2, same config/mock state) came back
    **byte-identical** again (identical PNG hashes). The `transparency_key` redaction warning below was
    re-checked: still present in 2026.11.2, removal still slated for 2026.12.0.
  - Implemented: the internals surface is minimized (no codegen-time display-config read — the geometry
    seeds from the design base and `DialView::apply_box_` corrects at first layout); internals-dependent
    dev features are soft-gated (the screenshot's snapshot `lv_use` degrades to a warning, never a
    config error); every internals import is aggregated in `lvgl_compat.py` — the one file that fails
    on an upgrade that moves a symbol, and the first thing to fix; every firmware-side LVGL version
    fork is aggregated in its C++ mirror `lvgl_compat.h`.
  - Open: a multi-version config+compile matrix certifying the line (option D); new `lvgl_compat.h`
    branches at each observed LVGL API fork (the 9.5→9.6 ones — flag setters, RGB565 byte order,
    `lv_color_t` channel access — are in); and a "works with ESPHome …" statement in the README/example configs.
- **UI: a Material-3-style radial thermostat.**
  - **The dial:** a 270° temperature dial with setpoint handles (one handle in `heat`/`cool`, low and high
    handles in `heat_cool`, none in the setpoint-less modes `auto`/`dry`/`fan_only`/`off`), a solid
    translucent white current-temperature pip on the ring (uniform fill at ~70% opacity, 9 px
    design diameter, the arc reads through it; above the zone arcs, below the handles), and a
    **delta highlight**: a bright arc on the ring between the
    displayed setpoint and the current temperature — the reference screenshot's delta segment between
    the orange handle and the white pip (how far off the room is, at a glance). It carries the
    **brighter ring tint of the zone it lies on** (`RING_HEAT_COLOR` below the setpoint,
    `RING_COOL_COLOR` above — same rule in `heat_cool`: below-low is heat-tinted, above-high
    cool-tinted), so it reads as a brighter section of that zone's arc, never a foreign color.
    Shown **only where a colored zone arc lies under the current** — below the setpoint in `heat`,
    above it in `cool`, outside the low/high comfort band in `heat_cool` (running to the
    handle on that side, the gap the system works to close) — never over the bare track
    (existence gates read the raw mode, exactly what the view branches on, so a mode
    preview never names a highlight while HA's mode carries no setpoint control).
    That is the naming rule's predicate; the *drawn* endpoints follow the gliding handle
    exactly as the zone-arc endpoints do, so mid-glide frames sweep with the arc.
    It is a third zone-shape arc
    (`DialView::delta_arc_`) whose **rule is pure view-model state** — `ClimateViewModel::delta_highlight()`
    names the setpoint and side (host-tested matrix, incl. mock sessions); the view's `write_zone_arcs_`
    section only draws what it names — same drawn-temperature (glide-following) endpoints, same span
    gating (`ZonesCache.delta_lo/hi`) plus a gated tint switch (`delta_tint`), hide/show via
    change-guarded flag writes — created after the heat/cool arcs so it draws above them, below the pip
    and handles, which cap its rounded ends.
  - **The background:** fixed dark (`#161616`, the track a darker `#0F0F0F`) carrying a **state glow**:
    when the HVAC action is heating/cooling/drying/fan, a soft wash tints the dial's center behind the
    center stack, brightest at the panel center and fading to nothing just inside the ring (heating
    red `#883F35`, cooling blue `#095677`, drying amber, fan light grey `#9E9E9E`; hidden for
    idle/off/unknown). The bake computes it **per pixel** straight into the RGB565 buffer: a linear
    alpha falloff from the center to `glow_reach`, re-encoded with 4×4 Bayer ordered dithering so the
    faint tail doesn't band on the 565 grid. (A *live* radial-gradient object instead trips the task
    watchdog, and the first recipe — stacked solid-fill disks — showed a visible concentric staircase;
    both are why the falloff is baked:
    [troubleshooting/full-panel-radial-gradient-watchdog.md](troubleshooting/full-panel-radial-gradient-watchdog.md).
    The whole background — panel fill + glow + dial track — is one RGB565 image per glow variant, shown
    through a canvas: live full-panel arcs make interaction sluggish (every partial refresh re-draws
    them). Bake staging: fill, flush the layer, glow pass, then the track — queued canvas layer tasks
    only run at `lv_canvas_finish_layer`, so direct pixel writes must sit between flushed passes.)
  - **The center stack** (per the design reference screenshot — kept locally in the gitignored
    `config/`, not in the repo; the checked-in
    `docs/images/thermostat-heatcool-heating.png` shows the same
    layout): the HVAC action above the current temperature (large digits, with the smaller decimal
    digit and the °C unit stacked in a right-hand column, ink-aligned via the font's glyph metrics),
    and the target (or the low–high range, "22.0 · 26.0") below it in a row. The HVAC mode and the fan
    mode (when the entity exposes fan modes) sit in filled rounded-rectangle cards in the dial's
    bottom gap — the mode at the reference's "−"
    position (left) and the fan at its "+" position (right), centered as a pair (the mode card centers
    alone while the fan card is hidden). A red "HA offline" pill shows when the API is disconnected.
  - **Fonts:** the center-stack text uses five optional fonts (`font`, `font_decimal`, `font_unit`,
    `font_text`, `font_chip` for the mode/fan card labels; the 2.1" example config defines Roboto
    98/40/32/27/20 scaled from the screenshot's Montserrat — Roboto's tabular default digits keep the
    temperature group from re-centering as digits change). With the optional `font_mode_icon` set, the
    mode card shows a colored **Material 3 icon** instead of its text label (falling back to text for
    unmapped modes) and the fan card prefixes its text with a neutral Material 3 fan glyph (`mode_fan`,
    or `mode_fan_off`
    while the fan mode is off). Material Symbols codepoints mapped per HVAC mode: flame for `heat`,
    snowflake for `cool`, power for `off`, a red flame + blue snowflake pair for `heat_cool`, the
    auto_mode sparkle-circle for `auto`, air for `fan_only`, a yellow sun for `dry`; tinted with the
    handle-ring zone colors, `off` dim, `dry` amber, the rest neutral. The example configs pull the
    icon font straight from Google's material-design-icons repo via the font component's URL source
    (nothing vendored; first build downloads the 15 MB variable TTF and caches it — ESPHome 2026.9.1
    has no axis pinning, so the default, outlined instance renders; to get filled icons or offline
    builds, bake a static FILL=1 subset with fontTools instancer+subset and point `file:` at that).
  - **Range:** the dial's temperature range follows the entity's `min_temp` / `max_temp` (pushed from
    HA), falling back to the configured `min_temperature` / `max_temperature`. Preset mode is out of
    scope (follow-up, mainly useful on bigger panels).
  - **Tilt compensation:** the optional `rotation:` option (signed degrees, clockwise positive,
    default 0, capped at ±45° — a quarter turn is the display's own `rotation:` job) pre-rotates
    the whole widget (background bake and live objects alike) in the framebuffer, canceling a
    glass seated a few degrees off in its round bezel: the framebuffer renders straight, only the
    glass is crooked. It rides LVGL's object transform style on the widget root (whole-subtree
    layer, staged per refresh area; pivot pinned to center), is a per-physical-unit tuning value,
    and costs nothing when unset (codegen emits no setter).
    → [troubleshooting/display-appears-rotated.md](troubleshooting/display-appears-rotated.md)
  - **Burn-in pixel shift:** the optional `pixel_shift_interval:` option (**opt-in — default `0s`,
    off**) nudges the whole widget 2 px along a four-step square — a static dial pinned to the same
    panel cells for hours fatigues the LCD cells into visible image retention (ghost digits + stripes on
    every later boot, JTAG-clean; the 1.46" bench unit proved this the hard way). The phase is pure
    in `now` (`ClimateViewModel::pixel_shift`, host-tested; no state to drift); the wiring feeds it
    to `DialView::set_pixel_shift` every housekeeping tick, equality-gated like every other write.
    It rides LVGL's translate style (object transform, composes with `rotation:`, no pivot involved,
    partial refreshes stay area-proportional). The 2 px step is invisible because the page background
    matches the bake's `#161616` (the light-band fix); screenshot baselines stay valid since sessions
    sit at phase (0, 0) unless the wiggle is opted into. Scope: retention is edge-driven and the
    wiggle breaks edge dwell, not the uniform (invisible) interior aging of wide features; it is a
    defense against recoverable LCD image retention, not OLED burn-in; standby dimming is the
    layered second defense (full caveats in the entry's "What the wiggle does — and does not —
    defend against" section). The trigger, on every panel class: a widget box flush with an edge
    plus a non-zero shift phase — a position move via `lv_obj_set_x/y` behaves identically, so it
    is the flush edge, not the translate style (the earlier windowed-SPI window-boundary
    explanation is retracted). **The component self-corrects:**
    `DialView::autoinset_wiggle_box_` runs on the first settled box — any edge the square can move
    toward (+x/+y only) with less than `WIGGLE_EDGE_MARGIN` (4 px, the observed band width) of
    clearance shrinks the widget by twice that margin, symmetric on the axis; with an `align:`
    style LVGL recenters on its own (`lv_obj_set_x` is then an *offset* on top of the aligned
    position and would double-count, so position is only set without one); once per boot, because
    a rotated content box overflowing a scrollable page shifts child coordinates and repeated
    measuring chases that wobble. Bench: 100% + wiggle → one 360→352 correction, screenshot
    byte-identical to the explicit-352 config at phase (2,2); an already-clear box is left alone.
    → [troubleshooting/pixel-shift-shows-thin-edge-lines.md](troubleshooting/pixel-shift-shows-thin-edge-lines.md)
    → [troubleshooting/ghost-image-after-long-static-display.md](troubleshooting/ghost-image-after-long-static-display.md)
- **Input: two — rotary and press — drive one selection state machine.** The reference board has a
  rotary encoder and a knob-press switch. The two inputs are interchangeable
  front ends for a single `IDLE` → `HIGHLIGHT` → `SELECTED` state machine (implemented in the pure
  `ClimateViewModel`):
  - `IDLE` — nothing is highlighted. Rotation starts highlighting the first control.
  - `HIGHLIGHT` — one control is highlighted (outlined). Rotation cycles the highlight to the next control;
    press selects the highlighted control.
  - `SELECTED` — one control is selected (solid white outline; the mode/fan cards brighten their fill, and
    the setpoint handles show a colored **center dot** in the handle's ring color — the handles never change
    size, the outline/dot cues carry focus alone). Rotation nudges its value: **every detent commits
    immediately** (one HA service call per detent) and the committed value is displayed **optimistically** —
    the view model holds a pending override for the focused control until HA's confirmed push for that
    attribute lands (any push for it confirms or overrides the override), the focus moves, or HA disconnects.
    Consecutive detents build on the override, so a fast turn advances one step per detent with no snap-back
    to the stale pushed value (the earlier 500 ms-accumulated commit + revert-to-authoritative display jumped
    visibly against real HA's ~1 s round trip; mock mode hides this because intents apply synchronously).
    Press returns to `HIGHLIGHT`; the in-flight override stays displayed until confirmed, so a quick unselect
    never reverts the dialed-in value.
  - **Push-driven setpoint moves glide; local ones snap.** When an HA push moves a displayed setpoint
    (changed in the app, or a push overriding a dialed-in value), the setpoint handle and its zone-arc endpoint
    ease along the ring to the new angle — an `lv_anim` per setpoint dot in `DialView` (~250 ms ease-out) tweening a
    fixed-point temperature (0.1 °C units) that drives handle and arc together, retargeting from the dot's current
    angle when a second push lands. Encoder commits stay instant 1:1 snaps (the knob must feel tied to the handle).
    The provenance is view-model state: each setpoint control carries a `SetpointSource` — `LOCAL` set by an
    optimistic commit, `PUSH` by a setpoint setter (HA push; the mock's local intent-apply counts as `PUSH` but
    confirms the same value, so it never visibly moves) — read by `place_ring_dot_` (host-tested).
  - The selectable controls depend on the HVAC mode: the mode card plus the single target handle in
    `heat`/`cool`, or the mode card plus the low/high handles in `heat_cool` — no setpoint control in
    the setpoint-less modes (`auto`/`dry`/`fan_only`/`off`, whose target row the view hides too) —
    plus the fan card when the entity exposes fan modes. The rotation cycle leads with the temperature:
    setpoint handle(s) first (low/hot before high/cold), then the mode card, then the fan card.
    After 30 s without any input the display returns to `IDLE`.

  The C++ widget consumes the `rotary_encoder` sensor and the press `binary_sensor` directly (the pattern
  Elecrow's own ESPHome examples use). LVGL's native focus-based `encoders:` indev is a possible alternative
  but not used.

  **Standby (display dimming):**

  - After 5 min without encoder/press input (`standby_timeout`, 0 disables) the view model enters a
    `standby` state that overlays the interaction states — the only visible difference is the backlight:
    the optional `backlight:` light entity (the panel backlight light, e.g. monochromatic over the LEDC
    output) is driven to `standby_brightness` (default 51/255).
  - Any input wakes to `IDLE` and the wake input itself is consumed (it does not start the highlight
    cycle or select); the wake restores `active_brightness`, or the level the light had before dimming
    when no active level is configured (with `active_brightness` set, the widget *owns* the active level
    and drives the light to it continuously).
  - Both levels are an absolute int 0-255 (HA brightness scale). `active_brightness_number` /
    `standby_brightness_number` instead carry each level on a **number entity of the device itself**
    (`cv.use_id(number.Number)`, declared `platform: template` 0-255 with `restore_value: true` — HA
    shows a slider, automations have a target): the widget listens via `add_on_state_callback`, feeds the
    same view-model setters and re-applies the level immediately, even while dimmed — **locally**, so the
    levels work with HA disconnected and in mock mode too. A bound number owns its level from its first
    publish (`setup()` pushes the initial/restored value); out-of-range values clamp.
  - **Ordering rule: the standby level never exceeds the active one** — static int pairs fail config
    validation (`standby_brightness must not be higher than active_brightness`), and `standby_brightness()`
    returns the *effective* value capped at the active level (raw kept, so raising active uncaps;
    number-fed pairs can invert at runtime and are covered by the cap alone).
  - The standby timeout anchors on user input only (`last_user_input_`, separate from the idle timeout's
    `last_input_time_`): HA state pushes and the idle-timeout `set_state_` never delay standby.
    Number-driven light commands are deferred until the component setup pass completes
    ([troubleshooting/number-publish-in-setup-crashes-light.md](troubleshooting/number-publish-in-setup-crashes-light.md)).
  - Dim/restore rides `LightState::turn_on().set_brightness(...).perform()` (guarded `USE_LIGHT`;
    equality-gated against a last-applied cache, and skipped while the light is off, so an
    externally-off backlight stays off and a re-lit one is re-driven).
- **Ambient action LEDs:**
  - The optional `ambient_light:` widget option (any light entity; on the 1.46" the WS2812 ring —
    8 pixels on GPIO48, `esp32_rmt_led_strip`) tracks the HVAC action: the built-in `pulse` effect (the
    breathing look) on the heating color while `heating`, on the cooling color while `cooling`,
    `turn_off` for every other action (idle/off/fan/dry/unknown, pre-first-push). Driven from the
    housekeeping poll (`sync_ambient_`, equality-gated against a last-commanded cache like the
    backlight), so it follows real HA pushes and mock mode alike.
  - The cue is configurable on both axes: the effect name is `ambient_effect` (default `pulse`, matched
    case-insensitively against the light's effects — an `addressable_lambda` "spin" (rotating dark
    pixel, tinted by the action color) is mock-verified on the 1.46"), and the colors are
    `ambient_heat_color` / `ambient_cool_color` (a CSS color name or `0xRRGGBB`, validated/resolved by
    the light component's color helper — see `lvgl_compat.py` — defaults orange/red `0xFF4D1A` and blue
    `0x1A8CFF`, stored as `0xRRGGBB` members and split into the light's 0.0–1.0 RGB channels at command
    time). The level is `ambient_brightness` — an int 0-255 (HA scale) — or `ambient_brightness_number`,
    binding one of the device's own number entities (same option shape as the backlight levels'
    `*_brightness_number` options; unset leaves the light's own level alone, one set from HA stands).
  - It lives in the wiring layer, not the view model (unlike the backlight it has no dim/wake state
    machine); a number publish calls `sync_ambient_()` directly (like the backlight bindings call
    `sync_standby_()`), and the equality gate covers `(action, level)` so a level move re-commands
    mid-action — while a level-only change to an already-off ring is absorbed silently for the next cue.
    The levels being local numbers (not HA subscriptions), mock mode drives them too
    ([troubleshooting entry on the setup-phase gate](troubleshooting/number-publish-in-setup-crashes-light.md)).
  - Board-side, the 1.46" ring has a **power gate transistor on GPIO17** that must be HIGH for the pixels
    to light, and that rail must come up only *after* panel init — verified on-panel (mock mode: ring
    breathes orange/red while heating); see
    [troubleshooting/on-boot-priority-drops-component-writes.md](troubleshooting/on-boot-priority-drops-component-writes.md)
    and [troubleshooting/led-ring-rail-at-boot-garbles-lcd.md](troubleshooting/led-ring-rail-at-boot-garbles-lcd.md).
- **Reference hardware: [Elecrow CrowPanel 2.1inch HMI](https://github.com/Elecrow-RD/CrowPanel-2.1inch-HMI-ESP32-Rotary-Display-480-480-IPS-Round-Touch-Knob-Screen).**
  ESP32-S3R8 (8 MB PSRAM, 16 MB flash), 2.1" round 480×480 IPS, **ST7701S** RGB-parallel panel with SPI
  command channel, **CST816**-family capacitive touch, rotary encoder, knob-press switch, PCF8574 I²C
  expander for panel control lines. The vendor ships [ESPHome examples](https://github.com/Elecrow-RD/CrowPanel-2.1inch-HMI-ESP32-Rotary-Display-480-480-IPS-Round-Touch-Knob-Screen/tree/master/example/esphome)
  (display init, touch, LVGL UI) — the example config builds on those.
  - The component is *transport*-agnostic (LVGL runs on any `display:` platform) and **size-agnostic**:
    `DialGeometry` scales every dimension from the 480 px design constants to the widget's box —
    seeded at build time from the design base (`CLIMATE_DISPLAY_BASE_SIZE`) and
    corrected at runtime to the widget's resolved box; a non-square box inscribes the dial and bakes
    the glow across the full box. The remaining size coupling is fonts: the text fonts are user-supplied
    compile-time sizes, so a scaled widget needs its font sizes scaled with it (pairing note to document
    in the example configs/README). The board details below drive only the example config and the local test
    target.

**Still open:** none — all design items decided, and the component is implemented (see section 4 for the
version-specific findings that shaped it; the version-tolerance decision is in section 1). The UI can be
exercised without a real HA server via the widget's
`mock: true` option (a local HA simulation). Remaining
work: finish the real-HA on-panel verification (the first field test verified HA integration and
mode/fan control; re-verify the setpoint pair-send fix; the brightness levels now ride the device's own
number entities — mock-mode verified on the 1.46", real-HA verification pending), stand up the multi-version config+compile matrix
(internals report option D — the README already states the supported line); verify the push-driven
setpoint glide on-panel (real HA push moving a setpoint — and its frame cost while the zone arcs
sweep, the known heavy-refresh area per the baked-background decision). The user-facing README
exists (README.md) — keep it in sync as the project evolves.

**Backlog (tracked, to tackle later):**

- **ESPHome version-matrix CI** (internals report option D). A standing job — GitHub Actions with the
  `ghcr.io/esphome/esphome:<tag>` images — running `esphome config` and `esphome compile` of a
  **checked-in** stand-in test config (the local `config/` dir is gitignored, so the job needs its
  own config, e.g. one of the example configs pointed at the local `components/`) across a ladder of
  ESPHome versions (at least: the `SUPPORTED_FROM` floor and the current release), so the version
  line declared in `lvgl_compat.py` gets mechanically
  re-verified on every release instead of the manual one-off it was for 2026.11.0. The on-device leg
  (the cross-build screenshot diff over JTAG, `tools/screenshot.py`) needs the bench panel and stays
  manual at bump time — it is what catches the silent-behavior class the compile cannot see.

### 2. Component structure

Per the [external components docs](https://esphome.io/components/external_components/), components for a
git-hosted repo live under a `components/` directory:

```
components/
└── climate_display/
    ├── __init__.py             # widget registration (WidgetType subclass), config validation
    ├── lvgl_compat.py          # the single aggregation point for ESPHome LVGL-internals imports (Python side)
    ├── lvgl_compat.h           # the single aggregation point for LVGL version forks (C++ side)
    ├── climate_display.h/.cpp  # wiring layer: HA subscriptions, service calls, input plumbing
    ├── ha_payload.h/.cpp       # pure HA state-payload parsing (Python-repr lists, float-or-NaN) - host-tested
    ├── view_model.h/.cpp       # pure state machine: climate state + interaction/standby state + brightness levels + pixel-shift phase + intents
    ├── dial_geometry.h/.cpp    # pure geometry: every pixel dimension, scaled from the 480 px design constants
    ├── dial_view.h/.cpp        # the LVGL view: dial arc, temp pip, setpoint handles, labels
    ├── baked_background.h/.cpp # pre-baked state background: RGB565 panel bakes per glow tint + draw-buf lifetime
    ├── center_stack.h/.cpp     # the center texts: action/temp/target/pill, fonts + ink-metric placement
    └── screenshot.h/.cpp       # dev-only: one-shot capture of the screen to a kept-alive buffer (compile-switched)
```

- **Python side (`__init__.py`):** subclass `WidgetType` to register the `climate_display` LVGL widget type.
  Schema takes the climate `entity_id`, the optional inputs `encoder` (a `rotary_encoder` sensor id) and
  `press_button` (a `binary_sensor` id), plus knobs (temp step, min/max, `hvac_modes`, `fan_modes`,
  `rotation` (tilt compensation, see §1), `pixel_shift_interval` (burn-in protection, see §1), standby
  `backlight`/`standby_timeout`/`active_brightness`/`standby_brightness` plus the `*_brightness_number`
  bindings (`cv.use_id(number.Number)`) that carry the same levels on the device's own number entities,
  ambient `ambient_light`/`ambient_effect`/`ambient_heat_color`/
  `ambient_cool_color`/`ambient_brightness`/`ambient_brightness_number` (the ambient-only keys are
  rejected without `ambient_light`), optional `font`, optional `mock` for a local HA
  simulation, and optional dev-only `screenshot_after` — see the screenshot module below); the
  `required_component` hook requires the `api`
  component (the C++ `static_assert`s in `custom_api_device.h` catch missing `homeassistant_states` /
  `homeassistant_services` flags).
  Implementation shape (ESPHome 2026.11.0 — see section 4):
  - **All ESPHome-internals imports are aggregated in `lvgl_compat.py`** — the one version-anchored
    module (a supported-version-line constant with an out-of-range warning, a loud pointed error when a
    moved symbol breaks the import, and an optional `add_lv_use` that may be `None`). When an ESPHome
    upgrade moves an internals symbol, that file is the only place that fails and the first thing to
    update; never import LVGL's private modules directly elsewhere (internals-report option B). The
    C++ side has the same seam: **`lvgl_compat.h`** aggregates every bundled-LVGL version fork
    (currently the flag-setter helpers, `rgb565_data_swapped` and the `color_red/green/blue`
    channel getters) — never `#if` on the LVGL version
    in the view/wiring files.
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
  - Geometry seed: none at codegen — the C++ always starts from the 480 px design base
    (`CLIMATE_DISPLAY_BASE_SIZE` in `dial_geometry.h`) and the runtime corrective
    (`DialView::apply_box_`) re-seeds to the widget's resolved box at first layout, so an
    off-design panel pays at most one start-up re-bake, never a wrong layout. (The earlier
    codegen-time panel read was a pure optimization and was removed — internals-report option C.)
- **C++ side:** three layers, each with a single responsibility:
  - **`ClimateDisplay`** (derives from both `api::CustomAPIDevice` — the HA state/service channel — and
    `lvgl::LvCompound` — the LVGL object wrapper, the same base the built-in `LvPageType` uses) is the thin
    wiring layer. It owns the HA read/write channel and the input plumbing, but no rendering or interaction
    logic. `set_obj()` attaches the `DialView` and starts the housekeeping timer; `set_entity_id()` registers
    the state subscriptions (the generated code emits the setters after `set_obj`).
  - **`ClimateViewModel`** (pure C++ — no LVGL or ESPHome dependencies, and it takes `now` as a parameter)
    holds the climate state (authoritative: only ever set from HA state pushes) plus a single **pending
    override** — the optimistically-displayed value for the control being adjusted, set by each immediate
    commit and cleared by the matching HA push (which confirms or overrides it), a focus change, or
    disconnection — and the interaction state machine; the `displayed_*` queries fold the override in, and
    each write detent returns an `Intent` for the wiring. It also decides the **delta-highlight rule**
    (`delta_highlight()` → `DeltaHighlight`: when the ring highlight shows, to which setpoint, on which
    zone arc — only where a colored zone arc lies under the current) so the whole matrix is host-tested
    (incl. mock-session walks); `DialView` only draws it.
  - **`DialView`** owns the dial objects (zone arcs, the delta highlight arc, the
    current-temperature pip, setpoint handles, the mode/fan cards — filled
    rounded rectangles in the dial's bottom gap) and renders the view-model
    state, delegating two extractions to collaborators: the pre-baked state
    background (a **`BakedBackground`**, `baked_background.h/.cpp`:
    panel fill, a per-pixel state-glow falloff (linear alpha to
    `glow_reach`, Bayer-dithered RGB565 re-encode) and dial track, baked
    into one PSRAM RGB565
    draw buf per glow variant and shown through one canvas as the parent's
    first child — the plain variant bakes at attach as the guaranteed base,
    the heat/cool/dry bakes are lazy on first use so the eager PSRAM cost
    stays one buffer instead of four; an action change is a
    `lv_canvas_set_draw_buf` pointer swap, the canvas itself never hides
    because the track lives in the bake; the type also owns the draw-buf
    lifetime rule — see section 4) and the center stack (a **`CenterStack`**,
    `center_stack.h/.cpp`: the action label, the temperature group, the
    target row and the offline pill — the objects, their fonts, the
    text-write gating caches and the font-metric-derived placement; its
    pill is created last through `attach_pill` so LVGL's creation-order
    z-order keeps it above the cards, and a small public read surface —
    `action_y()`/`target_y()`/`digits_ink()`/label getters — feeds
    `warn_fit`'s overflow checks). `render()` gates every write against a
    cached last-drawn value: LVGL's setters always refresh (see section 4), so
    unchanged writes would repaint the whole dial on every encoder detent.
    A push-driven setpoint move is glided by a view-owned `lv_anim`
    (`glides_`, see §1): the gating cache keeps holding the **commanded**
    temperature while the anim runs, the tweened position lives on the glide
    slot, and every hide/cancel/snap path deletes the anim and realigns the
    dot before it can write again — so the object's position only ever lags
    the cache, never leads it (the sole-writer invariant extends to the
    anim's exec callback, which is the same section's owner; per frame it
    realigns the dot **and** rewrites the zone-arc endpoints through
    `write_zone_arcs_`, keeping handle and arc swept together).
    An `LV_EVENT_SIZE_CHANGED` on the parent records the widget's resolved box;
    the rebuild (geometry, object sizes/offsets, background re-bake, gating-cache
    reset — `apply_box_`) is deferred to the housekeeping poll until the box
    settles, never run inside the event
    ([troubleshooting/resize-rebuild-inside-layout-crash.md](troubleshooting/resize-rebuild-inside-layout-crash.md)).
    The **first** corrective rebuild places the center stack twice
    (`stack_placed_`): that pass measures label boxes, and the first time it
    runs before the new sizes have gone through a layout pass, so the initial
    draw places from stale measurements. A later rescale places from an
    already-settled box and takes the single pass.
    Center-stack placement (`CenterStack::relayout()`) is font-metric-derived:
    `action_y()`/`target_y()` place the action label and target row from the
    fonts' ink metrics plus two geometry ink-gap constants, so the vertical
    rhythm holds when the user's font sizes scale without proportional line
    heights (at the reference pairing the derivation reproduces the design
    offsets exactly; the geometry offsets are the no-metrics fallback).
    `pill_h_()` never shrinks the pill below its fixed-size default font.
    `warn_fit()` (2 s poll) warns once per
    distinct state when text or icons overflow the ring's inner circle or a
    mode/fan card — the fonts are compile-time constants, so the only fix is
    the YAML's `size:`s.
  - No `loop()` / ESPHome `Component` registration: a single housekeeping **LVGL timer** (100 ms poll) drives
    the idle timeout, the standby timeout (+ the backlight level sync,
    `sync_standby_`/`apply_backlight_`; brightness **number publishes** drive the same sync directly, on
    delivery — both syncs also skip while the component setup pass is still running, see
    [troubleshooting/number-publish-in-setup-crashes-light.md](troubleshooting/number-publish-in-setup-crashes-light.md)), the ambient action-LED sync (`sync_ambient_`, equality-gated), the burn-in pixel-shift feed (`ClimateViewModel::pixel_shift(now)` →
    `DialView::set_pixel_shift`, equality-gated), the connection poll (1 s) and the deferred dial
    rebuild (`DialView::poll_pending_box`), and a separate mock timer
    (1 s) advances the simulated temperature in mock mode (`lv_timer_create(cb, period, user_data)` in LVGL 9.5).
  - **Single-task invariant (load-bearing):** everything the component touches runs on ESPHome's one
    main-loop task — `LvglComponent::loop()` drives the LVGL timers, `APIServer::loop()` delivers HA state
    pushes, and the encoder/press callbacks fire from the input components' loops — so the view model, the
    view's caches and the LVGL object tree need no locking; any future code path that runs off that task
    (another core, an ISR, a task-based driver) must add synchronization.
  - **Lifetime invariant (load-bearing):** the widget object is built from `pstorage` in the generated
    `setup()` and lives until reboot — ESPHome never destroys widget objects — which is what makes the
    never-deleted LVGL timers (housekeeping, mock, screenshot; `user_data` is the object) safe. Any
    future teardown or widget recreation (e.g. page swapping) must delete the timers first.
  - **Read:** `subscribe_()` (called from `set_entity_id()`) subscribes to the bare state (HVAC mode) and the
    attributes `current_temperature`, `temperature`, `target_temp_low`, `target_temp_high`, `hvac_action`,
    `hvac_modes`, `fan_mode`, `fan_modes` and `min_temp` / `max_temp`. Each callback receives the value as a
    `StringRef` (parse floats where needed; `hvac_modes` / `fan_modes` arrive as a Python repr of a list — see
    section 4) and pushes it into the view model. Brightness **number bindings** (`set_*_brightness_number`)
    attach a state callback to the device's own number entities, feeding the same view-model setters
    (and seeding from the number's current state, so bind order relative to its setup() publish is moot).
  - **Write (any input):** each SELECTED detent emits its `Intent` synchronously (`encoder_tick`'s return —
    no accumulation window); the wiring refreshes the model's connection view from `is_connected()` right
    before the tick, so the commit's optimistic-override decision and `apply_intent_()`'s send/drop decision
    read one truth (the 1 s connection poll alone can lag behind reality); `apply_intent_()` calls the
    matching HA service —
    `climate.set_hvac_mode`, `climate.set_fan_mode`, or `climate.set_temperature` with the action's own
    parameter names (`temperature`, or the `target_temp_low` / `target_temp_high` pair — **not** the
    subscription attribute names) — via `call_homeassistant_service()`. In mock mode the intent is
    applied to the local simulated state instead, and the offline pill stays hidden.
  - The resulting HA state change comes back through the read subscriptions above; until it lands, the panel
    shows the view model's optimistic override for the control being adjusted (never polled).
  - The "HA offline" pill is shown/hidden from the connection poll (`is_connected()`, 1 s).
  - **Screenshot (dev-only, compile-switched):** the `screenshot_after: <seconds>` widget option compiles
    `screenshot.h/.cpp` in (guarded by `CLIMATE_DISPLAY_SCREENSHOT`, which the codegen only emits when the
    option is set — with it absent there is no flash cost). The snapshot enablement is soft-gated: a
    release whose `add_lv_use`/snapshot binding is unavailable logs a warning and ignores
    `screenshot_after` rather than failing the config (dev-only tooling must not break user builds). A one-shot LVGL timer fires that many seconds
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
  (2·W·H bytes each — 5 variants at 480×480 ≈ 2.2 MB worst case, allocated from PSRAM; the plain
  variant bakes at attach and each glow variant lazily on first use, so a typical session holds ~2
  live ≈ 0.9 MB, on top of the LVGL draw buffers). Enable `psram:` on 480-class panels; a failed bake
  is logged (`climate_display.dial`) and degrades to the previous background.
- (Optional) the two input components the widget can consume: a `rotary_encoder` sensor (CrowPanel:
  A=GPIO42, B=GPIO4) and a press `binary_sensor` (CrowPanel: PCF8574 P5, inverted, debounced) — together
  they provide the remote control; the display still renders state if neither is set
- (Optional, standby) a `light:` entity driving the panel backlight, referenced as the widget's
  `backlight:` — the widget dims it in standby and restores it on wake; without it the standby timeout
  has no visible effect. Brightness levels (`active_brightness`/`standby_brightness`) are absolute
  0-255 ints; the standby level never exceeds the active one. To adjust a level live, carry it on one
  of **this device's own number entities** with `active_brightness_number`/`standby_brightness_number`
  (declare a `platform: template` number `min_value: 0`/`max_value: 255`, `optimistic: true`,
  `restore_value: true`) — HA shows a slider for it, any automation can set it, and the widget follows
  it locally (works with HA disconnected and in `mock` mode); the bound number owns its level from its
  first publish and out-of-range values clamp
- (Optional, ambient LEDs) a `light:` entity for addressable action LEDs referenced as `ambient_light:` —
  it pulses (ESPHome's built-in `pulse` effect) orange/red while heating, blue while cooling, and stays
  off otherwise; the light must define the `pulse` effect (CrowPanel 1.46": `esp32_rmt_led_strip`, 8 px
  WS2812 on GPIO48). `ambient_effect` swaps the effect, `ambient_heat_color`/`ambient_cool_color`
  the two colors (CSS name or `0xRRGGBB`), `ambient_brightness` the level (0-255 int; unset =
  the light's own level) or `ambient_brightness_number` one of this device's number entities
  (a slider in HA, followed locally, like the standby levels). On the 1.46" the config must also
  drive the ring's power gate: GPIO17 HIGH (a `switch` `restore_mode: ALWAYS_OFF` + a
  `switch.turn_on` from `on_boot` **after** panel init — powering the rail
  during init garbles the LCD; asserting at setup time also needs `on_boot priority: -1000`, see the
  two LED-ring troubleshooting entries)
- `lvgl:` component with at least one page (plus the panel's fonts) — a page is
  a bare `lv_obj` with LVGL's default **light-theme** chrome (light background,
  border, padding), so a full-dial page must set its `bg_color` to the dial's
  background and zero `border_width`/`pad_all`, or a light band frames the panel
  edge ([troubleshooting/light-band-at-panel-edges.md](troubleshooting/light-band-at-panel-edges.md))
- the widget itself must set an explicit `width`/`height` (its `validate()` rejects a size-less config —
  unset falls back to LVGL's 100×50 and clips the dial, [troubleshooting/widget-sizing.md](troubleshooting/widget-sizing.md)).
  A px size makes a sub-panel dial (the geometry seeds from the design base and corrects to the
  resolved box; a non-square box inscribes the dial). `100%`/`100%` fills the panel; when the
  burn-in wiggle is enabled, the widget auto-insets a box lacking edge clearance
  ([troubleshooting/pixel-shift-shows-thin-edge-lines.md](troubleshooting/pixel-shift-shows-thin-edge-lines.md)).
  The five text
  fonts are compile-time sizes — scale them with the widget (e.g. ×0.75 for 360 on 480) so the center
  stack keeps fitting the dial; when something overflows, the device logs
  `text does not fit: … (scale the fonts - icon font included - with the widget size)`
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
(a complete validated config per reference board, fonts and icon-font sourcing
included: [`example-elecrow-crowpanels-2.1.yaml`](example-elecrow-crowpanels-2.1.yaml) for the
2.1", [`example-elecrow-crowpanels-1.46.yaml`](example-elecrow-crowpanels-1.46.yaml) for the 1.46"):

```yaml
external_components:
  - source:
      type: git
      url: https://github.com/<user>/esphome-climate-display
      ref: main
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
      # panel background is the dial's dark field — see the light-band gotcha
      # in Troubleshooting.
      bg_color: 0x161616
      border_width: 0
      pad_all: 0
      widgets:
        - climate_display:
            width: 100%   # required: the dial scales to the widget's box
            height: 100%  # (enforced; px sizes make a sub-panel dial)
            entity_id: climate.living_room_ac
            encoder: knob             # optional: a rotary_encoder sensor
            press_button: knob_press  # optional: a binary_sensor
            backlight: display_backlight  # optional: a light entity to dim in standby
            # standby_timeout: 5min   # optional: time without input before standby (0s disables)
            # standby_brightness: 51  # optional: standby level, 0-255 int
            # active_brightness: 255  # optional: active level (unset: leave the
            #                         # light alone outside standby)
            # active_brightness_number: display_active_level   # optional: carry the
            # standby_brightness_number: display_standby_level # levels on the device's
            #                         # own number entities (HA sliders, followed
            #                         # locally - see the example configs)
            # ambient_light: ambient_ring   # optional: a light for the action LEDs
            # ambient_effect: pulse         # optional: cue effect by name (any the light defines)
            # ambient_heat_color: 0xFF4D1A  # optional: action colors (CSS name or 0xRRGGBB)
            # ambient_cool_color: 0x1A8CFF
            # ambient_brightness: 128       # optional: 0-255 int (unset: the light's own level)
            # ambient_brightness_number: ambient_ring_level  # optional: a number entity
            # hvac_modes: [off, heat, cool, heat_cool]  # optional fallback (default: [off, heat, cool]);
            #                                            # the entity's own list takes over once HA pushes it
            # fan_modes: [off, low, medium, high]       # optional fallback (default: [] — fan control hidden
            #                                            # until the entity pushes its fan_modes); the only
            #                                            # source in mock mode
            # rotation: 0                               # optional: tilt compensation, signed degrees
            #                                            # (clockwise +; cancels glass rotated in the
            #                                            # bezel — see troubleshooting entry)
            # pixel_shift_interval: 0s                  # optional (opt-in): burn-in protection; the
            #                                            # whole dial nudges 2 px along a 4-step square
            #                                            # every interval (see troubleshooting)
            # mock: true                                # optional: simulate HA locally (panel testing)
```

### 4. Implementation findings (collected on ESPHome 2026.9.1/LVGL 9.5.0; re-verified on 2026.11.2/LVGL 9.6.0)

The gotchas hit while building fall in two kinds — **re-check every one when upgrading ESPHome**.
Field reports of on-device/build symptoms (symptom → cause → fix) live in
[`troubleshooting/`](troubleshooting/); one line each here, do not restate them. ESPHome/LVGL
codegen/API facts, which don't fit that file shape, stay as terse bullets.
(A full inventory of the ESPHome-internals dependencies and the options for version tolerance:
[`docs/esphome-internals-dependencies.md`](docs/esphome-internals-dependencies.md).)

**Documented in `troubleshooting/`** (index: [its README](troubleshooting/README.md)):

- External-components imports are lazy and **errors are silently swallowed** — a missing bare
  `climate_display:` section surfaces much later as `Unknown widget type: climate_display`, not at
  import time. → [external-components-local-path.md](troubleshooting/external-components-local-path.md)
- `lv_grad_radial_init` takes a **point on the end circle**, not a radius — passing the center twice
  asserts `r_end != 0` and crash-loops the render pass.
  → [radial-gradient-zero-end-radius.md](troubleshooting/radial-gradient-zero-end-radius.md)
- A **full-panel radial gradient trips the task watchdog** (per-pixel blend over 480×480 exceeds the
  5 s loopTask budget) — the state glow is instead computed per pixel once, into the baked background
  image (a live object never re-pays it; a direct buffer pass cannot trip the render pass).
  → [full-panel-radial-gradient-watchdog.md](troubleshooting/full-panel-radial-gradient-watchdog.md)
- **Arc/blend opacities below ~16 render as nothing** on the RGB565 panel (5–6-bit channel
  quantization; no accumulation across stacked bands) — the historical disk-recipe constraint; the
  per-pixel glow bake sidesteps it by dithering the faint tail itself.
  → [glow-bands-invisible-low-opa.md](troubleshooting/glow-bands-invisible-low-opa.md)
- **The ST7701S init must match the vendor command-for-command** — the page-10h timing registers
  (`0xC0`/`0xC1`/`0xC2`) place the image in the gate window; omit them and the UI shifts up on the
  glass while the framebuffer (and JTAG screenshots) stay centered. Deliberate deviation kept:
  MADCTL `0x36` = `0x00` + `color_order: RGB` (vendor `0x08`).
  → [image-shifted-up-on-panel.md](troubleshooting/image-shifted-up-on-panel.md)
- **The screenshot buffer is read off the device over JTAG (OpenOCD telnet), not serial** — the
  Espressif OpenOCD fork is required (upstream lacks `esp_usb_jtag`), its telnet console has client-
  breaking quirks (prompt `> `, drain-until-quiet, `dump_image` filename-first and silent, never
  `init`), and the snapshot buffer lives in PSRAM (`0x3C…`), with the RGB565 decode honoring
  `LV_COLOR_16_SWAP`. → [openocd-telnet-memory-read.md](troubleshooting/openocd-telnet-memory-read.md)
- **A fixed-delay screenshot capture shifts one mock tick** when boot work before the mock/screenshot
  timers' creation changes — cross-build pixel diffs must be state-aligned.
  → [screenshot-capture-mock-tick-skew.md](troubleshooting/screenshot-capture-mock-tick-skew.md)
- **Rebuilding the dial inside its own `LV_EVENT_SIZE_CHANGED` crash-loops boot** (task watchdog): the
  event fires inside LVGL's layout pass (size writes there re-enter layout) and boot-time passes report
  transient boxes (the first is a 130×130 default). The corrective records the box in the handler and
  rebuilds from the housekeeping poll, one-poll debounced.
  → [resize-rebuild-inside-layout-crash.md](troubleshooting/resize-rebuild-inside-layout-crash.md)
- **An `obj_creator` override must return an `lv_expr` expression, not a lvcode statement** — returning
  `lv_obj.create(parent)` made codegen create the object twice: an orphan default-styled object on the
  page, invisible under a 100%-size widget and exposed only by sub-page sizes.
  → [stray-light-box-on-page.md](troubleshooting/stray-light-box-on-page.md)
- **A git external component refetches only after `refresh` (default 1d)** — a freshly pushed option on
  `ref: main` reads as "invalid option" against the stale clone under `.esphome/external_components/`.
  → [stale-git-external-component.md](troubleshooting/stale-git-external-component.md)
- **The unit/decimal column overlaps the digits on the first temperature render** (the next value change
  snaps it into place) — a label's `LV_SIZE_CONTENT` box is only recomputed in a layout pass, so
  `lv_obj_get_width` right after `set_text` measures the previous text (0 before the first pass);
  `lv_obj_update_layout` before measuring. → [first-render-overlapping-temperature-column.md](troubleshooting/first-render-overlapping-temperature-column.md)
- **"HA offline" pill while the device is connected to WiFi** — the pill tracks the native-API *client*
  connection, not WiFi; the `api … waiting for client connection` warning never clearing means HA never
  connected (in the field: the device was simply never added to the ESPHome integration).
  → [ha-offline-despite-wifi.md](troubleshooting/ha-offline-despite-wifi.md)
- **`heat_cool` setpoint calls die server-side with no device-side error** — `climate.set_temperature`'s
  parameters are `target_temp_low`/`target_temp_high` (not `temperature_low`/`temperature_high`, not the
  subscription attribute names); an unknown key makes HA reject the whole call. Range adjustments send the
  pair (new bound + untouched bound).
  → [setpoint-calls-silently-dropped-by-ha.md](troubleshooting/setpoint-calls-silently-dropped-by-ha.md)

**Codegen / API facts (ESPHome 2026.9.1/LVGL 9.5.0, re-verified on 2026.11.2/LVGL 9.6.0):**

- The widget `schema` must be a **plain dict** — LVGL's `container_schema_value` does
  `base_schema.extend(widget_type.schema)` (`cv.Schema`/`cv.All` break); cross-field validation goes
  in `WidgetType.validate(value)`, which runs **before** defaults are applied (mirror them via
  `.get()`).
- **`cv.range` does not exist** — use `cv.positive_float` / `cv.float_range`.
- **LVGL feature flags are opt-in per build**: `WidgetType.get_uses()` → `add_lv_use(name)` per name
  → `LV_USE_<NAME>` in the generated `lv_conf.h` + `USE_LVGL_<NAME>` build defines (done in LVGL's
  own to_code after all widgets are created; calling `add_lv_use` from a widget's own `to_code` is
  still in time). Details: `LV_USE_FLEX`/`LV_USE_GRID` emit as `0` unless a widget registers them
  (the flex API is off by default); radial gradients need `LV_USE_DRAW_SW_COMPLEX_GRADIENTS` on top
  of `LV_USE_GRADIENT` (otherwise radial silently renders as horizontal); `LV_USE_CANVAS` alone
  doesn't compile — `lv_canvas_t` embeds an `LV_USE_IMAGE`-guarded `lv_image_t`, so register **both**
  "canvas" and "image"; `USE_LVGL_FONT` is defined only by `add_lv_use("font")` (it guards
  `font::Font::get_lv_font()` and the `lv_font_` member in `font.h`).
- **LVGL setters always refresh, regardless of equality**: `lv_obj_set_style_*` (via
  `lv_obj_refresh_style`) and `lv_label_set_text` invalidate their object even for an identical
  value, and a partial refresh re-draws **every** object whose box intersects the dirty rect —
  full-panel-spanning live objects turn every knob detent into a full-screen repaint. The fix: bake
  static backgrounds into canvas images, and gate every `render()` write against a cached last-drawn
  value — the cache owner must be the object's *only* writer (a raw `lv_obj_add_flag(HIDDEN)` beside
  a cached placement path desyncs it and a later re-show is skipped). `lv_obj_add/clear_flag` are
  internally change-guarded and cheap; unguarded flag writes are fine.
- **The `font::Font*` convenience overloads in `lvgl_esphome.h` live in `namespace esphome::lvgl`** —
  invisible from `esphome::climate_display` (sibling namespace: neither ordinary lookup nor ADL
  reaches it; ESPHome's own generated code works only because `main.cpp` has
  `using namespace esphome::lvgl;`).
- **There is no `USE_ROTARY_ENCODER` define** (2026.9.1). Guard-less includes are safe:
  `rotary_encoder.h`, `binary_sensor.h` and `font.h` are self-contained, and every method the widget
  calls (`register_listener`, `add_on_state_callback`, `get_lv_font`) is inline/template — no
  link-time dependency on those components' `.cpp`.
- **`USE_LIGHT` *is* a real guard, and needed** (2026.11.0): unlike the input components, the
  `LightState` path the standby dimming uses (`turn_on()`/`LightCall::perform()`,
  `current_values`) is compiled in `light_state.cpp`/`light_call.cpp` — not inline — so the include,
  members and calls must sit under `#ifdef USE_LIGHT`. ESPHome auto-defines `USE_<DOMAIN>` for every
  loaded platform (`core/config.py`), and a `cv.use_id(LightState)` config key can only exist when
  `light:` loaded, so the guard is exactly congruent with availability.
- **An addressable light's `brightness` scales the whole effect output, not the effect's input
  color** (2026.11.0): effects receive `color_brightness × channels` only
  (`color_from_light_color_values`), while the light's `brightness × state` becomes the pixel layer's
  `correction_.set_local_brightness(…)` in `AddressableLight::update_state` and is applied at every
  pixel write — so one configured level dims `pulse` (the sine envelope rides on top of it) and an
  `addressable_lambda` alike. (Related C++ detail: `turn_on()` returns a `LightCall` **by value**, so
  an `auto` local that conditionally adds fields is a copy — safe to keep chaining on it.)
- **A number entity publishes from its `setup()`, inside the component setup pass** (2026.11.0):
  `template.number`'s `setup()` publishes the initial/restored value and `Number::publish_state`
  fires `add_on_state_callback` synchronously — bind order aside, a level callback can therefore run
  before the light it commands has set up, and `LightCall::perform()` with an effect then crashes in
  `start_effect_` → the effect's `get_output()` on an uninitialized `LightState`. Gate light
  commands on `App.is_setup_complete()` (the bit flips at the very end of `Application::setup()`) —
  store the level immediately, apply from the housekeeping poll. `Number`'s C++ surface is public
  (`state`, `has_state()`, `add_on_state_callback` inline/template; `publish_state` compiled in
  `number.cpp`); `USE_NUMBER` is a real define, so the `number.h` include and the members share the
  guard, exactly like the `USE_LIGHT` rule.
- **Codegen ordering:** the widget variable's pstorage declaration (`alignas(ClimateDisplay) static
  ...`) is emitted **before** the widget's `to_code` runs, so the using-directive needs
  `cg.add_global(ns.using, prepend=True)`. It renders unqualified (`using namespace
  climate_display;`) — fine, because `main.cpp` starts with `using namespace esphome;`.
- **A canvas draw buf must outlive the canvas's pointer to it**: `lv_canvas_set_draw_buf` cache-drops the
  src it replaces, resolving its type — freeing the canvas's current buf first logs
  `image src … invalid magic` (use-after-free read). Seen on the first off-design-size panel (360 px);
  on the rescale re-bake, a **failed** bake (PSRAM) must also keep the displayed variant's old buf alive
  (held until a later bake re-points the canvas and frees it), or the cleanup frees it out from under the
  still-pointing canvas.
  → [troubleshooting/canvas-drawbuf-freed-before-repoint.md](troubleshooting/canvas-drawbuf-freed-before-repoint.md)
- **`on_boot` component-control actions at the vendor examples' priority (800/900) are silently dropped**
  for raw-GPIO outputs (they run before the output/switch components' `setup()`, which latches nothing
  from earlier writes; PCF8574-based outputs mask this by software-latching) — the 1.46" ring's GPIO17
  power gate stayed LOW despite logged `turn_on`s; pad-register dumps (`GPIO_OUT(_1)_REG`) proved it.
  → [troubleshooting/on-boot-priority-drops-component-writes.md](troubleshooting/on-boot-priority-drops-component-writes.md)
- **Powering the 1.46" ring rail (GPIO17 gate) while the SPI panel initializes garbles the LCD on ~half
  of boots** (JTAG framebuffer stays clean — panel-side coupling, non-deterministic); energize it from
  `on_boot priority: -1000` after init + settle delay → 0/5.
  → [troubleshooting/led-ring-rail-at-boot-garbles-lcd.md](troubleshooting/led-ring-rail-at-boot-garbles-lcd.md)
- **Hours of static content burn into the LCD (image retention)** — every later boot shows stripes + a
  ghost of the old content on the glass, surviving power cycles, with a byte-clean JTAG framebuffer
  (saturated fields mask it, a flat dark field reveals the ghost — the diagnostic rule: boot-sequence
  corruption follows the boot, retention follows the content history). Mitigated by the widget's
  opt-in `pixel_shift_interval:` wiggle (2 px four-step square) — which needs the widget box a few
  px clear of the panel rim.
  → [troubleshooting/ghost-image-after-long-static-display.md](troubleshooting/ghost-image-after-long-static-display.md)
- **HA pushes attribute values as Python `str()`** (integration-side `_send_home_assistant_state`) —
  so non-scalar attributes arrive as a **Python repr, not JSON**: a climate entity's `hvac_modes`
  comes as `['off', 'heat', 'cool']` (single quotes). `parse_quoted_list` (host-tested in
  `ha_payload.h/.cpp`) collects the quoted items and ignores empty parses.
- **The action→cue mapping (state-glow tint + ambient LED cue) is one table** — `cue_for_action()` in
  the view model, host-tested, read by both the dial view and the wiring layer. Hand-copied per-layer
  mappings drift: the dial's glow mapped `preheating` to the heat tint while the ambient copy lit the
  ring only for `heating`, and the ambient comment claimed the two matched. The cross-layer index
  contract (glow tint = the background's `BakedBackground` variant-table
  position, variant = tint + 1) is carried by the
  `GlowTint` enum; its numeric values are pinned in the host test. The dial's per-mode presentation
  (card icon codepoints, icon tints, target-handle ring color) follows the same rule — one `ModeStyle`
  row per mode in `dial_view.cpp`, not parallel per-mode switch-chains.
- **Pushed state is null-terminated only when non-empty** (2026.9.1): an **empty** `StringRef`
  payload's `c_str()` may read past the field — convert with `StringRef::str()` (length-based) when
  handing payloads to `std::string` APIs. And `strtof` parses `str(nan)`/`str(inf)`, so a
  `pos != 0` parse check must also test `std::isfinite`.
- **`subscribe_homeassistant_state(entity_id, callback)` (2-arg) is correct for the bare state** —
  the 3-arg overload defaults to `attribute = ""`, and an empty (non-null) attribute matches
  raw-state messages only; attribute subscriptions use the 3-arg form. The callback value type is
  **`esphome::StringRef`** (core) — `api::StringRef` does not exist.
- **LVGL 9.5 `lv_timer_create` takes `(cb, period, user_data)`** — callback first, not last as in
  LVGL 8. There is no `LV_TIMER_ONCE` flag and no `lv_timer_set_flag`, so the one-shot idiom is
  `lv_timer_set_repeat_count(timer, 1)`; `lv_snapshot_take` (the screenshot path) needs
  `add_lv_use("snapshot")` to compile it in.
- **LVGL 9.6 deprecated the generic object-flag API** (`lv_obj_add_flag` / `lv_obj_remove_flag` /
  `lv_obj_set_flag` / `lv_obj_has_flag*` → dedicated per-flag setters like `lv_obj_set_hidden`), which the
  supported-line floor (ESPHome 2026.9.0 → LVGL 9.5) does not have — so every flag write goes through the
  `set_hidden` / `set_clickable` / `set_scrollable` helpers in `lvgl_compat.h` (gated on
  `LV_VERSION_CHECK(9, 6, 0)`). LVGL v10 removes the old API outright: drop the 9.5 branch when the
  supported floor moves past 9.6.
- **`lv_anim` is core in LVGL 9.5/9.6** — no `LV_USE_*` gate (always compiled, verified via the
  `lv_anim.c.obj` in both test builds), and the API the setpoint glide uses
  (`init`/`set_var`/`set_exec_cb`/`set_values`/`set_duration`/`set_path_cb`/`set_completed_cb`/`start`/
  `delete`, `lv_anim_path_ease_out`) is identical on both supported versions — no `lvgl_compat.h`
  branch. `lv_anim_start` replaces an in-flight anim with the same `(var, exec_cb)`; completion always
  applies the end value through `exec_cb` (so the view's gating cache can hold the commanded value
  throughout); ticks run on LVGL's anim timer inside `lv_timer_handler` — the same single task.
- **`lv_obj` transform styles (the `rotation:` tilt compensation) are core in LVGL 9.5/9.6** — same
  style names on both supported versions (`transform_rotation`, `transform_pivot_x/y`), no
  `lvgl_compat.h` branch. Two behaviors to know: the rotation unit is **0.1 degrees** (3600 = a full
  turn), clockwise positive; and the pivot style defaults to the object's
  **top-left corner**, so a center rotation must pin it to `lv_pct(50)` (DialView pins both).
  A transform style routes the object's **whole subtree** through a layer staged from the refresh area
  (lv_refr.c `layer_get_area`: transformed box ∩ clip, inverse-mapped), so partial refreshes stay
  area-proportional. → [troubleshooting/display-appears-rotated.md](troubleshooting/display-appears-rotated.md)
- **`translate_x/y` styles (the burn-in `pixel_shift_interval:` nudge) are core in LVGL 9.5/9.6** —
  same style names on both supported versions, unit is plain pixels, and they compose with
  `transform_rotation` (same object-transform machinery, no pivot involved) — no `lvgl_compat.h`
  branch. Caveat (bench-verified): a widget box flush with the display edge plus a non-zero shift
  phase leaves ~4 px of stale un-repainted columns/rows along the trailing edges — framebuffer
  content on both reference panels, and a position move via `lv_obj_set_x/y` behaves identically,
  so it is the flush edge, not the translate style. The component applies the margin itself
  (`autoinset_wiggle_box_`, once on the first settled box); mind the two LVGL behaviors behind it:
  an `align:` style is re-applied on layout, making `lv_obj_set_x` an offset on top of the aligned
  position (double-counts), and a rotated content box overflowing a scrollable page shifts child
  coordinates.
  → [troubleshooting/pixel-shift-shows-thin-edge-lines.md](troubleshooting/pixel-shift-shows-thin-edge-lines.md)
- **ESPHome's bundled LVGL moves under us** (2026.9.1 → 9.5.0, 2026.11.0 → 9.6.0): version-gate C++
  against `LVGL_VERSION_MAJOR/MINOR`, not the ESPHome version. Observed forks: 9.6 removed
  `LV_COLOR_16_SWAP` — RGB565 byte order now lives in the color format
  (`LV_COLOR_FORMAT_RGB565_SWAPPED`), which silently breaks `#ifdef`-based swap detection; and 9.6
  reworked `lv_color_t` from an RGB565 union (`.ch` 5/6/5 bitfields) to an RGB888 struct
  (`.red/.green/.blue`) — channel reads go through `lvgl_compat.h`'s `color_red/green/blue`.
  → [troubleshooting/screenshot-png-colors-scrambled.md](troubleshooting/screenshot-png-colors-scrambled.md)
- **The 2026.11.x config-dump `transparency_key` redaction warning is upstream noise** (2026.11.1;
  still present in 2026.11.2, re-checked 2026-12-05):
  `esphome config`/`compile` dumps redact any line whose key matches `*_(password|key|psk|ssid)` via a
  legacy substring heuristic (`__main__.py::_redact_with_legacy_fallback`) and warn authors to mark
  secret validators `cv.sensitive(...)`. ESPHome's own `lvgl:` `transparency_key` (a chroma-key *color*,
  default `0x000400`) is not a secret — it just collides with the name pattern, so its default gets
  concealed and warned. Nothing on our side to mark or change: our schema has no matching field, and we
  never set `transparency_key`. Self-resolving — the heuristic is removed in **2026.12.0**, after which
  the warning and the concealment both disappear and the value prints normally; re-check then (a still-
  present warning would mean upstream changed the plan).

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

Pin a tag (e.g. `2026.11`) instead of `latest`/`stable` for reproducible builds.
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

1. Test YAML lives in a gitignored `config/` directory, loading this repo's components from a **local
   path**. A fresh clone has no `config/` — create it and start from a checked-in example config
   (`cp example-elecrow-crowpanels-1.46.yaml config/test-146.yaml`), then switch its
   `external_components` source to the local path:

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

3. The pure modules (`ClimateViewModel`, `DialGeometry`) have host tests (`tests/`) — their `.cpp`
   files have no ESPHome/LVGL includes, so they compile and run natively:

   ```sh
   clang++ -std=c++17 -I components/climate_display tests/view_model_test.cpp \
       components/climate_display/view_model.cpp -o /tmp/view_model_test && /tmp/view_model_test
   clang++ -std=c++17 -I components/climate_display tests/ha_payload_test.cpp \
       components/climate_display/ha_payload.cpp -o /tmp/ha_payload_test && /tmp/ha_payload_test
   clang++ -std=c++17 -I components/climate_display tests/dial_geometry_test.cpp \
       components/climate_display/dial_geometry.cpp -o /tmp/dial_geometry_test && /tmp/dial_geometry_test
   ```

4. Build artifacts land in `.esphome/` (next to the config) — already gitignored.

## Repository layout (target)

```
.
├── AGENTS.md
├── README.md                # user-facing docs (what/why, setup, common issues)
├── LICENSE
├── example-elecrow-crowpanels-2.1.yaml  # full reference consumer config (CrowPanel 2.1"; validated)
├── example-elecrow-crowpanels-1.46.yaml # ditto for the CrowPanel 1.46" (360x360; validated)
├── components/
│   └── climate_display/     # the component (this repo's main deliverable)
│       ├── __init__.py
│       ├── lvgl_compat.py
│       ├── lvgl_compat.h
│       ├── climate_display.h
│       ├── climate_display.cpp
│       ├── ha_payload.h
│       ├── ha_payload.cpp
│       ├── view_model.h
│       ├── view_model.cpp
│       ├── dial_geometry.h
│       ├── dial_geometry.cpp
│       ├── dial_view.h
│       ├── dial_view.cpp
│       ├── baked_background.h
│       ├── baked_background.cpp
│       ├── center_stack.h
│       ├── center_stack.cpp
│       ├── screenshot.h
│       └── screenshot.cpp
├── tools/
│   └── screenshot.py        # dev-only host script: read the buffer over JTAG (OpenOCD) → PNG
├── tests/
│   ├── test_helpers.h          # shared host-test scaffolding (CHECK macro, suite summary)
│   ├── view_model_test.cpp     # host tests for the pure view model (no ESPHome/LVGL): compile + run natively
│   ├── ha_payload_test.cpp     # host tests for the pure HA payload parsers
│   └── dial_geometry_test.cpp  # host tests for the pure geometry (design-base exactness, clamps)
├── docs/
│   ├── images/
│   │   ├── thermostat-heatcool-heating.png  # README hero shot (mock-mode JTAG screenshot)
│   │   └── demo.jpg             # README field photo (the 2.1" panel on the wall)
│   └── esphome-internals-dependencies.md  # report: internals inventory + version-tolerance options
├── troubleshooting/         # collected gotchas: symptom → root cause → fix (see its README index)
├── config/                  # local test configs (gitignored - not in a fresh clone)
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
