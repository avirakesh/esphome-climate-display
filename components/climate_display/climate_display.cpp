#include "climate_display.h"

#include <cstddef>
#include <cstdio>
#include <map>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::climate_display {

namespace {

/// Housekeeping period: encoder commit check, idle timeout, connection poll.
constexpr uint32_t HOUSEKEEPING_PERIOD_MS = 100;
/// How often the HA connection state is checked for the offline indicator.
constexpr uint32_t CONNECTION_POLL_PERIOD_MS = 1000;
/// How often the simulated current temperature changes in mock mode.
constexpr uint32_t MOCK_PERIOD_MS = 1000;

/// Parse a list of strings as pushed by Home Assistant: the integration
/// serializes non-scalar attributes with Python's str(), so a list arrives as
/// a Python repr, e.g. ``['off', 'heat', 'cool']``. Collects the quoted items
/// (single or double quotes); returns an empty vector when nothing parses.
std::vector<std::string> parse_quoted_list(const std::string &text) {
  std::vector<std::string> items;
  std::string item;
  char quote = 0;
  for (const char c : text) {
    if (quote != 0) {
      if (c == quote) {
        if (!item.empty())
          items.push_back(item);
        item.clear();
        quote = 0;
      } else {
        item.push_back(c);
      }
    } else if (c == '\'' || c == '"') {
      quote = c;
    }
  }
  return items;
}

}  // namespace

void ClimateDisplay::set_obj(lv_obj_t *obj) {
  this->LvCompound::set_obj(obj);
  this->dial_.attach(obj);
  if (this->font_ != nullptr)
    this->dial_.apply_font(this->font_);
  if (this->font_decimal_ != nullptr)
    this->dial_.apply_decimal_font(this->font_decimal_);
  if (this->font_unit_ != nullptr)
    this->dial_.apply_unit_font(this->font_unit_);
  if (this->font_text_ != nullptr)
    this->dial_.apply_text_font(this->font_text_);
  if (this->font_chip_ != nullptr)
    this->dial_.apply_chip_font(this->font_chip_);
  this->view_attached_ = true;
  this->housekeeping_timer_ = lv_timer_create(&ClimateDisplay::on_housekeeping_timer_, HOUSEKEEPING_PERIOD_MS, this);
  this->maybe_render_();
}

void ClimateDisplay::set_entity_id(const std::string &entity_id) {
  this->entity_id_ = entity_id;
  this->subscribe_();
}

void ClimateDisplay::set_font(const font::Font *font) {
  this->font_ = font;
  if (this->view_attached_)
    this->dial_.apply_font(font);
}

void ClimateDisplay::set_decimal_font(const font::Font *font) {
  this->font_decimal_ = font;
  if (this->view_attached_)
    this->dial_.apply_decimal_font(font);
}

void ClimateDisplay::set_unit_font(const font::Font *font) {
  this->font_unit_ = font;
  if (this->view_attached_)
    this->dial_.apply_unit_font(font);
}

void ClimateDisplay::set_text_font(const font::Font *font) {
  this->font_text_ = font;
  if (this->view_attached_)
    this->dial_.apply_text_font(font);
}

void ClimateDisplay::set_chip_font(const font::Font *font) {
  this->font_chip_ = font;
  if (this->view_attached_)
    this->dial_.apply_chip_font(font);
}

void ClimateDisplay::set_mode_icon_font(const font::Font *font) {
  this->font_mode_icon_ = font;
  if (this->view_attached_)
    this->dial_.apply_mode_icon_font(font);
}

void ClimateDisplay::set_encoder(rotary_encoder::RotaryEncoderSensor *encoder) {
  if (encoder == nullptr)
    return;
  // The listener receives the absolute counter value; the delta drives the
  // interaction state machine (highlight cycling or value adjustment).
  encoder->register_listener([this](int32_t count) {
    if (!this->encoder_initialized_) {
      // Skip the first report (the counter may have been restored from RTC).
      this->encoder_initialized_ = true;
      this->last_encoder_count_ = count;
      return;
    }
    const int32_t delta = count - this->last_encoder_count_;
    this->last_encoder_count_ = count;
    if (delta != 0) {
      this->vm_.encoder_tick(delta, millis());
      this->maybe_render_();
    }
  });
}

void ClimateDisplay::set_press_button(binary_sensor::BinarySensor *button) {
  if (button == nullptr)
    return;
  button->add_on_state_callback([this](bool state) {
    if (state) {
      const auto intent = this->vm_.press(millis());
      if (!intent.empty())
        this->apply_intent_(intent);
      this->maybe_render_();
    }
  });
}

void ClimateDisplay::subscribe_() {
  // Bare state is the HVAC mode; the rest are attributes. Note the attribute
  // names are Home Assistant's climate attribute names: `temperature` (single
  // setpoint), `target_temp_low` / `target_temp_high` (heat_cool bounds),
  // `hvac_modes` (selectable modes), `fan_mode` / `fan_modes` (fan control),
  // `min_temp` / `max_temp` (allowed range).
  // global_api_server is already constructed at this point (all component
  // objects are allocated before setup runs), so subscriptions registered
  // here are sent when HA connects, even though the API server's own setup()
  // runs later.
  this->subscribe_homeassistant_state(&ClimateDisplay::on_hvac_mode_, this->entity_id_);
  this->subscribe_homeassistant_state(&ClimateDisplay::on_hvac_modes_, this->entity_id_, "hvac_modes");
  this->subscribe_homeassistant_state(&ClimateDisplay::on_current_temperature_, this->entity_id_,
                                      "current_temperature");
  this->subscribe_homeassistant_state(&ClimateDisplay::on_temperature_, this->entity_id_, "temperature");
  this->subscribe_homeassistant_state(&ClimateDisplay::on_target_low_, this->entity_id_, "target_temp_low");
  this->subscribe_homeassistant_state(&ClimateDisplay::on_target_high_, this->entity_id_, "target_temp_high");
  this->subscribe_homeassistant_state(&ClimateDisplay::on_hvac_action_, this->entity_id_, "hvac_action");
  this->subscribe_homeassistant_state(&ClimateDisplay::on_fan_mode_, this->entity_id_, "fan_mode");
  this->subscribe_homeassistant_state(&ClimateDisplay::on_fan_modes_, this->entity_id_, "fan_modes");
  this->subscribe_homeassistant_state(&ClimateDisplay::on_min_temp_, this->entity_id_, "min_temp");
  this->subscribe_homeassistant_state(&ClimateDisplay::on_max_temp_, this->entity_id_, "max_temp");
}

void ClimateDisplay::maybe_render_() {
  if (!this->view_attached_)
    return;
  if (this->vm_.version() != this->rendered_version_) {
    this->rendered_version_ = this->vm_.version();
    this->dial_.render(this->vm_);
  }
}

void ClimateDisplay::on_housekeeping_timer_(lv_timer_t *timer) {
  auto *self = static_cast<ClimateDisplay *>(lv_timer_get_user_data(timer));
  const uint32_t now = millis();
  const auto intent = self->vm_.tick(now);
  if (!intent.empty())
    self->apply_intent_(intent);
  if (now - self->last_connection_poll_ >= CONNECTION_POLL_PERIOD_MS) {
    self->last_connection_poll_ = now;
    self->poll_connection_();
  }
  self->maybe_render_();
}

// --- HA state callbacks (read path) -------------------------------------------------------

void ClimateDisplay::on_hvac_mode_(StringRef state) {
  if (state.empty())
    return;
  this->vm_.set_mode(state.c_str());
  this->maybe_render_();
}

void ClimateDisplay::on_current_temperature_(StringRef state) {
  if (state.empty())
    return;
  size_t pos = 0;
  const float value = stof(state, &pos);
  if (pos == 0)
    return;
  this->vm_.set_current_temperature(value);
  this->maybe_render_();
}

void ClimateDisplay::on_temperature_(StringRef state) {
  if (state.empty())
    return;
  size_t pos = 0;
  const float value = stof(state, &pos);
  if (pos == 0)
    return;
  this->vm_.set_temperature(value);
  this->maybe_render_();
}

void ClimateDisplay::on_target_low_(StringRef state) {
  if (state.empty())
    return;
  size_t pos = 0;
  const float value = stof(state, &pos);
  if (pos == 0)
    return;
  this->vm_.set_target_low(value);
  this->maybe_render_();
}

void ClimateDisplay::on_target_high_(StringRef state) {
  if (state.empty())
    return;
  size_t pos = 0;
  const float value = stof(state, &pos);
  if (pos == 0)
    return;
  this->vm_.set_target_high(value);
  this->maybe_render_();
}

void ClimateDisplay::on_hvac_action_(StringRef state) {
  if (state.empty())
    return;
  this->vm_.set_hvac_action(state.c_str());
  this->maybe_render_();
}

void ClimateDisplay::on_hvac_modes_(StringRef state) {
  if (state.empty())
    return;
  // The entity's mode list replaces the configured fallback; ignore an empty
  // parse so an unexpected payload can't wipe the list.
  const auto modes = parse_quoted_list(state.c_str());
  if (modes.empty())
    return;
  this->vm_.set_hvac_modes(modes);
  this->maybe_render_();
}

void ClimateDisplay::on_fan_mode_(StringRef state) {
  if (state.empty())
    return;
  this->vm_.set_fan_mode(state.c_str());
  this->maybe_render_();
}

void ClimateDisplay::on_fan_modes_(StringRef state) {
  if (state.empty())
    return;
  // The entity's fan mode list replaces the configured fallback; ignore an
  // empty parse so an unexpected payload can't wipe the list.
  const auto modes = parse_quoted_list(state.c_str());
  if (modes.empty())
    return;
  this->vm_.set_fan_modes(modes);
  this->maybe_render_();
}

void ClimateDisplay::on_min_temp_(StringRef state) {
  if (state.empty())
    return;
  size_t pos = 0;
  const float value = stof(state, &pos);
  if (pos == 0)
    return;
  this->vm_.set_min_temperature(value);
  this->maybe_render_();
}

void ClimateDisplay::on_max_temp_(StringRef state) {
  if (state.empty())
    return;
  size_t pos = 0;
  const float value = stof(state, &pos);
  if (pos == 0)
    return;
  this->vm_.set_max_temperature(value);
  this->maybe_render_();
}

// --- controls (write path) --------------------------------------------------------------------

void ClimateDisplay::apply_intent_(const ClimateViewModel::Intent &intent) {
  if (intent.empty())
    return;
  if (this->vm_.mock()) {
    // Simulate the HA round trip: apply the change locally; the confirmed
    // "state push" is the view model update itself.
    switch (intent.type) {
      case ClimateViewModel::Intent::Type::SET_TEMPERATURE:
        this->vm_.set_temperature(intent.value);
        break;
      case ClimateViewModel::Intent::Type::SET_TARGET_LOW:
        this->vm_.set_target_low(intent.value);
        break;
      case ClimateViewModel::Intent::Type::SET_TARGET_HIGH:
        this->vm_.set_target_high(intent.value);
        break;
      case ClimateViewModel::Intent::Type::SET_HVAC_MODE:
        this->vm_.set_mode(intent.mode);
        break;
      case ClimateViewModel::Intent::Type::SET_FAN_MODE:
        this->vm_.set_fan_mode(intent.mode);
        break;
      default:
        break;
    }
    this->maybe_render_();
    return;
  }
  // Silently no-op while HA is unreachable: the confirmed state (which would
  // refresh the panel) can't come back, so don't show optimistic changes. A
  // setpoint commit also no-ops without a valid current value.
  switch (intent.type) {
    case ClimateViewModel::Intent::Type::SET_TEMPERATURE:
      if (this->is_connected() && this->vm_.temperature_valid())
        this->call_set_temperature_("temperature", intent.value);
      break;
    case ClimateViewModel::Intent::Type::SET_TARGET_LOW:
      if (this->is_connected() && this->vm_.target_low_valid())
        this->call_set_temperature_("temperature_low", intent.value);
      break;
    case ClimateViewModel::Intent::Type::SET_TARGET_HIGH:
      if (this->is_connected() && this->vm_.target_high_valid())
        this->call_set_temperature_("temperature_high", intent.value);
      break;
    case ClimateViewModel::Intent::Type::SET_HVAC_MODE:
      if (this->is_connected() && !intent.mode.empty()) {
        const auto data = std::map<std::string, std::string>{{"entity_id", this->entity_id_},
                                                             {"hvac_mode", intent.mode}};
        this->call_homeassistant_service("climate.set_hvac_mode", data);
      }
      break;
    case ClimateViewModel::Intent::Type::SET_FAN_MODE:
      if (this->is_connected() && !intent.mode.empty()) {
        const auto data = std::map<std::string, std::string>{{"entity_id", this->entity_id_},
                                                             {"fan_mode", intent.mode}};
        this->call_homeassistant_service("climate.set_fan_mode", data);
      }
      break;
    default:
      break;
  }
}

void ClimateDisplay::call_set_temperature_(const char *attribute, float value) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%.1f", value);
  const auto data = std::map<std::string, std::string>{{"entity_id", this->entity_id_},
                                                       {attribute, buf}};
  this->call_homeassistant_service("climate.set_temperature", data);
}

// --- "HA offline" indicator ----------------------------------------------------------------------

void ClimateDisplay::poll_connection_() {
  this->vm_.set_connected(this->is_connected());
  if (this->vm_.mock())
    return;  // mock mode: the offline indicator stays hidden
  this->dial_.set_offline(!this->is_connected());
}

// --- mock mode (local HA simulation) -------------------------------------------------------------------

void ClimateDisplay::set_mock() {
  this->vm_.start_mock();
  this->dial_.set_offline(false);
  this->mock_timer_ = lv_timer_create(&ClimateDisplay::on_mock_timer_, MOCK_PERIOD_MS, this);
  this->maybe_render_();
}

void ClimateDisplay::on_mock_timer_(lv_timer_t *timer) {
  auto *self = static_cast<ClimateDisplay *>(lv_timer_get_user_data(timer));
  self->vm_.mock_tick();
  self->maybe_render_();
}

}  // namespace esphome::climate_display
