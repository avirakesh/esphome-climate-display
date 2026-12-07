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

// Headers without a component guard: they are self-contained, and every
// member used here (register_listener, add_on_state_callback) is inline, so
// no USE_* define is needed (rotary_encoder has none anyway).
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/rotary_encoder/rotary_encoder.h"

// The LightState call path is not inline: the include and its members must
// share the guard.
#ifdef USE_LIGHT
#include "esphome/components/light/light_state.h"
#endif

// Same for number: the state bookkeeping the seeding reads is in number.cpp.
#ifdef USE_NUMBER
#include "esphome/components/number/number.h"
#endif

#include "dial_view.h"
#include "view_model.h"

#ifdef CLIMATE_DISPLAY_SCREENSHOT
#include "screenshot.h"
#endif

namespace esphome::climate_display {

/// LVGL widget that renders a Home Assistant climate entity as a
/// Material-3-style radial thermostat and acts as a remote for it: it
/// subscribes to the entity's state and attributes over the native API
/// (CustomAPIDevice) and drives it from an optional rotary encoder and
/// press button via the ``climate.set_*`` services. HA applies each change
/// and pushes the confirmed state back through the same subscriptions; the
/// round trip takes ~1 s, so commits display optimistically until their
/// push lands (see ClimateViewModel). While HA is unreachable controls
/// silently no-op and an "HA offline" pill is shown.
///
/// This is a thin wiring layer: state and interaction logic live in the
/// pure :class:`ClimateViewModel` (its header documents the interaction
/// states), all LVGL objects in :class:`DialView`. Codegen emits the
/// setters *after* ``set_obj()``, so whatever a setter configures must
/// apply to an already-built view.
///
/// Concurrency (load-bearing): everything here runs on ESPHome's single
/// main-loop task — LVGL timers, HA state pushes, and the input
/// components' callbacks — so the model, the view's caches and the object
/// tree need no locking. Anything added off that task must synchronize.
///
/// Lifetime (load-bearing): the object is built from ``pstorage`` in the
/// generated ``setup()`` and lives until reboot — that is what makes the
/// never-deleted LVGL timers (housekeeping, mock, screenshot; user_data is
/// ``this``) safe. Any future teardown must delete the timers first.
class ClimateDisplay : public api::CustomAPIDevice, public lvgl::LvCompound {
 public:
  // --- configuration (called from generated code) -------------------------

  /// The entity to watch; also registers the state subscriptions, which the
  /// API server (re)sends to Home Assistant on every (re)connect.
  void set_entity_id(const std::string &entity_id);
  /// Configuration forwards straight to the view model, which owns it and
  /// documents the semantics (ClimateViewModel).
  void set_temp_step(float step) { this->vm_.set_temp_step(step); }
  void set_min_temperature(float value) { this->vm_.set_min_temperature(value); }
  void set_max_temperature(float value) { this->vm_.set_max_temperature(value); }
  void set_hvac_modes(std::vector<std::string> modes) { this->vm_.set_hvac_modes(std::move(modes)); }
  void set_fan_modes(std::vector<std::string> modes) { this->vm_.set_fan_modes(std::move(modes)); }

  /// Center-stack fonts (optional), forwarded to the view; order-independent
  /// (the view applies a font only once its labels exist).
  void set_font(const font::Font *font) { this->dial_.apply_font(font); }
  void set_decimal_font(const font::Font *font) { this->dial_.apply_decimal_font(font); }
  void set_unit_font(const font::Font *font) { this->dial_.apply_unit_font(font); }
  void set_text_font(const font::Font *font) { this->dial_.apply_text_font(font); }
  void set_chip_font(const font::Font *font) { this->dial_.apply_chip_font(font); }
  /// The Material 3 icon font for the cards; without it the cards show text.
  void set_mode_icon_font(const font::Font *font) { this->dial_.apply_mode_icon_font(font); }
  /// Pre-rotates the dial to cancel a glass seated a few degrees off in its
  /// bezel: signed degrees, clockwise positive, a per-panel value (the view
  /// owns the mechanism - DialView::set_rotation).
  void set_rotation(float degrees) { this->dial_.set_rotation(degrees); }
  void set_encoder(rotary_encoder::RotaryEncoderSensor *encoder);
  void set_press_button(binary_sensor::BinarySensor *button);

  // --- standby (display dimming) -------------------------------------------

  /// The light to dim in standby (typically the panel backlight); without
  /// it standby does nothing visible. Available only with a light loaded.
#ifdef USE_LIGHT
  void set_backlight(light::LightState *backlight) { this->backlight_ = backlight; }
  /// The LED light driven by the HVAC action (e.g. a WS2812 ring): the
  /// named effect over the action colors while heating/cooling, off
  /// otherwise.
  void set_ambient_light(light::LightState *ambient_light) { this->ambient_light_ = ambient_light; }
  /// Effect name for the action cue, matched case-insensitively against
  /// the light's effects (default "pulse", the built-in breathing look).
  /// An unknown name logs a light-component warning and leaves the ring
  /// solid-tinted.
  void set_ambient_effect(const std::string &effect) { this->ambient_effect_ = effect; }
  /// Action colors, 0xRRGGBB.
  void set_ambient_heat_color(uint32_t rgb) { this->ambient_heat_ = rgb; }
  void set_ambient_cool_color(uint32_t rgb) { this->ambient_cool_ = rgb; }
  /// 0-255; unset: never touch the light's own level.
  void set_ambient_brightness(int level) { this->ambient_brightness_ = level; }
#endif
  void set_standby_timeout(uint32_t ms) { this->vm_.set_standby_timeout(ms); }
  void set_pixel_shift_interval(uint32_t ms) {
    this->vm_.set_pixel_shift_interval(ms);
    // The wiggle needs edge clearance the config may not provide (a flush
    // box + shift phase leaves stale bands): let the view inset the box.
    this->dial_.set_wiggle_enabled(ms != 0);
  }
  void set_active_brightness(int level) { this->vm_.set_active_brightness(level); }
  void set_standby_brightness(int level) { this->vm_.set_standby_brightness(level); }
#ifdef USE_NUMBER
  /// Levels carried by the device's own number entities (HA shows sliders
  /// for them): each publish feeds the same setter as the static option,
  /// so the level works with HA disconnected and in mock mode. Values are
  /// 0-255 (out-of-range clamps, NaN ignored); once the number publishes it
  /// owns the level - the seeding from its current state makes the bind
  /// order moot.
  void set_active_brightness_number(number::Number *number);
  void set_standby_brightness_number(number::Number *number);
#if defined(USE_LIGHT) && defined(USE_NUMBER)
  void set_ambient_brightness_number(number::Number *number);
#endif
#endif

  /// Local HA simulation for panel testing without a server. Starts
  /// immediately; requires set_obj() to have run (it needs the built view).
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
  // A bound number's clamped 0-255 level, applied through the matching
  // static option's path plus that entity group's immediate sync (see the
  // set_*_number setters and bind_level_number_).
  void apply_active_brightness_number_(int level);
  void apply_standby_brightness_number_(int level);
#if defined(USE_LIGHT) && defined(USE_NUMBER)
  void apply_ambient_brightness_number_(int level);
#endif
  /// Wire one level to one of the device's number entities: every publish
  /// (clamped through level_from_number_) and the number's current state
  /// - so bind order versus its setup() publish is moot - go through
  /// ``apply_level``. This is the whole shape of a level binding; the
  /// set_*_number entry points differ only in which level they bind.
  void bind_level_number_(number::Number *number, void (ClimateDisplay::*apply_level)(int));
#endif

  // --- timers -------------------------------------------------------------------

  /// Housekeeping: idle timeout, standby timeout, connection poll.
  static void on_housekeeping_timer_(lv_timer_t *timer);
  /// Mock mode: advance the simulated current temperature.
  static void on_mock_timer_(lv_timer_t *timer);
  /// Poll is_connected() for the offline indicator and the view model.
  void poll_connection_();
  /// Drive the backlight to the level the model wants: the standby level
  /// while dimmed, else the configured active level (or, right after a
  /// wake with no configured level, the saved pre-standby one). No-op
  /// without a backlight.
  void sync_standby_();
  /// Command a 0-255 level to the backlight (skipped while the light is
  /// off, which invalidates the applied-level cache so a re-lit light is
  /// re-driven).
  void apply_backlight_(int level);
  /// Drive the ambient LEDs from the HVAC action: the configured effect
  /// and color (see the setters), off for every other action. Equality-
  /// gated against the applied_* caches, so polling it is cheap.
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
  // Standby dimming. pre_standby_level_ is saved at dim time so a wake can
  // restore it when no active level is configured; applied_level_ caches the
  // last commanded level (-1: none) so an unchanged level never re-triggers
  // a light call; standby_dimmed_ records that a dim actually landed, so an
  // interrupted standby (light was off) restores nothing.
  light::LightState *backlight_{nullptr};
  int applied_level_{-1};
  int pre_standby_level_{-1};
  bool standby_dimmed_{false};

  // Ambient action LEDs: applied_ambient_ caches the last commanded cue
  // (the AmbientCue value from cue_for_action; -1: none) and
  // applied_ambient_brightness_ the last level (-2: none), so the poll only
  // touches the light on a real change.
  light::LightState *ambient_light_{nullptr};
  std::string ambient_effect_{"pulse"};
  uint32_t ambient_heat_{0xFF4D1A};
  uint32_t ambient_cool_{0x1A8CFF};
  int ambient_brightness_{-1};  // -1: unset, the light's own level stands
  int applied_ambient_brightness_{-2};
  int applied_ambient_{-1};
#endif

#ifdef CLIMATE_DISPLAY_SCREENSHOT
  Screenshot screenshot_{};
#endif
};

}  // namespace esphome::climate_display
