#include "climate_display.h"

#include <cstddef>
#include <cstdio>
#include <map>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::climate_display {

namespace {

/// Pause after the last encoder tick before the accumulated change is sent.
constexpr uint32_t ENCODER_DEBOUNCE_MS = 500;
/// How often the debounce timer checks for a quiet period.
constexpr uint32_t ENCODER_POLL_PERIOD_MS = 100;
/// How often the HA connection state is checked for the offline indicator.
constexpr uint32_t CONNECTION_POLL_PERIOD_MS = 1000;
/// Size of the scratch buffers used to format label text.
constexpr size_t TEXT_BUFFER_SIZE = 24;

// Mock mode (local HA simulation):
/// How often the simulated current temperature changes.
constexpr uint32_t MOCK_PERIOD_MS = 1000;
/// How much the simulated current temperature moves per tick.
constexpr float MOCK_STEP = 0.1f;
/// Initial simulated current temperature and the "room" baseline it drifts
/// back to when the HVAC mode is off.
constexpr float MOCK_INITIAL_CURRENT_TEMPERATURE = 21.5f;
/// Initial simulated target temperature.
constexpr float MOCK_INITIAL_TARGET_TEMPERATURE = 24.0f;

}  // namespace

void ClimateDisplay::set_obj(lv_obj_t *obj) {
  this->LvCompound::set_obj(obj);
  this->setup_ui_();
  this->subscribe_();
}

void ClimateDisplay::set_font(const font::Font *font) {
  this->font_ = font;
  if (this->current_temp_label_ != nullptr) {
    // get_lv_font() exists under USE_LVGL_FONT, which the widget registers
    // through its LVGL "font" use. (The font::Font* convenience overload in
    // lvgl_esphome.h lives in namespace esphome::lvgl and is not visible
    // here.)
    lv_obj_set_style_text_font(this->current_temp_label_, this->font_->get_lv_font(), 0);
  }
}

void ClimateDisplay::set_encoder(rotary_encoder::RotaryEncoderSensor *encoder) {
  this->encoder_ = encoder;
  if (this->encoder_ == nullptr)
    return;
  // The listener receives the absolute counter value; accumulate the delta
  // and let the debounce timer commit it after a pause, so fast turns don't
  // spam HA with service calls.
  this->encoder_->register_listener([this](int32_t count) {
    if (!this->encoder_initialized_) {
      // Skip the first report (the counter may have been restored from RTC).
      this->encoder_initialized_ = true;
      this->last_encoder_count_ = count;
      return;
    }
    const int32_t delta = count - this->last_encoder_count_;
    this->last_encoder_count_ = count;
    if (delta != 0) {
      this->pending_ticks_ += delta;
      this->last_tick_time_ = millis();
      this->update_target_preview_();
    }
  });
  this->debounce_timer_ = lv_timer_create(&ClimateDisplay::on_debounce_timer_,
                                          ENCODER_POLL_PERIOD_MS, this);
}
void ClimateDisplay::set_press_button(binary_sensor::BinarySensor *button) {
  this->press_button_ = button;
  if (this->press_button_ == nullptr)
    return;
  this->press_button_->add_on_state_callback([this](bool state) {
    if (state) {
      this->cycle_hvac_mode_();
    }
  });
}

void ClimateDisplay::setup_ui_() {
  lv_obj_clear_flag(this->obj, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(this->obj, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(this->obj, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

  this->current_temp_label_ = lv_label_create(this->obj);
  lv_label_set_text(this->current_temp_label_, "--");

  this->target_temp_label_ = lv_label_create(this->obj);
  lv_label_set_text(this->target_temp_label_, "target --");

  this->mode_label_ = lv_label_create(this->obj);
  lv_label_set_text(this->mode_label_, "--");

  this->action_label_ = lv_label_create(this->obj);
  lv_label_set_text(this->action_label_, "--");

  lv_obj_t *button_row = lv_obj_create(this->obj);
  lv_obj_remove_style_all(button_row);
  lv_obj_clear_flag(button_row, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(button_row, LV_FLEX_FLOW_ROW);
  lv_obj_set_width(button_row, LV_SIZE_CONTENT);
  lv_obj_set_height(button_row, LV_SIZE_CONTENT);
  this->add_button_(button_row, "Mode", &ClimateDisplay::static_on_mode_button_);
  this->add_button_(button_row, "-", &ClimateDisplay::static_on_decrease_button_);
  this->add_button_(button_row, "+", &ClimateDisplay::static_on_increase_button_);

  this->offline_label_ = lv_label_create(this->obj);
  lv_label_set_text(this->offline_label_, "HA offline");
  lv_obj_add_flag(this->offline_label_, LV_OBJ_FLAG_HIDDEN);

  this->connection_timer_ = lv_timer_create(&ClimateDisplay::on_connection_timer_,
                                            CONNECTION_POLL_PERIOD_MS, this);
}

void ClimateDisplay::subscribe_() {
  // Bare state is the HVAC mode; the rest are attributes. global_api_server is
  // already constructed at this point (all component objects are allocated
  // before setup runs), so subscriptions registered here are sent when HA
  // connects, even though the API server's own setup() runs later.
  this->subscribe_homeassistant_state(&ClimateDisplay::on_hvac_mode_, this->entity_id_);
  this->subscribe_homeassistant_state(&ClimateDisplay::on_current_temperature_, this->entity_id_,
                                      "current_temperature");
  this->subscribe_homeassistant_state(&ClimateDisplay::on_target_temperature_, this->entity_id_,
                                      "target_temperature");
  this->subscribe_homeassistant_state(&ClimateDisplay::on_hvac_action_, this->entity_id_,
                                      "hvac_action");
}

lv_obj_t *ClimateDisplay::add_button_(lv_obj_t *parent, const char *text,
                                      void (*handler)(lv_event_t *)) {
  lv_obj_t *button = lv_button_create(parent);
  lv_obj_t *label = lv_label_create(button);
  lv_label_set_text(label, text);
  lv_obj_center(label);
  lvgl::LvglComponent::add_event_cb(button, handler, LV_EVENT_CLICKED, this);
  return button;
}

// --- HA state callbacks ------------------------------------------------------

void ClimateDisplay::on_hvac_mode_(StringRef state) {
  if (state.empty())
    return;
  this->hvac_mode_ = state.str();
  lv_label_set_text(this->mode_label_, this->hvac_mode_.c_str());
}

void ClimateDisplay::on_current_temperature_(StringRef state) {
  if (state.empty())
    return;
  size_t pos = 0;
  const float value = stof(state, &pos);
  if (pos == 0)
    return;
  char buf[TEXT_BUFFER_SIZE];
  snprintf(buf, sizeof(buf), "%.1f", value);
  lv_label_set_text(this->current_temp_label_, buf);
}

void ClimateDisplay::on_target_temperature_(StringRef state) {
  if (state.empty())
    return;
  size_t pos = 0;
  const float value = stof(state, &pos);
  if (pos == 0)
    return;
  this->target_temperature_ = value;
  this->target_temperature_valid_ = true;
  char buf[TEXT_BUFFER_SIZE];
  snprintf(buf, sizeof(buf), "target %.1f", value);
  lv_label_set_text(this->target_temp_label_, buf);
}

void ClimateDisplay::on_hvac_action_(StringRef state) {
  if (state.empty())
    return;
  lv_label_set_text(this->action_label_, state.c_str());
}

// --- controls -----------------------------------------------------------------

void ClimateDisplay::set_target_temperature_(float value) {
  value = clamp_at_least(value, this->min_temperature_);
  value = clamp_at_most(value, this->max_temperature_);
  if (this->mock_) {
    // Simulate the HA round trip: apply the change locally and refresh the
    // label through the same handler a confirmed state push would use.
    char buf[TEXT_BUFFER_SIZE];
    snprintf(buf, sizeof(buf), "%.1f", value);
    this->on_target_temperature_(StringRef(buf));
    return;
  }
  // Silently no-op while HA is unreachable: the confirmed state (which would
  // refresh the panel) can't come back, so don't show optimistic changes.
  if (!this->is_connected() || !this->target_temperature_valid_)
    return;
  char buf[TEXT_BUFFER_SIZE];
  snprintf(buf, sizeof(buf), "%.1f", value);
  const auto data = std::map<std::string, std::string>{{"entity_id", this->entity_id_},
                                                       {"temperature", buf}};
  this->call_homeassistant_service("climate.set_temperature", data);
}

void ClimateDisplay::set_hvac_mode_(const std::string &mode) {
  if (mode.empty())
    return;
  if (this->mock_) {
    // Simulate the HA round trip (see set_target_temperature_).
    this->on_hvac_mode_(StringRef(mode.c_str()));
    return;
  }
  if (!this->is_connected())
    return;
  const auto data = std::map<std::string, std::string>{{"entity_id", this->entity_id_},
                                                       {"hvac_mode", mode}};
  this->call_homeassistant_service("climate.set_hvac_mode", data);
}

void ClimateDisplay::cycle_hvac_mode_() {
  if (this->hvac_modes_.empty())
    return;
  // Find the current mode in the cycle list and wrap to the next one; if the
  // current mode isn't in the list, jump to the first.
  size_t index = 0;
  for (size_t i = 0; i < this->hvac_modes_.size(); i++) {
    if (this->hvac_modes_[i] == this->hvac_mode_) {
      index = (i + 1) % this->hvac_modes_.size();
      break;
    }
  }
  this->set_hvac_mode_(this->hvac_modes_[index]);
}

// --- touch button handlers ------------------------------------------------------

void ClimateDisplay::on_mode_button_() { this->cycle_hvac_mode_(); }

void ClimateDisplay::on_decrease_button_() {
  this->set_target_temperature_(this->target_temperature_ - this->temp_step_);
}

void ClimateDisplay::on_increase_button_() {
  this->set_target_temperature_(this->target_temperature_ + this->temp_step_);
}

void ClimateDisplay::static_on_mode_button_(lv_event_t *event) {
  static_cast<ClimateDisplay *>(lv_event_get_user_data(event))->on_mode_button_();
}

void ClimateDisplay::static_on_decrease_button_(lv_event_t *event) {
  static_cast<ClimateDisplay *>(lv_event_get_user_data(event))->on_decrease_button_();
}

void ClimateDisplay::static_on_increase_button_(lv_event_t *event) {
  static_cast<ClimateDisplay *>(lv_event_get_user_data(event))->on_increase_button_();
}

// --- rotary encoder -----------------------------------------------------------------

void ClimateDisplay::commit_encoder_() {
  const float delta = static_cast<float>(this->pending_ticks_) * this->temp_step_;
  this->pending_ticks_ = 0;
  this->set_target_temperature_(this->target_temperature_ + delta);
}

void ClimateDisplay::on_debounce_timer_(lv_timer_t *timer) {
  auto *self = static_cast<ClimateDisplay *>(lv_timer_get_user_data(timer));
  if (self->pending_ticks_ != 0 && millis() - self->last_tick_time_ >= ENCODER_DEBOUNCE_MS) {
    self->commit_encoder_();
  }
}

void ClimateDisplay::update_target_preview_() {
  if (this->pending_ticks_ == 0)
    return;
  // Only preview a change the commit will actually send.
  if (!this->mock_ && (!this->is_connected() || !this->target_temperature_valid_))
    return;
  const float value = clamp(this->target_temperature_ + static_cast<float>(this->pending_ticks_) * this->temp_step_,
                            this->min_temperature_, this->max_temperature_);
  char buf[TEXT_BUFFER_SIZE];
  snprintf(buf, sizeof(buf), "target %.1f", value);
  lv_label_set_text(this->target_temp_label_, buf);
}

// --- "HA offline" indicator -------------------------------------------------------------

void ClimateDisplay::poll_connection_() {
  if (this->mock_)
    return;  // mock mode: the offline indicator stays hidden
  if (this->is_connected()) {
    lv_obj_add_flag(this->offline_label_, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_clear_flag(this->offline_label_, LV_OBJ_FLAG_HIDDEN);
  }
}

void ClimateDisplay::on_connection_timer_(lv_timer_t *timer) {
  static_cast<ClimateDisplay *>(lv_timer_get_user_data(timer))->poll_connection_();
}

// --- mock mode (local HA simulation) -------------------------------------------------

void ClimateDisplay::set_mock() {
  this->mock_ = true;
  this->start_mock_();
}

void ClimateDisplay::start_mock_() {
  // Seed a state through the same handlers that real HA state pushes use, so
  // the simulation exercises exactly the same rendering path.
  this->mock_current_ = MOCK_INITIAL_CURRENT_TEMPERATURE;
  char buf[TEXT_BUFFER_SIZE];
  snprintf(buf, sizeof(buf), "%.1f", this->mock_current_);
  this->on_current_temperature_(StringRef(buf));
  this->on_hvac_mode_(StringRef("heat"));
  snprintf(buf, sizeof(buf), "%.1f", MOCK_INITIAL_TARGET_TEMPERATURE);
  this->on_target_temperature_(StringRef(buf));
  this->on_hvac_action_(StringRef("heating"));
  // The simulated data counts as "connected"; keep the offline label hidden.
  lv_obj_add_flag(this->offline_label_, LV_OBJ_FLAG_HIDDEN);
  this->mock_timer_ = lv_timer_create(&ClimateDisplay::on_mock_timer_, MOCK_PERIOD_MS, this);
}

void ClimateDisplay::on_mock_timer_(lv_timer_t *timer) {
  auto *self = static_cast<ClimateDisplay *>(lv_timer_get_user_data(timer));
  const float target = self->target_temperature_valid_ ? self->target_temperature_
                                                       : MOCK_INITIAL_TARGET_TEMPERATURE;
  // Move the simulated current temperature the way a real unit would: toward
  // the target while heating/cooling, back to the room baseline when off.
  if (self->hvac_mode_ == "off") {
    const float diff = MOCK_INITIAL_CURRENT_TEMPERATURE - self->mock_current_;
    self->mock_current_ += (diff > 0.0f) ? MOCK_STEP : -MOCK_STEP;
    if ((diff > 0.0f && self->mock_current_ > MOCK_INITIAL_CURRENT_TEMPERATURE) ||
        (diff < 0.0f && self->mock_current_ < MOCK_INITIAL_CURRENT_TEMPERATURE)) {
      self->mock_current_ = MOCK_INITIAL_CURRENT_TEMPERATURE;
    }
  } else {
    // Heat only warms, cool only chills; other modes (auto, ...) move in
    // whichever direction closes the gap.
    const bool heating = self->hvac_mode_ == "heat";
    const bool cooling = self->hvac_mode_ == "cool";
    if ((heating || !cooling) && self->mock_current_ < target - 0.05f)
      self->mock_current_ += MOCK_STEP;
    else if ((cooling || !heating) && self->mock_current_ > target + 0.05f)
      self->mock_current_ -= MOCK_STEP;
  }
  const char *action = "idle";
  if (self->hvac_mode_ == "heat" && self->mock_current_ < target - 0.05f)
    action = "heating";
  else if (self->hvac_mode_ == "cool" && self->mock_current_ > target + 0.05f)
    action = "cooling";
  char buf[TEXT_BUFFER_SIZE];
  snprintf(buf, sizeof(buf), "%.1f", self->mock_current_);
  lv_label_set_text(self->current_temp_label_, buf);
  lv_label_set_text(self->action_label_, action);
}

}  // namespace esphome::climate_display
