#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace esphome::climate_display {

/// One of the selectable controls on the thermostat dial.
enum class Control : uint8_t { MODE, FAN, TARGET, LOW, HIGH };

/// The selectable controls for the current HVAC mode, in cycle order.
/// Fixed-size (the most any mode offers is mode + fan + low + high = 4):
/// rotation calls control_order() (the IDLE start and every HIGHLIGHT focus
/// cycle), and a std::vector there would heap-allocate on the target.
struct ControlOrder {
  std::array<Control, 5> items{};
  uint8_t count{0};
};

/// The interaction state machine:
///   IDLE      - nothing highlighted; rotation starts highlighting.
///   HIGHLIGHT - one control is highlighted; rotation cycles the highlight,
///               press selects the highlighted control.
///   SELECTED  - one control is selected; each rotation detent commits one
///               step immediately and shows it optimistically until Home
///               Assistant's confirmed push arrives; press returns to
///               HIGHLIGHT (the in-flight value stays displayed).
enum class UiState : uint8_t { IDLE, HIGHLIGHT, SELECTED };

/// Pure view model for the climate display. Holds the climate entity state
/// and the interaction state, computes what the view should show (an
/// in-flight write stays displayed optimistically until Home Assistant's
/// confirmed push lands) and returns an intent per write for the wiring.
///
/// It has no LVGL or ESPHome dependencies and takes the current time as a
/// parameter.
class ClimateViewModel {
 public:
  /// A change to apply to the climate entity (the write path).
  struct Intent {
    enum class Type : uint8_t {
      NONE,
      SET_TEMPERATURE,
      SET_TARGET_LOW,
      SET_TARGET_HIGH,
      SET_HVAC_MODE,
      SET_FAN_MODE,
    };
    Type type{Type::NONE};
    float value{0.0f};
    std::string mode;
    bool empty() const { return type == Type::NONE; }
  };

  // --- widget configuration (from the generated setters) ---------------------

  /// How far one encoder tick moves a setpoint.
  void set_temp_step(float step) { this->temp_step_ = step; }

  // --- climate state (set from HA state pushes / the mock) -----------------

  void set_mode(const std::string &mode);
  /// The selectable HVAC modes. Seeded from the widget configuration, then
  /// replaced by the entity's ``hvac_modes`` attribute once Home Assistant
  /// pushes it (an empty list is ignored).
  void set_hvac_modes(const std::vector<std::string> &modes);
  /// The current fan mode, set from the entity's ``fan_mode`` attribute.
  void set_fan_mode(const std::string &mode);
  /// The selectable fan modes. Empty until the widget configuration or the
  /// entity's ``fan_modes`` attribute provides a list; while empty the fan
  /// control is not part of the selection cycle (most climate entities don't
  /// expose fan modes).
  void set_fan_modes(const std::vector<std::string> &modes);
  void set_current_temperature(float value);
  void set_temperature(float value);
  void set_target_low(float value);
  void set_target_high(float value);
  void set_hvac_action(const std::string &action);
  /// The allowed range. The widget configuration seeds it (the setters run
  /// in setup, before any HA push can arrive); the entity's ``min_temp`` /
  /// ``max_temp`` attributes then override it.
  void set_min_temperature(float value);
  void set_max_temperature(float value);

  bool heat_cool() const;
  /// True when the current HVAC mode exposes a single adjustable setpoint.
  /// HA defines a target temperature only for heat and cool: auto states
  /// "You cannot set a temperature in this mode", dry targets humidity, and
  /// fan_only/off have none.
  bool single_setpoint_mode() const;
  /// True when the mode has any setpoint: the single one (heat/cool) or the
  /// heat_cool range.
  bool setpoint_mode() const;
  const std::string &mode() const { return this->mode_; }
  const std::string &fan_mode() const { return this->fan_mode_; }
  /// Whether the fan control exists: the entity exposes fan modes (the
  /// configured fallback or a ``fan_modes`` attribute push).
  bool fan_mode_enabled() const { return !this->fan_modes_.empty(); }
  const std::string &hvac_action() const { return this->action_; }
  bool current_valid() const { return this->current_valid_; }
  float current_temperature() const { return this->current_temperature_; }
  bool temperature_valid() const { return this->temperature_valid_; }
  float temperature() const { return this->temperature_; }
  bool target_low_valid() const { return this->target_low_valid_; }
  float target_low() const { return this->target_low_; }
  bool target_high_valid() const { return this->target_high_valid_; }
  float target_high() const { return this->target_high_; }
  /// Allowed range; Home Assistant ``min_temp``/``max_temp`` pushes override
  /// the configured values.
  float min_temperature() const { return this->min_temperature_; }
  float max_temperature() const { return this->max_temperature_; }

  // --- interaction input ----------------------------------------------------

  /// A rotation detent. IDLE starts the highlight cycle, HIGHLIGHT cycles the
  /// focus; SELECTED commits one step of the focused control immediately and
  /// returns the intent for the write path. The committed value is displayed
  /// optimistically until Home Assistant confirms it with a state push for
  /// the matching attribute (no debounce pause: the HA round trip made a
  /// deferred commit feel laggy and its revert-and-catch-up jumped).
  Intent encoder_tick(int32_t delta, uint32_t now);
  /// Press: advances the interaction state (HIGHLIGHT selects, SELECTED
  /// unselects; an in-flight optimistic value stays displayed until HA
  /// confirms it).
  void press(uint32_t now);
  /// Housekeeping: applies the inactivity timeout and the standby timeout.
  void tick(uint32_t now);

  // --- standby (the display dims; the interaction states are untouched) ----

  /// Time without encoder/press input before the display enters standby
  /// (0 disables it). The timeout is anchored on real input only: HA state
  /// pushes and the 30 s idle timeout never delay standby. Standby overlays
  /// the interaction states (the wiring layer dims the backlight on the
  /// transition); any input wakes the display back to IDLE and the wake
  /// input itself is consumed.
  void set_standby_timeout(uint32_t ms) { this->standby_timeout_ = ms; }
  bool standby() const { return this->standby_; }

  // --- backlight brightness (0-255 scale) ----------------------------------

  /// Active (not-standby) backlight level; unset (-1) until the widget
  /// configuration or an entity push sets it. Entity-fed values arrive
  /// through the same setter: Home Assistant pushes feed the model, which
  /// is what makes the brightness follow an HA entity live. Both setters
  /// clamp to 0-255.
  void set_active_brightness(int level);
  /// Standby level (default 51 = 20% of 255).
  void set_standby_brightness(int level);
  /// -1 means "unset" (only ever observable for the active level).
  int active_brightness() const { return this->active_brightness_; }
  /// The effective standby level: never above the active level. The static
  /// config pair is rejected at config time, but entity-followed levels
  /// change at runtime, so the cap applies on read (the raw value is kept,
  /// so raising the active level uncaps it).
  int standby_brightness() const {
    if (this->active_brightness_ >= 0 && this->standby_brightness_ > this->active_brightness_)
      return this->active_brightness_;
    return this->standby_brightness_;
  }

  /// The widget reports the HA connection state; a commit can only take
  /// effect when connected (or in mock mode), which gates the optimistic
  /// display. Losing the connection also drops an in-flight optimistic
  /// value: no push can confirm it, and the (re)connect pushes the real
  /// state.
  void set_connected(bool connected) {
    if (!connected)
      this->clear_pending_adjust_();
    this->connected_ = connected;
  }
  bool connected() const { return this->connected_; }

  // --- interaction state (queried by the view) --------------------------------

  UiState ui_state() const { return this->ui_state_; }
  Control focus() const { return this->focus_; }
  /// True if ``control`` is selectable in the current HVAC mode.
  bool control_active(Control control) const;

  // --- render queries (optimistic display included) ---------------------------------

  /// The value a setpoint control currently shows: the pushed value, or the
  /// optimistically-committed one while a write for it is in flight.
  float displayed_setpoint(Control control) const;
  /// The mode the card currently shows (pushed value, or in-flight commit).
  std::string displayed_mode() const;
  /// The fan mode the card currently shows (pushed value, or in-flight
  /// commit).
  std::string displayed_fan_mode() const;

  // --- mock mode (local HA simulation) ----------------------------------------------

  void start_mock();
  /// Advance the simulated current temperature one step.
  void mock_tick();
  bool mock() const { return this->mock_; }

  /// Bumped by every state change; the widget re-renders only when it moves.
  uint32_t version() const { return this->version_; }

 private:
  /// The selectable controls for the current HVAC mode, in cycle order —
  /// model-internal: rotation enters/cycles through it (host tests walk the
  /// cycle through the public input instead of calling this).
  ControlOrder control_order() const;
  /// Clamp a setpoint to the allowed range and (in heat_cool) keep the
  /// low/high pair at least one step apart.
  float clamp_setpoint(Control control, float value) const;

  void set_state_(UiState state, Control focus, uint32_t now);
  void move_focus_(int dir, uint32_t now);
  /// Wake from standby: back to IDLE, both inactivity timers re-anchored.
  void wake_(uint32_t now);
  /// Whether the focused control has a current value the commit can build on.
  bool focused_value_valid() const;
  /// Commit one rotation detent of the focused control: build the intent,
  /// and - when the write will actually be sent - record it as the
  /// optimistic override so consecutive detents build on it and the view
  /// shows it until Home Assistant confirms.
  Intent commit_encoder_(int32_t ticks);
  /// The value a setpoint control shows / writes from: the optimistic
  /// override while one is in flight for it, the pushed value otherwise.
  float effective_setpoint_(Control control) const;
  /// The mode / fan mode to build a cycle step on: the optimistic override
  /// while one is in flight for that card, the pushed value otherwise.
  const std::string &effective_mode_(bool fan) const;
  void clear_pending_adjust_() {
    if (this->pending_adjust_) {
      this->pending_adjust_ = false;
      this->touch_();
    }
  }
  float control_value_(Control control) const;
  void touch_() { ++this->version_; }

  // Widget configuration (defaults match the schema defaults the generated
  // setters always re-apply).
  float temp_step_{0.5f};
  uint32_t standby_timeout_{300000};  // 5 min
  int active_brightness_{-1};         // -1: unset (see set_active_brightness)
  int standby_brightness_{51};        // 51/255 = 20%

  // Climate state (authoritative: only ever set from HA state pushes)
  std::string mode_{};
  /// The selectable modes; starts at the configured fallback and is replaced
  /// by the entity's ``hvac_modes`` attribute push (see set_hvac_modes).
  std::vector<std::string> hvac_modes_{"off", "heat", "cool"};
  /// The current fan mode ("" until Home Assistant pushes it).
  std::string fan_mode_{};
  /// The selectable fan modes; starts empty (fan control hidden) and is
  /// filled from the widget configuration or the entity's ``fan_modes``
  /// attribute push (see set_fan_modes).
  std::vector<std::string> fan_modes_{};
  std::string action_{};
  bool current_valid_{false};
  float current_temperature_{0.0f};
  bool temperature_valid_{false};
  float temperature_{0.0f};
  bool target_low_valid_{false};
  float target_low_{0.0f};
  bool target_high_valid_{false};
  float target_high_{0.0f};
  float min_temperature_{10.0f};
  float max_temperature_{30.0f};

  // Interaction state
  UiState ui_state_{UiState::IDLE};
  Control focus_{Control::TARGET};
  uint32_t last_input_time_{0};
  /// Last encoder/press input, the standby anchor: unlike last_input_time_
  /// it is never moved by the idle timeout (which re-anchors through
  /// set_state_ without being input).
  uint32_t last_user_input_{0};
  bool standby_{false};
  /// The optimistic override: the last value committed for the control the
  /// user is adjusting, shown instead of the (stale) pushed value until
  /// Home Assistant confirms it with a state push for the matching
  /// attribute (every state setter clears the override it confirms), the
  /// focus moves elsewhere, or HA disconnects. One slot suffices: a detent
  /// only ever adjusts the focused control.
  bool pending_adjust_{false};
  Control pending_adjust_control_{Control::TARGET};
  float pending_adjust_setpoint_{0.0f};
  /// The MODE/FAN card override (which card, per pending_adjust_control_).
  std::string pending_adjust_mode_{};

  // Environment
  bool connected_{false};
  bool mock_{false};
  float mock_current_{0.0f};

  uint32_t version_{0};
};

}  // namespace esphome::climate_display
