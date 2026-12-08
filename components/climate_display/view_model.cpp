#include "view_model.h"

#include <cmath>

namespace esphome::climate_display {

namespace {

/// Time without any input before the display returns to IDLE.
constexpr uint32_t IDLE_TIMEOUT_MS = 30000;

// Mock mode (local HA simulation):
/// How much the simulated current temperature moves per tick.
constexpr float MOCK_STEP = 0.1f;
/// Initial simulated current temperature and the "room" baseline it drifts
/// back to when the HVAC mode is off.
constexpr float MOCK_INITIAL_CURRENT_TEMPERATURE = 21.5f;
/// Initial simulated setpoints (the heat_cool bounds are seeded too, so the
/// mode can be cycled to heat_cool during testing).
constexpr float MOCK_INITIAL_TARGET_TEMPERATURE = 24.0f;
constexpr float MOCK_INITIAL_TARGET_LOW = 18.0f;
constexpr float MOCK_INITIAL_TARGET_HIGH = 26.0f;

float clampf(float value, float lowest, float highest) {
  return value < lowest ? lowest : (value > highest ? highest : value);
}

}  // namespace

/// Clamp a 0-255 brightness level (shared by config and entity payloads,
/// so an out-of-range value never reaches the light call; the wiring layer's
/// number-entity path rounds a float into it).
int clamp_brightness(int level) { return level < 0 ? 0 : (level > 255 ? 255 : level); }

// --- climate state -----------------------------------------------------------

void ClimateViewModel::set_mode(const std::string &mode) {
  if (mode.empty())
    return;
  this->mode_ = mode;
  if (this->pending_adjust_ && this->pending_adjust_control_ == Control::MODE)
    this->clear_pending_adjust_();
  // The mode changed the selectable controls; remap the focus if it is no
  // longer active (modes without a setpoint fall back to the mode card).
  if (!this->control_active(this->focus_)) {
    if (this->heat_cool())
      this->focus_ = Control::HIGH;
    else if (this->single_setpoint_mode())
      this->focus_ = Control::TARGET;
    else
      this->focus_ = Control::MODE;
    // A push is not user input (last_input_time_ stays untouched), and a
    // value dialed into the control that just lost focus must not survive
    // the remap.
    this->clear_pending_adjust_();
  }
  this->touch_();
}

void ClimateViewModel::set_hvac_modes(const std::vector<std::string> &modes) {
  if (modes.empty())
    return;
  this->hvac_modes_ = modes;
  this->touch_();
}

void ClimateViewModel::set_fan_mode(const std::string &mode) {
  if (mode.empty())
    return;
  this->fan_mode_ = mode;
  if (this->pending_adjust_ && this->pending_adjust_control_ == Control::FAN)
    this->clear_pending_adjust_();
  this->touch_();
}

void ClimateViewModel::set_fan_modes(const std::vector<std::string> &modes) {
  if (modes.empty())
    return;
  this->fan_modes_ = modes;
  this->touch_();
}

void ClimateViewModel::set_current_temperature(float value) {
  if (std::isnan(value))
    return;
  this->current_temperature_ = value;
  this->current_valid_ = true;
  this->touch_();
}

void ClimateViewModel::set_temperature(float value) {
  if (std::isnan(value))
    return;
  this->temperature_ = value;
  this->temperature_valid_ = true;
  this->setpoint_sources_[static_cast<size_t>(Control::TARGET)] = SetpointSource::PUSH;
  if (this->pending_adjust_ && this->pending_adjust_control_ == Control::TARGET)
    this->clear_pending_adjust_();
  this->touch_();
}

void ClimateViewModel::set_target_low(float value) {
  if (std::isnan(value))
    return;
  this->target_low_ = value;
  this->target_low_valid_ = true;
  this->setpoint_sources_[static_cast<size_t>(Control::LOW)] = SetpointSource::PUSH;
  if (this->pending_adjust_ && this->pending_adjust_control_ == Control::LOW)
    this->clear_pending_adjust_();
  this->touch_();
}

void ClimateViewModel::set_target_high(float value) {
  if (std::isnan(value))
    return;
  this->target_high_ = value;
  this->target_high_valid_ = true;
  this->setpoint_sources_[static_cast<size_t>(Control::HIGH)] = SetpointSource::PUSH;
  if (this->pending_adjust_ && this->pending_adjust_control_ == Control::HIGH)
    this->clear_pending_adjust_();
  this->touch_();
}

void ClimateViewModel::set_hvac_action(const std::string &action) {
  if (action.empty())
    return;
  this->action_ = action;
  this->touch_();
}

void ClimateViewModel::set_min_temperature(float value) {
  if (std::isnan(value))
    return;
  this->min_temperature_ = value;
  this->touch_();
}

void ClimateViewModel::set_max_temperature(float value) {
  if (std::isnan(value))
    return;
  this->max_temperature_ = value;
  this->touch_();
}

// --- backlight brightness ------------------------------------------------------

void ClimateViewModel::set_active_brightness(int level) {
  const int clamped = clamp_brightness(level);
  if (clamped == this->active_brightness_)
    return;
  this->active_brightness_ = clamped;
  this->touch_();
}

void ClimateViewModel::set_standby_brightness(int level) {
  const int clamped = clamp_brightness(level);
  if (clamped == this->standby_brightness_)
    return;
  this->standby_brightness_ = clamped;
  this->touch_();
}

bool ClimateViewModel::heat_cool() const { return this->mode_ == "heat_cool"; }

bool ClimateViewModel::single_setpoint_mode() const { return this->mode_ == "heat" || this->mode_ == "cool"; }

bool ClimateViewModel::setpoint_mode() const { return this->single_setpoint_mode() || this->heat_cool(); }

// --- action cues ------------------------------------------------------------------

ActionCue cue_for_action(const std::string &action) {
  // One action->cue table feeds both the dial's glow and the ambient LEDs,
  // so every action drives both cues consistently. GlowTint values are the
  // tint/variant table indices (view_model.h).
  if (action == "heating" || action == "preheating")
    return {GlowTint::HEAT, AmbientCue::HEAT};
  if (action == "cooling")
    return {GlowTint::COOL, AmbientCue::COOL};
  if (action == "drying")
    return {GlowTint::DRY, AmbientCue::OFF};  // the amber glow only: no dry ring cue
  if (action == "fan")
    return {GlowTint::FAN, AmbientCue::OFF};  // the grey glow only: the LEDs read heat/cool only
  return {GlowTint::NONE, AmbientCue::OFF};   // idle/off/unknown, and "" before the first push
}

// --- interaction input ---------------------------------------------------------

ClimateViewModel::Intent ClimateViewModel::encoder_tick(int32_t delta, uint32_t now) {
  if (this->standby_) {
    this->wake_(now);  // the rotation is consumed: it wakes, it does not highlight
    return Intent{};
  }
  this->last_input_time_ = now;
  this->last_user_input_ = now;
  const int dir = delta > 0 ? 1 : -1;
  if (this->ui_state_ == UiState::IDLE) {
    // First rotation starts the highlight cycle; further detents cycle it.
    const auto order = this->control_order();
    this->set_state_(UiState::HIGHLIGHT, dir > 0 ? order.items[0] : order.items[order.count - 1], now);
    return Intent{};
  }
  if (this->ui_state_ == UiState::HIGHLIGHT) {
    this->move_focus_(dir, now);
    return Intent{};
  }
  // SELECTED: commit every detent right away, shown optimistically until HA
  // confirms. Batching commits behind a pause would fight HA's ~1 s round
  // trip: the preview snaps back to the stale value on every pause.
  return this->commit_encoder_(delta);
}

void ClimateViewModel::press(uint32_t now) {
  if (this->standby_) {
    this->wake_(now);  // consumed: it wakes, it does not select
    return;
  }
  this->last_input_time_ = now;
  this->last_user_input_ = now;
  if (this->ui_state_ == UiState::HIGHLIGHT)
    this->set_state_(UiState::SELECTED, this->focus_, now);
  else if (this->ui_state_ == UiState::SELECTED)
    // Unselect: every detent already went out, nothing to commit; the
    // in-flight value (same focus) stays displayed until HA confirms.
    this->set_state_(UiState::HIGHLIGHT, this->focus_, now);
  // IDLE: press does nothing.
}

void ClimateViewModel::tick(uint32_t now) {
  if (this->ui_state_ != UiState::IDLE && now - this->last_input_time_ >= IDLE_TIMEOUT_MS)
    this->set_state_(UiState::IDLE, this->focus_, now);
  if (!this->standby_ && this->standby_timeout_ > 0 &&
      now - this->last_user_input_ >= this->standby_timeout_) {
    this->standby_ = true;
    this->touch_();  // the wiring layer dims the backlight on the version move
  }
}

// --- pixel shift (burn-in protection) ----------------------------------------

namespace {

// Nudge distance and the four-step square the phase walks. 2 px is enough to
// move glyph edges off their retention cells at these panel sizes while
// staying invisible against the matching page background.
constexpr int16_t PIXEL_SHIFT_PX = 2;
constexpr std::pair<int16_t, int16_t> PIXEL_SHIFT_PHASES[4] = {
    {0, 0}, {PIXEL_SHIFT_PX, 0}, {PIXEL_SHIFT_PX, PIXEL_SHIFT_PX}, {0, PIXEL_SHIFT_PX},
};

}  // namespace

std::pair<int16_t, int16_t> ClimateViewModel::pixel_shift(uint32_t now) const {
  if (this->pixel_shift_interval_ == 0)
    return {0, 0};
  return PIXEL_SHIFT_PHASES[(now / this->pixel_shift_interval_) % 4];
}

// --- interaction state -----------------------------------------------------------

ControlOrder ClimateViewModel::control_order() const {
  ControlOrder order;
  // The primary interaction is the temperature, so the setpoint controls
  // lead the cycle (low/hot then high/cold in heat_cool, the single target
  // otherwise), followed by the mode card and the fan card.
  if (this->heat_cool()) {
    order.items[order.count++] = Control::LOW;
    order.items[order.count++] = Control::HIGH;
  } else if (this->single_setpoint_mode()) {
    order.items[order.count++] = Control::TARGET;
  }
  order.items[order.count++] = Control::MODE;
  if (this->fan_mode_enabled())
    order.items[order.count++] = Control::FAN;
  // Modes without a setpoint contribute no setpoint control.
  return order;
}

bool ClimateViewModel::control_active(Control control) const {
  switch (control) {
    case Control::MODE:
      return true;
    case Control::FAN:
      return this->fan_mode_enabled();
    case Control::TARGET:
      return this->single_setpoint_mode();
    case Control::LOW:
    case Control::HIGH:
      return this->heat_cool();
  }
  // Exhaustive over Control (-Wswitch flags new enumerators).
  return false;
}

void ClimateViewModel::set_state_(UiState state, Control focus, uint32_t now) {
  if (focus != this->focus_)
    this->clear_pending_adjust_();  // an override must never show for another control
  this->ui_state_ = state;
  this->focus_ = focus;
  this->last_input_time_ = now;
  this->touch_();
}

void ClimateViewModel::wake_(uint32_t now) {
  this->standby_ = false;
  // Any input wakes to IDLE - normally the 30 s idle timeout already got
  // there; forcing it matters when a short standby timeout arrives
  // mid-interaction. Both inactivity timers re-anchor on the wake input.
  this->set_state_(UiState::IDLE, this->focus_, now);
  this->last_user_input_ = now;
}

void ClimateViewModel::move_focus_(int dir, uint32_t now) {
  const auto order = this->control_order();
  uint8_t index = 0;
  for (uint8_t i = 0; i < order.count; i++) {
    if (order.items[i] == this->focus_) {
      index = i;
      break;
    }
  }
  int next = (static_cast<int>(index) + dir) % static_cast<int>(order.count);
  if (next < 0)
    next += static_cast<int>(order.count);
  // Routed through set_state_ so the focus change also drops the override.
  this->set_state_(UiState::HIGHLIGHT, order.items[static_cast<uint8_t>(next)], now);
}

bool ClimateViewModel::focused_value_valid() const {
  switch (this->focus_) {
    case Control::TARGET:
      return this->temperature_valid_;
    case Control::LOW:
      return this->target_low_valid_;
    case Control::HIGH:
      return this->target_high_valid_;
    case Control::MODE:
    case Control::FAN:
      // String lists, always committable.
      return true;
  }
  // Exhaustive; see control_active().
  return false;
}

ClimateViewModel::Intent ClimateViewModel::commit_encoder_(int32_t ticks) {
  Intent intent;
  if (ticks == 0)
    return intent;
  // Only mirror a write that will actually go out (the wiring drops what it
  // can't: an unreachable HA, or a setpoint the entity never gave a value for).
  const bool optimistic = (this->mock_ || this->connected_) && this->focused_value_valid();
  if (this->focus_ == Control::MODE || this->focus_ == Control::FAN) {
    // Cycle the mode list (hvac_modes or fan_modes) by the detent's ticks;
    // consecutive detents build on the previous commit, not the stale push.
    const bool fan = this->focus_ == Control::FAN;
    const std::vector<std::string> &modes = fan ? this->fan_modes_ : this->hvac_modes_;
    const std::string &current = this->effective_mode_(fan);
    if (modes.empty())
      return intent;
    const int n = static_cast<int>(modes.size());
    int index = 0;
    for (int i = 0; i < n; i++) {
      if (modes[static_cast<size_t>(i)] == current) {
        index = i;
        break;
      }
    }
    int next = (index + static_cast<int>(ticks)) % n;
    if (next < 0)
      next += n;
    intent.type = fan ? Intent::Type::SET_FAN_MODE : Intent::Type::SET_HVAC_MODE;
    intent.mode = modes[static_cast<size_t>(next)];
    if (optimistic) {
      this->pending_adjust_ = true;
      this->pending_adjust_control_ = this->focus_;
      this->pending_adjust_mode_ = intent.mode;
      this->touch_();
    }
    return intent;
  }
  const float delta = static_cast<float>(ticks) * this->temp_step_;
  switch (this->focus_) {
    case Control::TARGET:
      intent.type = Intent::Type::SET_TEMPERATURE;
      break;
    case Control::LOW:
      intent.type = Intent::Type::SET_TARGET_LOW;
      break;
    case Control::HIGH:
      intent.type = Intent::Type::SET_TARGET_HIGH;
      break;
    case Control::MODE:
    case Control::FAN:
      break;  // cycled as lists above
  }
  if (intent.type == Intent::Type::NONE)
    return intent;
  intent.value = this->clamp_setpoint(this->focus_, this->effective_setpoint_(this->focus_) + delta);
  if (optimistic) {
    this->pending_adjust_ = true;
    this->pending_adjust_control_ = this->focus_;
    this->pending_adjust_setpoint_ = intent.value;
    // A knob-driven move: the view snaps the handle (it tracks the knob 1:1).
    this->setpoint_sources_[static_cast<size_t>(this->focus_)] = SetpointSource::LOCAL;
    this->touch_();
  }
  return intent;
}

float ClimateViewModel::effective_setpoint_(Control control) const {
  if (this->pending_adjust_ && this->pending_adjust_control_ == control)
    return this->pending_adjust_setpoint_;
  return this->control_value_(control);
}

const std::string &ClimateViewModel::effective_mode_(bool fan) const {
  const Control control = fan ? Control::FAN : Control::MODE;
  if (this->pending_adjust_ && this->pending_adjust_control_ == control)
    return this->pending_adjust_mode_;
  return fan ? this->fan_mode_ : this->mode_;
}

// --- render queries ----------------------------------------------------------------

float ClimateViewModel::displayed_setpoint(Control control) const {
  return this->clamp_setpoint(control, this->effective_setpoint_(control));
}

std::string ClimateViewModel::displayed_mode() const {
  if (this->pending_adjust_ && this->pending_adjust_control_ == Control::MODE)
    return this->pending_adjust_mode_;
  return this->mode_;
}

std::string ClimateViewModel::displayed_fan_mode() const {
  if (this->pending_adjust_ && this->pending_adjust_control_ == Control::FAN)
    return this->pending_adjust_mode_;
  return this->fan_mode_;
}

std::optional<DeltaHighlight> ClimateViewModel::delta_highlight() const {
  // The rule mirrors the zone-arc spans the view draws (DialView::
  // write_zone_arcs_): the heat arc spans dial start .. setpoint, the cool
  // arc setpoint .. dial end, and in heat_cool both, with the comfort band
  // between the bounds on the bare track. The highlight rides a zone arc, so
  // it exists only where one lies under the current temperature. Which arcs
  // (and setpoint handles) exist gates on the RAW mode - exactly what the
  // view branches on - while the heat/cool direction test reads the
  // displayed mode, like the view's arc branch. A mode PREVIEW naming
  // heat/cool while HA still holds a setpoint-less mode must not name a
  // highlight: the view draws no arc and no handle under the raw mode.
  if (!this->current_valid_)
    return std::nullopt;
  if (this->heat_cool()) {
    if (this->target_low_valid() &&
        this->current_temperature_ < this->displayed_setpoint(Control::LOW))
      return DeltaHighlight{Control::LOW, true};
    if (this->target_high_valid() &&
        this->current_temperature_ > this->displayed_setpoint(Control::HIGH))
      return DeltaHighlight{Control::HIGH, false};
    return std::nullopt;
  }
  if (!this->single_setpoint_mode())
    return std::nullopt;  // raw mode has no setpoint control (off, auto, ...)
  if (!this->temperature_valid_)
    return std::nullopt;
  const float target = this->displayed_setpoint(Control::TARGET);
  const std::string mode = this->displayed_mode();
  if (mode == "heat" && this->current_temperature_ < target)
    return DeltaHighlight{Control::TARGET, true};
  if (mode == "cool" && this->current_temperature_ > target)
    return DeltaHighlight{Control::TARGET, false};
  return std::nullopt;  // equal (zero gap), a mode preview, or a setpoint-less mode
}

// --- clamp -----------------------------------------------------------------------------

float ClimateViewModel::clamp_setpoint(Control control, float value) const {
  value = clampf(value, this->min_temperature_, this->max_temperature_);
  if (this->heat_cool()) {
    // Keep the heat_cool bounds at least one step apart.
    if (control == Control::LOW && this->target_high_valid_)
      value = clampf(value, this->min_temperature_, this->target_high_ - this->temp_step_);
    if (control == Control::HIGH && this->target_low_valid_)
      value = clampf(value, this->target_low_ + this->temp_step_, this->max_temperature_);
  }
  return value;
}

float ClimateViewModel::control_value_(Control control) const {
  switch (control) {
    case Control::TARGET:
      return this->temperature_;
    case Control::LOW:
      return this->target_low_;
    case Control::HIGH:
      return this->target_high_;
    case Control::MODE:
    case Control::FAN:
      // Not setpoints; the view never asks for them meaningfully.
      return this->min_temperature_;
  }
  // Exhaustive over Control: see control_active().
  return this->min_temperature_;
}

// --- mock mode (local HA simulation) -----------------------------------------------------

void ClimateViewModel::start_mock() {
  this->mock_ = true;
  // Seed through the same setters real HA pushes use: the simulation
  // exercises exactly the same path.
  this->mock_current_ = MOCK_INITIAL_CURRENT_TEMPERATURE;
  this->set_current_temperature(this->mock_current_);
  this->set_mode("heat");
  this->set_temperature(MOCK_INITIAL_TARGET_TEMPERATURE);
  this->set_target_low(MOCK_INITIAL_TARGET_LOW);
  this->set_target_high(MOCK_INITIAL_TARGET_HIGH);
  this->set_hvac_action("heating");
  // No attribute pushes arrive in mock mode: seed a fan mode from the
  // configured list when there is one.
  if (!this->fan_modes_.empty())
    this->set_fan_mode(this->fan_modes_.front());
}

void ClimateViewModel::mock_tick() {
  const float target = this->temperature_valid() ? this->temperature_ : MOCK_INITIAL_TARGET_TEMPERATURE;
  const float low = this->target_low_valid() ? this->target_low_ : this->min_temperature_;
  const float high = this->target_high_valid() ? this->target_high_ : this->max_temperature_;
  const bool heat_cool = this->heat_cool();
  // Move the simulated current temperature the way a real unit would.
  if (this->mode_ == "off") {
    const float diff = MOCK_INITIAL_CURRENT_TEMPERATURE - this->mock_current_;
    this->mock_current_ += (diff > 0.0f) ? MOCK_STEP : -MOCK_STEP;
    if ((diff > 0.0f && this->mock_current_ > MOCK_INITIAL_CURRENT_TEMPERATURE) ||
        (diff < 0.0f && this->mock_current_ < MOCK_INITIAL_CURRENT_TEMPERATURE)) {
      this->mock_current_ = MOCK_INITIAL_CURRENT_TEMPERATURE;
    }
  } else if (heat_cool) {
    // Heat below the low bound, cool above the high bound, idle inside.
    if (this->mock_current_ < low - 0.05f)
      this->mock_current_ += MOCK_STEP;
    else if (this->mock_current_ > high + 0.05f)
      this->mock_current_ -= MOCK_STEP;
  } else {
    // Heat only warms, cool only chills; other modes (auto, ...) move in
    // whichever direction closes the gap to the target.
    const bool heating = this->mode_ == "heat";
    const bool cooling = this->mode_ == "cool";
    if ((heating || !cooling) && this->mock_current_ < target - 0.05f)
      this->mock_current_ += MOCK_STEP;
    else if ((cooling || !heating) && this->mock_current_ > target + 0.05f)
      this->mock_current_ -= MOCK_STEP;
  }
  std::string action = "idle";
  if (heat_cool) {
    if (this->mock_current_ < low - 0.05f)
      action = "heating";
    else if (this->mock_current_ > high + 0.05f)
      action = "cooling";
  } else if (this->mode_ == "heat" && this->mock_current_ < target - 0.05f) {
    action = "heating";
  } else if (this->mode_ == "cool" && this->mock_current_ > target + 0.05f) {
    action = "cooling";
  } else if (this->mode_ == "fan_only") {
    action = "fan";  // what HA's fan_only mode reports: blowing, no heat/cool
  }
  this->set_current_temperature(this->mock_current_);
  this->set_hvac_action(action);
}

}  // namespace esphome::climate_display
