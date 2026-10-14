#pragma once

#include <cstdint>
#include <string>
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
// add_on_state_callback, get_lv_font) are inline. No USE_* component guard
// exists for rotary_encoder, and the setters are only emitted when the
// corresponding entity is configured, so the component is loaded anyway.
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/font/font.h"
#include "esphome/components/rotary_encoder/rotary_encoder.h"

namespace esphome::climate_display {

/// LVGL widget that renders the state of a Home Assistant climate entity and
/// acts as a basic remote for it.
///
/// The climate entity lives in Home Assistant. This widget subscribes to its
/// state and attributes over the native API (CustomAPIDevice) and renders the
/// current temperature, target temperature, HVAC mode and HVAC action in
/// LVGL labels it builds inside its container object. Touch buttons, a rotary
/// encoder and a press button call the ``climate.set_hvac_mode`` and
/// ``climate.set_temperature`` services. Home Assistant applies the change and
/// pushes the confirmed state back through the same subscriptions, so the
/// panel only ever shows what HA has actually set. While HA is unreachable,
/// controls silently no-op and an "HA offline" indicator is shown.
class ClimateDisplay : public api::CustomAPIDevice, public lvgl::LvCompound {
 public:
  // --- configuration (called from generated code) -------------------------

  void set_entity_id(const std::string &entity_id) { this->entity_id_ = entity_id; }
  void set_temp_step(float step) { this->temp_step_ = step; }
  void set_min_temperature(float value) { this->min_temperature_ = value; }
  void set_max_temperature(float value) { this->max_temperature_ = value; }
  void set_hvac_modes(std::vector<std::string> modes) { this->hvac_modes_ = std::move(modes); }

  void set_font(const font::Font *font);
  void set_encoder(rotary_encoder::RotaryEncoderSensor *encoder);
  void set_press_button(binary_sensor::BinarySensor *button);

  /// Enable local mock mode (simulate HA for panel testing without a server).
  /// Must be called after set_obj(); starts the simulation immediately.
  void set_mock();

  void set_obj(lv_obj_t *obj) override;

 protected:
  /// Build the labels and buttons inside the container object.
  void setup_ui_();
  /// Subscribe to the climate entity's state and attributes.
  void subscribe_();
  /// Create a button with a centered label, wired to ``handler``.
  lv_obj_t *add_button_(lv_obj_t *parent, const char *text, void (*handler)(lv_event_t *));

  // --- HA state callbacks (read path) --------------------------------------

  void on_hvac_mode_(StringRef state);
  void on_current_temperature_(StringRef state);
  void on_target_temperature_(StringRef state);
  void on_hvac_action_(StringRef state);

  // --- controls (write path) ------------------------------------------------

  void set_target_temperature_(float value);
  void set_hvac_mode_(const std::string &mode);
  void cycle_hvac_mode_();

  // --- touch button handlers -------------------------------------------------

  void on_mode_button_();
  void on_decrease_button_();
  void on_increase_button_();
  static void static_on_mode_button_(lv_event_t *event);
  static void static_on_decrease_button_(lv_event_t *event);
  static void static_on_increase_button_(lv_event_t *event);

  // --- rotary encoder: accumulate ticks, debounce, then commit ---------------

  void commit_encoder_();
  static void on_debounce_timer_(lv_timer_t *timer);
  /// Show the pending (uncommitted) adjustment in the target label so every
  /// tick registers visibly while the debounce is still waiting.
  void update_target_preview_();

  // --- "HA offline" indicator -------------------------------------------------

  void poll_connection_();
  static void on_connection_timer_(lv_timer_t *timer);

  // --- mock mode (local HA simulation) ------------------------------------------

  void start_mock_();
  static void on_mock_timer_(lv_timer_t *timer);

  // --- state ------------------------------------------------------------------

  // Configuration
  std::string entity_id_{};
  float temp_step_{0.5f};
  float min_temperature_{10.0f};
  float max_temperature_{30.0f};
  std::vector<std::string> hvac_modes_{};
  const font::Font *font_{nullptr};
  rotary_encoder::RotaryEncoderSensor *encoder_{nullptr};
  binary_sensor::BinarySensor *press_button_{nullptr};

  // UI objects
  lv_obj_t *current_temp_label_{};
  lv_obj_t *target_temp_label_{};
  lv_obj_t *mode_label_{};
  lv_obj_t *action_label_{};
  lv_obj_t *offline_label_{};

  // Mock mode
  bool mock_{false};
  float mock_current_{0.0f};
  lv_timer_t *mock_timer_{nullptr};

  // Climate state (authoritative: only ever set from HA state pushes)
  bool target_temperature_valid_{};
  float target_temperature_{0.0f};
  std::string hvac_mode_{};

  // Rotary encoder debounce state
  bool encoder_initialized_{};
  int32_t last_encoder_count_{0};
  int32_t pending_ticks_{0};
  uint32_t last_tick_time_{0};
  lv_timer_t *debounce_timer_{nullptr};
  lv_timer_t *connection_timer_{nullptr};
};

}  // namespace esphome::climate_display
