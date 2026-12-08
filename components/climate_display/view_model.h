#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace esphome::climate_display {

/// One of the selectable controls on the thermostat dial.
enum class Control : uint8_t { MODE, FAN, TARGET, LOW, HIGH };

/// How many Control values there are: sizes the fixed arrays below. A plain
/// constant, not a sentinel enumerator - switches over Control must stay
/// exhaustive under -Wswitch, so the enum carries no COUNT member.
constexpr uint8_t CONTROL_COUNT = 5;

/// Where a setpoint control's displayed value last moved from:
/// LOCAL  - a widget commit (the optimistic override; the knob drives its
///          handle, so the view moves it instantly, 1:1).
/// PUSH   - a state push (HA, or the mock's simulated push; a remote
///          change, so the view glides the handle to the new angle).
/// NONE   - never moved (the first placement snaps).
enum class SetpointSource : uint8_t { NONE, LOCAL, PUSH };

/// The selectable controls for the current HVAC mode, in cycle order.
/// Fixed-size: rotation asks for it on every focus cycle, and a std::vector
/// would heap-allocate on the target.
struct ControlOrder {
  std::array<Control, CONTROL_COUNT> items{};
  uint8_t count{0};
};

/// The interaction state machine (the whole widget drives this one enum):
///   IDLE      - nothing highlighted; rotation starts highlighting.
///   HIGHLIGHT - one control is highlighted; rotation cycles it, press selects.
///   SELECTED  - one control is selected; each detent commits one step
///               immediately, shown optimistically until HA confirms; press
///               returns to HIGHLIGHT.
enum class UiState : uint8_t { IDLE, HIGHLIGHT, SELECTED };

/// The ambient action-LED cue for an HVAC action (see ActionCue).
enum class AmbientCue : uint8_t { OFF, HEAT, COOL };

/// The dial background's state-glow tint. The values are deliberately the
/// BakedBackground's glow_tints array indices (and +1, the pre-baked
/// background variant indices - variant 0 is the plain panel); NONE drives
/// no glow.
enum class GlowTint : int8_t { NONE = -1, HEAT = 0, COOL = 1, DRY = 2, FAN = 3 };

/// The state cues an HVAC action drives, shared by every surface that
/// renders the action - the dial's background glow and the ambient action
/// LEDs. One shared table so an action can never give one surface its cue
/// and miss the other.
struct ActionCue {
  /// The dial's state-glow tint.
  GlowTint glow{GlowTint::NONE};
  /// Which configured ambient color to pulse; drying deliberately carries
  /// no ring cue (the LEDs read heat/cool only).
  AmbientCue ambient{AmbientCue::OFF};
};

/// Look up the cues for a pushed HVAC action; the empty action (before the
/// first push) drives nothing. Host-tested (tests/view_model_test.cpp).
ActionCue cue_for_action(const std::string &action);

/// The delta ring highlight: the bright arc segment between the current
/// temperature and the setpoint it sits off from, drawn only where a colored
/// zone arc lies under the current (never over the bare track). The view
/// (DialView) draws it; the rule is computed by delta_highlight() so it is
/// pure and host-tested.
struct DeltaHighlight {
  Control control{Control::TARGET};  ///< the setpoint handle the highlight runs to
  bool heat_side{true};              ///< riding the heat arc (true) or the cool arc
};

/// Clamp a 0-255 brightness level (HA's brightness scale). One home for the
/// rule: config ints, number-entity payloads and the standby/wake levels all
/// pass through it, so an out-of-range value never reaches a light call.
int clamp_brightness(int level);

/// Pure view model: the climate entity state plus the interaction state.
/// It computes what the view should show (an in-flight write stays displayed
/// until HA's confirmed push lands) and returns an intent per write for the
/// wiring layer.
///
/// No LVGL or ESPHome dependencies, and the current time is a parameter, so
/// it is host-testable (see tests/).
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
  /// The selectable HVAC modes: the configured list seeds this, then the
  /// entity's ``hvac_modes`` attribute push takes over (an empty push is
  /// ignored).
  void set_hvac_modes(const std::vector<std::string> &modes);
  /// The current fan mode, from the entity's ``fan_mode`` attribute.
  void set_fan_mode(const std::string &mode);
  /// The selectable fan modes: the configured list seeds this, then the
  /// entity's ``fan_modes`` attribute push takes over. While empty the fan
  /// control is not part of the selection cycle (most climate entities
  /// expose no fan modes).
  void set_fan_modes(const std::vector<std::string> &modes);
  void set_current_temperature(float value);
  void set_temperature(float value);
  void set_target_low(float value);
  void set_target_high(float value);
  void set_hvac_action(const std::string &action);
  /// The allowed range: configured values seed it, entity ``min_temp`` /
  /// ``max_temp`` pushes override.
  void set_min_temperature(float value);
  void set_max_temperature(float value);

  bool heat_cool() const;
  /// True when the mode exposes a single adjustable setpoint. HA defines a
  /// target temperature only for heat and cool: auto "cannot set a
  /// temperature", dry targets humidity, fan_only/off have none.
  bool single_setpoint_mode() const;
  /// True when the mode has any setpoint: single (heat/cool) or the
  /// heat_cool range.
  bool setpoint_mode() const;
  const std::string &mode() const { return this->mode_; }
  const std::string &fan_mode() const { return this->fan_mode_; }
  /// Whether the fan control exists: the entity exposes fan modes
  /// (see set_fan_modes).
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
  float min_temperature() const { return this->min_temperature_; }
  float max_temperature() const { return this->max_temperature_; }

  // --- interaction input ----------------------------------------------------

  /// A rotation detent. IDLE starts the highlight cycle, HIGHLIGHT cycles
  /// the focus; SELECTED commits one step of the focused control and returns
  /// the intent for the write path. Each commit is displayed optimistically
  /// until HA's push for that attribute confirms it — commits are never
  /// batched behind a pause: against HA's ~1 s round trip, a delayed commit
  /// snaps the display back to the stale value on every pause.
  Intent encoder_tick(int32_t delta, uint32_t now);
  /// Press: HIGHLIGHT selects, SELECTED unselects (an in-flight value stays
  /// displayed until HA confirms it).
  void press(uint32_t now);
  /// Housekeeping: applies the inactivity timeout and the standby timeout.
  void tick(uint32_t now);

  // --- standby (the display dims; the interaction states are untouched) ----

  /// Time without encoder/press input before the display enters standby
  /// (0 disables). Anchored on real input only — HA state pushes and the
  /// idle timeout never delay it. Standby overlays the interaction states
  /// (the wiring dims the backlight on the transition); any input wakes to
  /// IDLE and the wake input itself is consumed.
  void set_standby_timeout(uint32_t ms) { this->standby_timeout_ = ms; }
  bool standby() const { return this->standby_; }

  // --- pixel shift (burn-in protection) ---------------------------------------

  /// Nudge the whole widget a couple of pixels every ``ms`` so static content
  /// never stays pinned to the same panel cells (LCD image retention — see
  /// troubleshooting/ghost-image-after-long-static-display.md). 0 disables.
  /// The phase only depends on ``now`` (no state to track): the wiring feeds
  /// the result to the view every housekeeping tick.
  void set_pixel_shift_interval(uint32_t ms) { this->pixel_shift_interval_ = ms; }
  /// The shift offset (px) for the phase ``now`` lands in; (0, 0) when
  /// disabled. A four-step square: (0,0) → (2,0) → (2,2) → (0,2).
  std::pair<int16_t, int16_t> pixel_shift(uint32_t now) const;

  // --- backlight brightness (0-255 scale, the Home Assistant scale) ------

  /// Active (not-standby) level; -1 = unset. Both setters clamp to 0-255
  /// and accept values from the config or from bound number entities — the
  /// model is what makes brightness follow an entity live.
  void set_active_brightness(int level);
  /// Standby level (default 51 = 20% of 255).
  void set_standby_brightness(int level);
  /// -1 means "unset".
  int active_brightness() const { return this->active_brightness_; }
  /// The effective standby level, capped at the active one: config pairs
  /// that invert are rejected at config time, but entity-fed levels can
  /// invert at runtime. The raw value is kept, so raising the active level
  /// uncaps it again.
  int standby_brightness() const {
    if (this->active_brightness_ >= 0 && this->standby_brightness_ > this->active_brightness_)
      return this->active_brightness_;
    return this->standby_brightness_;
  }

  /// HA connection state, reported by the wiring. The optimistic display
  /// requires a commit that can actually go out (connected, or mock mode).
  /// Disconnecting drops an in-flight value: no push can confirm it, and a
  /// (re)connect pushes the real state. The wiring refreshes this from
  /// is_connected() before every commit as well as on the connection poll,
  /// so the optimism decision and the write path's send/drop decision never
  /// read different truths (the poll alone can lag a second behind).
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
  /// Where that displayed value last moved from (the view animates PUSH
  /// moves and snaps LOCAL ones; see SetpointSource). MODE/FAN: NONE.
  SetpointSource setpoint_source(Control control) const {
    return this->setpoint_sources_[static_cast<size_t>(control)];
  }
  /// The mode the card currently shows (pushed value, or in-flight commit).
  std::string displayed_mode() const;
  /// The fan mode the card currently shows (pushed value, or in-flight
  /// commit).
  std::string displayed_fan_mode() const;
  /// The delta ring highlight for the current displayed state (see
  /// DeltaHighlight), or nullopt when nothing shows: no current temperature,
  /// no (valid) setpoint, a setpoint-less mode, the current equal to its
  /// setpoint, or the current on the bare-track side of the setpoint - above
  /// it in heat, below it in cool, inside the heat_cool comfort band.
  /// The values are the *displayed* ones (optimistic commits and mode
  /// previews included); which setpoint controls exist is gated on the RAW
  /// mode, like the view's zone-arc branches - a mode preview cannot conjure
  /// an arc that is not drawn.
  std::optional<DeltaHighlight> delta_highlight() const;

  // --- mock mode (local HA simulation) ----------------------------------------------

  void start_mock();
  /// Advance the simulated current temperature one step.
  void mock_tick();
  bool mock() const { return this->mock_; }

  /// Bumped by every state change; the widget re-renders only when it moves.
  uint32_t version() const { return this->version_; }

 private:
  // --- private helpers ------------------------------------------------------

  /// The selectable controls for the current mode, in cycle order. Model-
  /// internal: host tests walk the cycle through the public input instead.
  ControlOrder control_order() const;
  /// Clamp a setpoint to the allowed range and (in heat_cool) keep the
  /// low/high pair at least one step apart.
  float clamp_setpoint(Control control, float value) const;

  void set_state_(UiState state, Control focus, uint32_t now);
  void move_focus_(int dir, uint32_t now);
  /// Wake from standby: back to IDLE, both inactivity timers re-anchored.
  void wake_(uint32_t now);
  /// Whether the focused control has a value the commit can build on.
  bool focused_value_valid() const;
  /// Commit one rotation detent of the focused control: build the intent
  /// and, when the write will actually go out, record it as the optimistic
  /// override (so consecutive detents build on it and the view shows it
  /// until HA confirms).
  Intent commit_encoder_(int32_t ticks);
  /// The setpoint a control shows / writes from: the optimistic override
  /// while one is in flight for it, the pushed value otherwise.
  float effective_setpoint_(Control control) const;
  /// The mode/fan mode to build a cycle step on: same override rule.
  const std::string &effective_mode_(bool fan) const;
  void clear_pending_adjust_() {
    if (this->pending_adjust_) {
      this->pending_adjust_ = false;
      this->touch_();
    }
  }
  float control_value_(Control control) const;
  void touch_() { ++this->version_; }

  // Widget configuration (defaults mirror the schema defaults).
  float temp_step_{0.5f};
  uint32_t standby_timeout_{300000};  // 5 min
  int active_brightness_{-1};         // -1: unset (see set_active_brightness)
  int standby_brightness_{51};        // 51/255 = 20%

  // Climate state (authoritative: only ever set from HA state pushes)
  std::string mode_{};
  std::vector<std::string> hvac_modes_{"off", "heat", "cool"};
  /// "" until the entity pushes a fan mode.
  std::string fan_mode_{};
  /// Empty = fan control hidden (see set_fan_modes).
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
  /// Standby's anchor: unlike last_input_time_, never moved by the idle
  /// timeout (which is not input).
  uint32_t last_user_input_{0};
  bool standby_{false};
  /// Pixel-shift cadence (0: disabled) — see pixel_shift().
  uint32_t pixel_shift_interval_{0};
  /// The optimistic override: the last value committed for the focused
  /// control, shown instead of the (stale) pushed value until a state push
  /// confirms it (every state setter clears the override it confirms), the
  /// focus moves, or HA disconnects. One slot suffices: a detent only ever
  /// adjusts the focused control.
  bool pending_adjust_{false};
  Control pending_adjust_control_{Control::TARGET};
  float pending_adjust_setpoint_{0.0f};
  /// The MODE/FAN card override (which card, per pending_adjust_control_).
  std::string pending_adjust_mode_{};
  /// Per-control setpoint provenance (indexed by the Control value; the
  /// MODE/FAN slots stay NONE): LOCAL from an optimistic commit, PUSH from
  /// a state setter (HA push / the mock). The view animates push moves only.
  std::array<SetpointSource, CONTROL_COUNT> setpoint_sources_{};

  // Environment
  bool connected_{false};
  bool mock_{false};
  float mock_current_{0.0f};

  uint32_t version_{0};
};

}  // namespace esphome::climate_display
