#pragma once

#include <cstdint>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "esphome/core/defines.h"

#if !defined(USE_API)
#error "The climate_display LVGL widget requires the 'api' component"
#endif
#include "esphome/components/api/custom_api_device.h"

#if !defined(USE_LVGL)
#error "The climate_display LVGL widget requires the 'lvgl' component"
#endif
#include "esphome/components/lvgl/lvgl_esphome.h"

// Unconditional: these headers are self-contained (only core and sibling
// component headers), and the members used from them (register_listener,
// add_on_state_callback) are inline. No USE_* component guard exists for
// rotary_encoder, and the setters are only emitted when the corresponding
// entity is configured, so the component is loaded anyway.
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/rotary_encoder/rotary_encoder.h"

// Only when a light component is loaded (the backlight dimming is dead code
// without one); the LightState call path is not inline, so the include and
// the members must share the guard.
#ifdef USE_LIGHT
#include "esphome/components/light/light_state.h"
#endif

// Only when a number component is loaded: Number::publish_state (and the
// state bookkeeping the seeding reads) is compiled in number.cpp, not inline.
#ifdef USE_NUMBER
#include "esphome/components/number/number.h"
#endif

#include "dial_view.h"
#include "view_model.h"

#ifdef CLIMATE_DISPLAY_SCREENSHOT
#include "screenshot.h"
#endif

namespace esphome::climate_display {

/// LVGL widget that renders the state of a Home Assistant climate entity in
/// a Material-3-style radial thermostat and acts as a remote for it.
///
/// The climate entity lives in Home Assistant. This widget subscribes to its
/// state and attributes over the native API (CustomAPIDevice) and renders a
/// 270-degree temperature dial with setpoint handles, the current
/// temperature, the target temperature (two handles and a low/high range in
/// ``heat_cool`` mode), the HVAC mode, the fan mode (when the entity exposes
/// fan modes) and the HVAC action.
///
/// Interaction model (three states):
///   IDLE      - nothing highlighted; rotation starts highlighting.
///   HIGHLIGHT - one control is highlighted; rotation cycles the highlight,
///               press selects the highlighted control.
///   SELECTED  - one control is selected; each rotation detent commits one
///               step immediately and shows it optimistically until HA's
///               confirmed push arrives, press returns to HIGHLIGHT (the
///               in-flight value stays displayed).
/// After 30 s without input the display returns to IDLE. After 5 min
/// (``standby_timeout``, 0 disables) without any encoder/press input it
/// enters standby: the optional ``backlight`` light is driven to
/// ``standby_brightness``; any input wakes the display back to IDLE
/// (consuming the wake input) and restores ``active_brightness``, or the
/// level the light had before dimming when no active level is configured.
/// Both levels are 0-255 absolutes or Home Assistant entity ids whose
/// numeric state the widget subscribes to and follows live.
///
/// Controls call the ``climate.set_hvac_mode``, ``climate.set_fan_mode`` and
/// ``climate.set_temperature`` services. Home Assistant applies the change
/// and pushes the confirmed state back through the same subscriptions. The
/// confirmation round trip takes a second, so a committed change is shown
/// optimistically (the view model holds the value it sent for the control
/// being adjusted) until the push for that attribute lands - which settles
/// the display even if HA rounds the value or a mode change rewrites the
/// state meanwhile. While HA is unreachable, controls silently no-op (no
/// optimistic display) and an "HA offline" indicator is shown.
///
/// The class is a thin wiring layer: the state and interaction logic live in
/// the pure :class:`ClimateViewModel`, the LVGL objects and geometry in the
/// :class:`DialView`.
///
/// Concurrency: everything here runs on ESPHome's single main-loop task -
/// ``LvglComponent::loop()`` drives the LVGL timers, ``APIServer::loop()``
/// delivers HA state pushes, and the encoder/press callbacks fire from the
/// input components' loops - so the view model, the view's caches and the
/// LVGL object tree need no locking. This holds only while nothing runs on
/// another task: do not drive this component from an interrupt or a second
/// task without adding synchronization.
///
/// Lifetime: the object is created by the generated ``setup()`` from
/// ``pstorage`` and lives until reboot - ESPHome never destroys widget
/// objects. That is what makes the never-deleted LVGL timers (housekeeping,
/// mock, screenshot) safe: their ``user_data`` is ``this``, so deleting the
/// widget without deleting the timers first would leave a dangling pointer.
/// Any future teardown or widget-recreation feature (e.g. page swapping)
/// must delete the timers before destroying the object.
class ClimateDisplay : public api::CustomAPIDevice, public lvgl::LvCompound {
 public:
  // --- configuration (called from generated code) -------------------------

  /// The entity to watch. Also registers the state subscriptions, which the
  /// API server sends to Home Assistant on (re)connect. Codegen emits the
  /// setters *after* ``set_obj()`` (see the implementation findings in
  /// ``AGENTS.md``), so anything a setter configures must already be built.
  void set_entity_id(const std::string &entity_id);
  /// Configuration is forwarded straight to the view model, which owns it;
  /// the generated setters all run in setup, before any HA state push can
  /// arrive, so the range setters just seed it (a later ``min_temp`` /
  /// ``max_temp`` push overrides).
  void set_temp_step(float step) { this->vm_.set_temp_step(step); }
  void set_min_temperature(float value) { this->vm_.set_min_temperature(value); }
  void set_max_temperature(float value) { this->vm_.set_max_temperature(value); }
  /// The configured mode list is only the startup fallback: the entity's
  /// ``hvac_modes`` attribute replaces it once Home Assistant pushes it.
  void set_hvac_modes(std::vector<std::string> modes) { this->vm_.set_hvac_modes(std::move(modes)); }
  /// The configured fan mode list is only the startup fallback: the entity's
  /// ``fan_modes`` attribute replaces it once Home Assistant pushes it. While
  /// empty, the fan control is hidden (most climate entities don't expose fan
  /// modes).
  void set_fan_modes(std::vector<std::string> modes) { this->vm_.set_fan_modes(std::move(modes)); }

  /// Center-stack fonts (optional): the large temperature digits, the
  /// smaller decimal digit, the °C unit, the text (HVAC action + target
  /// row), and the mode/fan card labels. Forwarded straight to the view,
  /// which owns them: it only writes a font whose label exists and
  /// re-renders once it has a view model, so these are order-independent.
  void set_font(const font::Font *font) { this->dial_.apply_font(font); }
  void set_decimal_font(const font::Font *font) { this->dial_.apply_decimal_font(font); }
  void set_unit_font(const font::Font *font) { this->dial_.apply_unit_font(font); }
  void set_text_font(const font::Font *font) { this->dial_.apply_text_font(font); }
  void set_chip_font(const font::Font *font) { this->dial_.apply_chip_font(font); }
  /// The mode card's Material 3 icon font (optional): an icon font carrying
  /// the Material Symbols codepoints the HVAC modes map to; without it the
  /// mode card shows its text label.
  void set_mode_icon_font(const font::Font *font) { this->dial_.apply_mode_icon_font(font); }
  void set_encoder(rotary_encoder::RotaryEncoderSensor *encoder);
  void set_press_button(binary_sensor::BinarySensor *button);

  // --- standby (display dimming) -------------------------------------------

  /// The light to dim in standby (typically the panel backlight); only
  /// available when a light component is loaded. Without it the standby
  /// timeout has no visible effect (the view model still tracks standby and
  /// the wake behavior holds).
#ifdef USE_LIGHT
  void set_backlight(light::LightState *backlight) { this->backlight_ = backlight; }
  /// The ambient LED light driven by the HVAC action (e.g. a WS2812 ring):
  /// the configured effect (default: the built-in "pulse" - a breathing
  /// look) over the configured action colors while heating/cooling, off
  /// otherwise.
  void set_ambient_light(light::LightState *ambient_light) { this->ambient_light_ = ambient_light; }
  /// Effect name for the action cue (default "pulse", ESPHome's built-in
  /// breathing look). Matched case-insensitively against the light's
  /// effects, so the light must define one with this name (an
  /// `addressable_lambda` "spin" or the built-in scanner work too on an
  /// addressable light; an unknown name logs a light-component warning
  /// and leaves the ring solid-tinted).
  void set_ambient_effect(const std::string &effect) { this->ambient_effect_ = effect; }
  /// The action colors as 0xRRGGBB (defaults: 0xFF4D1A orange/red while
  /// heating, 0x1A8CFF blue while cooling); set from the YAML's
  /// ambient_heat_color / ambient_cool_color.
  void set_ambient_heat_color(uint32_t rgb) { this->ambient_heat_ = rgb; }
  void set_ambient_cool_color(uint32_t rgb) { this->ambient_cool_ = rgb; }
  /// Ambient LED brightness (0-255, the Home Assistant scale; unset: never
  /// touch the light's own brightness, so a level set from HA stands).
  void set_ambient_brightness(int level) { this->ambient_brightness_ = level; }
#endif
  void set_standby_timeout(uint32_t ms) { this->vm_.set_standby_timeout(ms); }
  /// Brightness levels (0-255, the Home Assistant scale), forwarded to the
  /// view model.
  void set_active_brightness(int level) { this->vm_.set_active_brightness(level); }
  void set_standby_brightness(int level) { this->vm_.set_standby_brightness(level); }
#ifdef USE_NUMBER
  /// Levels carried by the device's own number entities (whose sliders HA
  /// shows): every publish feeds the same path as the matching static
  /// option, so the level also works with Home Assistant disconnected and
  /// in mock mode. Values are on the 0-255 scale (declare the number
  /// 0-255); out-of-range values clamp, a NaN payload is ignored. Once the
  /// number publishes it owns the level - the static option is the
  /// fallback before that (its setup() publishes the initial/restored
  /// value, which lands before the first light command).
  void set_active_brightness_number(number::Number *number);
  void set_standby_brightness_number(number::Number *number);
#if defined(USE_LIGHT) && defined(USE_NUMBER)
  void set_ambient_brightness_number(number::Number *number);
#endif
#endif

  /// Enable local mock mode (simulate HA for panel testing without a server).
  /// Must be called after set_obj(); starts the simulation immediately.
  void set_mock();

#ifdef CLIMATE_DISPLAY_SCREENSHOT
  /// Development only: after ``delay_seconds``, snapshot the active screen
  /// into a kept-alive buffer and log its address/size (the host reads it
  /// over JTAG, see tools/screenshot.py).
  void set_screenshot_after(uint32_t delay_seconds) {
    this->screenshot_.setup(delay_seconds);
  }
#endif

  void set_obj(lv_obj_t *obj) override;

 protected:
  // --- wiring ----------------------------------------------------------------

  /// Push the view model state to the dial view (no-op until the version
  /// moves).
  void maybe_render_();
  /// Apply a view model intent: call the HA service (or apply it to the mock
  /// state locally).
  void apply_intent_(const ClimateViewModel::Intent &intent);
  /// Register the state and attribute subscriptions for the watched entity.
  void subscribe_();
  /// Call ``climate.set_temperature`` with the given action parameters
  /// (``temperature`` for a single setpoint; the ``target_temp_low`` /
  /// ``target_temp_high`` pair for a heat_cool range adjustment). A NAN
  /// value is skipped (the bound was never pushed).
  void call_set_temperature_(std::initializer_list<std::pair<const char *, float>> values);
  /// Call a climate mode service (``climate.set_hvac_mode`` /
  /// ``climate.set_fan_mode``) with the given attribute and mode.
  void call_set_mode_(const char *service, const char *attribute, const std::string &mode);

  // --- HA state callbacks (read path) -----------------------------------------

  void on_hvac_mode_(StringRef state);
  void on_current_temperature_(StringRef state);
  void on_temperature_(StringRef state);
  void on_target_low_(StringRef state);
  void on_target_high_(StringRef state);
  void on_hvac_action_(StringRef state);
  void on_hvac_modes_(StringRef state);
  void on_fan_mode_(StringRef state);
  void on_fan_modes_(StringRef state);
  void on_min_temp_(StringRef state);
  void on_max_temp_(StringRef state);

#ifdef USE_NUMBER
  // A bound number entity's published level: clamped and applied through
  // the same path as the matching static option. The setters also seed
  // from the number's current state, so nothing depends on whether the
  // number's setup() published before or after the binding.
  void apply_active_brightness_number_(float value);
  void apply_standby_brightness_number_(float value);
#if defined(USE_LIGHT) && defined(USE_NUMBER)
  void apply_ambient_brightness_number_(float value);
#endif
#endif

  // --- timers -------------------------------------------------------------------

  /// Housekeeping: idle timeout, standby timeout, connection poll.
  static void on_housekeeping_timer_(lv_timer_t *timer);
  /// Mock mode: advance the simulated current temperature.
  static void on_mock_timer_(lv_timer_t *timer);
  /// Poll is_connected() for the offline indicator and the view model.
  void poll_connection_();
  /// Drive the backlight to the level the view model wants: the standby
  /// level while dimmed, the configured active level otherwise (and, right
  /// after a wake with no configured active level, the saved pre-standby
  /// level). No-op without a backlight.
  void sync_standby_();
  /// Command a 0-255 level to the backlight (skipped while the light is
  /// off, which invalidates the applied-level cache so a re-lit light is
  /// re-driven).
  void apply_backlight_(int level);
  /// Drive the ambient LEDs from the view model's action: the configured
  /// ``ambient_effect_`` (default: ESPHome's built-in "pulse" - the
  /// breathing look) over ``ambient_heat_`` while heating and
  /// ``ambient_cool_`` while cooling, off in every other action
  /// (idle/off/fan/dry/unknown) and without HA state, at
  /// ``ambient_brightness_`` when one is configured. Equality-gated against
  /// applied_ambient_ and applied_ambient_brightness_, so polling it is
  /// cheap.
  void sync_ambient_();

  // --- state ------------------------------------------------------------------------

  std::string entity_id_{};
  ClimateViewModel vm_{};
  DialView dial_{};
  /// The view has been built by ``set_obj()``; nothing may render before it.
  bool view_attached_{false};
  /// The view model version last rendered (initial value forces the first
  /// render).
  uint32_t rendered_version_{~0u};

  bool encoder_initialized_{false};
  int32_t last_encoder_count_{0};

  lv_timer_t *housekeeping_timer_{nullptr};
  lv_timer_t *mock_timer_{nullptr};
  uint32_t last_connection_poll_{0};
  /// Housekeeping tick counter gating the ~2 s text-fit warn poll.
  uint8_t fit_warn_div_{0};

#ifdef USE_LIGHT
  // Standby dimming: the light whose brightness drops in standby (null:
  // standby does not dim) plus the 0-255 level bookkeeping. pre_standby_
  // is saved at dim time so a wake can restore it when no
  // active_brightness is configured; applied_level_ caches the last level
  // commanded (-1: unknown / light off) so an unchanged level never
  // re-triggers a light call. standby_dimmed_ records that a dim is live,
  // so an interrupted/never-applied standby (e.g. the light was off)
  // restores nothing.
  light::LightState *backlight_{nullptr};
  int applied_level_{-1};
  int pre_standby_level_{-1};
  bool standby_dimmed_{false};

  // Ambient action LED: the light driven from the HVAC action (null: no
  // LEDs). applied_ambient_ caches the last commanded state
  // (AMBIENT_OFF/HEAT/COOL; -1: never commanded) so the housekeeping poll
  // only touches the light on an actual action change.
  light::LightState *ambient_light_{nullptr};
  std::string ambient_effect_{"pulse"};
  // Action colors (0xRRGGBB), the dial's zone tints brightened for LEDs:
  // orange/red while heating, blue while cooling.
  uint32_t ambient_heat_{0xFF4D1A};
  uint32_t ambient_cool_{0x1A8CFF};
  // Configured brightness (0-255, the Home Assistant scale; -1: unset - the
  // light's own level stands). applied_ambient_brightness_ caches what was
  // last commanded (-2: never) so a level change re-commands the light even
  // while the action is unchanged.
  int ambient_brightness_{-1};
  int applied_ambient_brightness_{-2};
  int applied_ambient_{-1};
#endif

#ifdef CLIMATE_DISPLAY_SCREENSHOT
  Screenshot screenshot_{};
#endif
};

}  // namespace esphome::climate_display
