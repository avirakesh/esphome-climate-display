#include "climate_display.h"

#include <cstddef>
#include <cmath>
#include <cstdio>
#include <map>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::climate_display {

namespace {

constexpr const char *TAG = "climate_display";

/// Housekeeping period: idle timeout, standby timeout, connection poll.
constexpr uint32_t HOUSEKEEPING_PERIOD_MS = 100;
/// How often the HA connection state is checked for the offline indicator.
constexpr uint32_t CONNECTION_POLL_PERIOD_MS = 1000;
/// Text-fit check cadence: every 20 housekeeping ticks (2 s). Overflow is a
/// static sizing mistake, so a short lag before the warning is fine.
constexpr uint8_t FIT_WARN_PERIOD_POLLS = 20;
/// How often the simulated current temperature changes in mock mode.
constexpr uint32_t MOCK_PERIOD_MS = 1000;

// Ambient action-LED states (values of applied_ambient_; -1 = never
// commanded).
constexpr int AMBIENT_OFF = 0;
constexpr int AMBIENT_HEAT = 1;
constexpr int AMBIENT_COOL = 2;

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

/// Parse a float attribute pushed by Home Assistant; NaN means "no value".
/// Empty payloads and unparsable garbage (``unavailable``, ``None``) consume
/// no characters; the ``isfinite`` check closes the rest: str() serializes a
/// NaN float as "nan", which std::strtof happily parses, and a NaN would
/// survive every clampf comparison and reach snprintf ("nan" on the panel)
/// and the arc angles. The view-model setters ignore NaN as a backstop.
float parse_or_nan_(StringRef state) {
  if (state.empty())
    return NAN;
  size_t pos = 0;
  const float value = stof(state, &pos);
  if (pos == 0 || !std::isfinite(value))
    return NAN;
  return value;
}

#ifdef USE_NUMBER
/// A bound number entity's published value as a 0-255 level, the same scale
/// the brightness options use (-1: ignore this publish). Out-of-range values
/// clamp - an entity declared wider must not reach the light call with a
/// level the light cannot represent; NaN (a never-published entity) drops.
int level_from_number_(float value) {
  if (!std::isfinite(value))
    return -1;
  const float rounded = std::lround(value);
  return rounded < 0 ? 0 : (rounded > 255 ? 255 : static_cast<int>(rounded));
}
#endif  // USE_NUMBER

/// The intent type's HA-service-style name, for the log lines.
const char *intent_name(const ClimateViewModel::Intent &intent) {
  switch (intent.type) {
    case ClimateViewModel::Intent::Type::SET_TEMPERATURE:
      return "set_temperature";
    case ClimateViewModel::Intent::Type::SET_TARGET_LOW:
      return "set_target_low";
    case ClimateViewModel::Intent::Type::SET_TARGET_HIGH:
      return "set_target_high";
    case ClimateViewModel::Intent::Type::SET_HVAC_MODE:
      return "set_hvac_mode";
    case ClimateViewModel::Intent::Type::SET_FAN_MODE:
      return "set_fan_mode";
    case ClimateViewModel::Intent::Type::NONE:
      return "none";
  }
  return "unknown";
}

}  // namespace

void ClimateDisplay::set_obj(lv_obj_t *obj) {
  this->LvCompound::set_obj(obj);
  this->dial_.attach(obj);
  // No fonts applied here: codegen emits the setters after set_obj(), and each
  // one forwards to the view (see the header), so they arrive on their own.
  this->view_attached_ = true;
  // Never deleted: user_data is `this`, and the object lives until reboot
  // (see the Lifetime note on the class) - teardown must delete the timers.
  this->housekeeping_timer_ = lv_timer_create(&ClimateDisplay::on_housekeeping_timer_, HOUSEKEEPING_PERIOD_MS, this);
  this->maybe_render_();
}

void ClimateDisplay::set_entity_id(const std::string &entity_id) {
  this->entity_id_ = entity_id;
  this->subscribe_();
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
      // In SELECTED state a detent commits immediately: apply the returned
      // intent right away so the write (or the mock state update) races no
      // further than the optimistic display inside the view model.
      const auto intent = this->vm_.encoder_tick(delta, millis());
      this->sync_standby_();  // a standby wake should brighten right away
      if (!intent.empty())
        this->apply_intent_(intent);
      this->maybe_render_();
    }
  });
}

void ClimateDisplay::set_press_button(binary_sensor::BinarySensor *button) {
  if (button == nullptr)
    return;
  button->add_on_state_callback([this](bool state) {
    if (state) {
      this->vm_.press(millis());
      this->sync_standby_();  // a standby wake should brighten right away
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
  ESP_LOGD(TAG, "watching %s: 11 state/attribute subscriptions", this->entity_id_.c_str());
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
  self->vm_.tick(now);
  // Standby entry lands here (the housekeeping poll is what observes the
  // timeout); wake is usually applied earlier, from the input handlers.
  self->sync_standby_();
  // Ambient LEDs follow the HVAC action (equality-gated; covers real HA
  // pushes and mock-mode simulation alike).
  self->sync_ambient_();
  if (now - self->last_connection_poll_ >= CONNECTION_POLL_PERIOD_MS) {
    self->last_connection_poll_ = now;
    self->poll_connection_();
  }
  // Geometry correction (deferred out of the LVGL size event - see the
  // pending_*_ fields in DialView): runs here, on the main-loop task,
  // outside LVGL's layout pass.
  self->dial_.poll_pending_box_();
  // Text-fit check every ~2 s: catches a font choice that no longer fits a
  // resized dial (the warnings are diff-gated in DialView, cheap to poll).
  if (++self->fit_warn_div_ >= FIT_WARN_PERIOD_POLLS) {
    self->fit_warn_div_ = 0;
    self->dial_.warn_fit_();
  }
  self->maybe_render_();
}

// --- HA state callbacks (read path) -------------------------------------------------------
// Every body is "push into the view model, render". The guards that protect
// the state live where they can also be host-tested: parse_or_nan_ rejects
// unparseable and non-finite payloads (NaN), and the view-model setters
// ignore empty strings/lists and NaN, so an "unavailable" push leaves the
// last value in place and maybe_render_() is a cheap no-op (the view-model
// version does not change).
// Strings go through StringRef::str() (length-based), not c_str(): the API
// null-terminates only non-empty pushed states, so an empty state's c_str()
// could read past the field.

void ClimateDisplay::on_hvac_mode_(StringRef state) {
  this->vm_.set_mode(state.str());
  this->maybe_render_();
}

void ClimateDisplay::on_current_temperature_(StringRef state) {
  this->vm_.set_current_temperature(parse_or_nan_(state));
  this->maybe_render_();
}

void ClimateDisplay::on_temperature_(StringRef state) {
  this->vm_.set_temperature(parse_or_nan_(state));
  this->maybe_render_();
}

void ClimateDisplay::on_target_low_(StringRef state) {
  this->vm_.set_target_low(parse_or_nan_(state));
  this->maybe_render_();
}

void ClimateDisplay::on_target_high_(StringRef state) {
  this->vm_.set_target_high(parse_or_nan_(state));
  this->maybe_render_();
}

void ClimateDisplay::on_hvac_action_(StringRef state) {
  this->vm_.set_hvac_action(state.str());
  this->maybe_render_();
}

void ClimateDisplay::on_hvac_modes_(StringRef state) {
  // The entity's mode list replaces the configured fallback; an empty parse
  // is ignored (the setter keeps the current list).
  const auto modes = parse_quoted_list(state.str());
  if (modes.empty()) {
    if (!state.empty())
      ESP_LOGW(TAG, "unparsable hvac_modes payload: '%s'", state.c_str());
    return;
  }
  ESP_LOGD(TAG, "hvac_modes replaced with %u entries", static_cast<unsigned>(modes.size()));
  this->vm_.set_hvac_modes(modes);
  this->maybe_render_();
}

void ClimateDisplay::on_fan_mode_(StringRef state) {
  this->vm_.set_fan_mode(state.str());
  this->maybe_render_();
}

void ClimateDisplay::on_fan_modes_(StringRef state) {
  // The entity's fan mode list replaces the configured fallback; an empty
  // parse is ignored (the setter keeps the current list).
  const auto modes = parse_quoted_list(state.str());
  if (modes.empty()) {
    if (!state.empty())
      ESP_LOGW(TAG, "unparsable fan_modes payload: '%s'", state.c_str());
    return;
  }
  ESP_LOGD(TAG, "fan_modes replaced with %u entries", static_cast<unsigned>(modes.size()));
  this->vm_.set_fan_modes(modes);
  this->maybe_render_();
}

void ClimateDisplay::on_min_temp_(StringRef state) {
  this->vm_.set_min_temperature(parse_or_nan_(state));
  this->maybe_render_();
}

void ClimateDisplay::on_max_temp_(StringRef state) {
  this->vm_.set_max_temperature(parse_or_nan_(state));
  this->maybe_render_();
}

// --- controls (write path) --------------------------------------------------------------------

void ClimateDisplay::apply_intent_(const ClimateViewModel::Intent &intent) {
  if (intent.empty())
    return;
  // One switch for both paths (every case is exhaustive after A4): in mock
  // mode the intent is applied to the local simulated state, where the
  // view-model update itself stands in for HA's confirmed state push, so the
  // render happens here; the real path calls the HA service and the panel
  // refreshes from the state push that comes back.
  const bool mock = this->vm_.mock();
  // Silently no-op while HA is unreachable: the confirmed state (which would
  // refresh the panel) can't come back, so don't show optimistic changes.
  if (!mock && !this->is_connected()) {
    ESP_LOGW(TAG, "%s dropped: HA unreachable", intent_name(intent));
    return;
  }
  switch (intent.type) {
    case ClimateViewModel::Intent::Type::SET_TEMPERATURE:
      // The real path also no-ops without a valid current value.
      if (mock)
        this->vm_.set_temperature(intent.value);
      else if (this->vm_.temperature_valid())
        this->call_set_temperature_({{"temperature", intent.value}});
      else
        ESP_LOGW(TAG, "set_temperature dropped: %s never pushed one", this->entity_id_.c_str());
      break;
    case ClimateViewModel::Intent::Type::SET_TARGET_LOW:
      if (mock)
        this->vm_.set_target_low(intent.value);
      else if (this->vm_.target_low_valid())
        // The action's range bounds are used together (the docs: each is
        // required alongside the other when the device targets a range), so
        // send the untouched bound with the new one - like the HA UI's
        // dual-setpoint dial - instead of risking an integration that
        // rewrites the range wholesale dropping the other bound.
        this->call_set_temperature_(
            {{"target_temp_low", intent.value},
             {"target_temp_high", this->vm_.target_high_valid() ? this->vm_.target_high() : NAN}});
      else
        ESP_LOGW(TAG, "set_target_low dropped: %s never pushed one", this->entity_id_.c_str());
      break;
    case ClimateViewModel::Intent::Type::SET_TARGET_HIGH:
      if (mock)
        this->vm_.set_target_high(intent.value);
      else if (this->vm_.target_high_valid())
        this->call_set_temperature_(
            {{"target_temp_high", intent.value},
             {"target_temp_low", this->vm_.target_low_valid() ? this->vm_.target_low() : NAN}});
      else
        ESP_LOGW(TAG, "set_target_high dropped: %s never pushed one", this->entity_id_.c_str());
      break;
    case ClimateViewModel::Intent::Type::SET_HVAC_MODE:
      if (mock)
        this->vm_.set_mode(intent.mode);
      else if (!intent.mode.empty())
        this->call_set_mode_("climate.set_hvac_mode", "hvac_mode", intent.mode);
      else
        ESP_LOGW(TAG, "set_hvac_mode dropped: empty mode");
      break;
    case ClimateViewModel::Intent::Type::SET_FAN_MODE:
      if (mock)
        this->vm_.set_fan_mode(intent.mode);
      else if (!intent.mode.empty())
        this->call_set_mode_("climate.set_fan_mode", "fan_mode", intent.mode);
      else
        ESP_LOGW(TAG, "set_fan_mode dropped: empty mode");
      break;
    case ClimateViewModel::Intent::Type::NONE:
      break;  // unreachable: the empty() guard above filtered it
  }
  if (mock)
    this->maybe_render_();
}

void ClimateDisplay::call_set_mode_(const char *service, const char *attribute, const std::string &mode) {
  ESP_LOGD(TAG, "call %s: %s=%s", service, attribute, mode.c_str());
  const auto data = std::map<std::string, std::string>{{"entity_id", this->entity_id_}, {attribute, mode}};
  this->call_homeassistant_service(service, data);
}

void ClimateDisplay::call_set_temperature_(std::initializer_list<std::pair<const char *, float>> values) {
  // The parameter names are the action's own: `temperature` for a single
  // setpoint, `target_temp_low` / `target_temp_high` for the heat_cool
  // range (NOT the attribute names the state subscriptions read - and the
  // service schema rejects unknown keys outright, dropping the call).
  // A NAN value means the bound was never pushed: it is skipped.
  std::map<std::string, std::string> data{{"entity_id", this->entity_id_}};
  for (const auto &[key, value] : values) {
    if (!std::isfinite(value))
      continue;
    char buf[16];
    snprintf(buf, sizeof(buf), "%.1f", value);
    data[key] = buf;
    ESP_LOGD(TAG, "call climate.set_temperature: %s=%s", key, buf);
  }
  this->call_homeassistant_service("climate.set_temperature", data);
}

// --- "HA offline" indicator ----------------------------------------------------------------------

void ClimateDisplay::poll_connection_() {
  const bool connected = this->is_connected();
  if (connected != this->vm_.connected())
    ESP_LOGI(TAG, "HA connection %s", connected ? "established" : "lost");
  this->vm_.set_connected(connected);
  if (this->vm_.mock())
    return;  // mock mode: the offline indicator stays hidden
  this->dial_.set_offline(!connected);
}

// --- level sources (the device's own number entities) ----------------------------------------

#ifdef USE_NUMBER
void ClimateDisplay::set_active_brightness_number(number::Number *number) {
  number->add_on_state_callback([this](float value) { this->apply_active_brightness_number_(value); });
  // The number publishes its initial/restored value in its own setup(); bind
  // order aside, seed from whatever it already holds.
  if (number->has_state())
    this->apply_active_brightness_number_(number->state);
}

void ClimateDisplay::set_standby_brightness_number(number::Number *number) {
  number->add_on_state_callback([this](float value) { this->apply_standby_brightness_number_(value); });
  if (number->has_state())
    this->apply_standby_brightness_number_(number->state);
}

void ClimateDisplay::apply_active_brightness_number_(float value) {
  const int level = level_from_number_(value);
  if (level < 0)
    return;
  this->vm_.set_active_brightness(level);
  this->sync_standby_();  // apply at once, dimmed or not
}

void ClimateDisplay::apply_standby_brightness_number_(float value) {
  const int level = level_from_number_(value);
  if (level < 0)
    return;
  this->vm_.set_standby_brightness(level);
  this->sync_standby_();  // a new standby level re-applies while dimmed
}

#if defined(USE_LIGHT) && defined(USE_NUMBER)
void ClimateDisplay::set_ambient_brightness_number(number::Number *number) {
  number->add_on_state_callback([this](float value) { this->apply_ambient_brightness_number_(value); });
  if (number->has_state())
    this->apply_ambient_brightness_number_(number->state);
}

void ClimateDisplay::apply_ambient_brightness_number_(float value) {
  const int level = level_from_number_(value);
  if (level < 0)
    return;
  this->ambient_brightness_ = level;
  this->sync_ambient_();  // re-commands the ring, mid-action included
}
#endif
#endif  // USE_NUMBER

// --- standby (display dimming) ---------------------------------------------------------------

void ClimateDisplay::sync_standby_() {
#ifdef USE_LIGHT
  // Never command a light before the component setup pass is over: a bound
  // number entity publishes its initial/restored value from its own
  // setup(), and a light whose setup() has not run yet crashes when a
  // LightCall starts its effect (the effect resolves the light's output,
  // which is still null). The level is already stored; the first
  // housekeeping poll after setup applies it.
  if (!App.is_setup_complete())
    return;
  if (this->backlight_ == nullptr)
    return;
  const bool standby = this->vm_.standby();
  if (standby && !this->standby_dimmed_) {
    // An already-dark display has nothing to dim. Save the live level on
    // the dim, so a wake restores it when no active level is configured.
    if (!this->backlight_->current_values.is_on())
      return;
    this->pre_standby_level_ =
        static_cast<int>(std::lround(this->backlight_->current_values.get_brightness() * 255.0f));
    this->standby_dimmed_ = true;
    ESP_LOGI(TAG, "standby: backlight dimmed to %d", this->vm_.standby_brightness());
  } else if (!standby && this->standby_dimmed_) {
    this->standby_dimmed_ = false;
    const int active = this->vm_.active_brightness();
    const int restore = active >= 0 ? active : this->pre_standby_level_;
    this->apply_backlight_(restore);
    ESP_LOGI(TAG, "standby off: backlight restored to %d", restore);
  }
  // Drive the configured level: the standby level while dimmed, else the
  // active level when configured - which also makes an entity push move
  // the backlight in real time (apply_backlight_ is equality-gated, so the
  // housekeeping poll does not spam the light).
  if (this->standby_dimmed_)
    this->apply_backlight_(this->vm_.standby_brightness());
  else if (this->vm_.active_brightness() >= 0)
    this->apply_backlight_(this->vm_.active_brightness());
#endif
}

void ClimateDisplay::apply_backlight_(int level) {
#ifdef USE_LIGHT
  if (this->backlight_ == nullptr || level < 0)
    return;
  if (!this->backlight_->current_values.is_on()) {
    // An off light is respected (switched from HA or an automation); drop
    // the cache so a re-lit light gets the configured level re-applied.
    this->applied_level_ = -1;
    return;
  }
  if (level == this->applied_level_)
    return;
  this->backlight_->turn_on().set_brightness(static_cast<float>(level) / 255.0f).perform();
  this->applied_level_ = level;
#endif
}

void ClimateDisplay::sync_ambient_() {
#ifdef USE_LIGHT
  if (this->ambient_light_ == nullptr)
    return;
  // Same setup-phase deferral as sync_standby_: a number-driven level change
  // must not command a light whose setup() has not run yet (starting an
  // effect on an uninitialized LightState dereferences its null output and
  // crashes). The level is already stored; the first housekeeping poll
  // after setup applies it.
  if (!App.is_setup_complete())
    return;
  // Same action->glow mapping the dial paints, minus the drying tint the
  // LEDs do not carry: heating shows the configured heat color, cooling the
  // configured cool color, everything else (idle/off/fan/dry/unknown, and
  // the pre-first-push state) leaves the ring off.
  const std::string &action = this->vm_.hvac_action();
  const int want = action == "heating" ? AMBIENT_HEAT : action == "cooling" ? AMBIENT_COOL : AMBIENT_OFF;
  const int level = this->ambient_brightness_;
  if (want == this->applied_ambient_ && level == this->applied_ambient_brightness_)
    return;
  // A level change alone never re-commands an off ring: the new level rides
  // on the next cue instead.
  if (want == AMBIENT_OFF && this->applied_ambient_ == AMBIENT_OFF) {
    this->applied_ambient_brightness_ = level;
    return;
  }
  this->applied_ambient_ = want;
  this->applied_ambient_brightness_ = level;
  if (want == AMBIENT_OFF) {
    ESP_LOGI(TAG, "ambient: action '%s' - ring off", action.c_str());
    this->ambient_light_->turn_off().perform();
    return;
  }
  const uint32_t rgb = want == AMBIENT_HEAT ? this->ambient_heat_ : this->ambient_cool_;
  if (level >= 0) {
    ESP_LOGI(TAG, "ambient: %s - 0x%06X at %d/255 over the '%s' effect", action.c_str(), rgb, level,
             this->ambient_effect_.c_str());
  } else {
    ESP_LOGI(TAG, "ambient: %s - 0x%06X over the '%s' effect", action.c_str(), rgb, this->ambient_effect_.c_str());
  }
  // The light's RGB channels are 0.0-1.0, so split the configured 0xRRGGBB.
  // The level (0-255, the Home Assistant scale) becomes the light's
  // 0.0-1.0 brightness, which the addressable layer applies to every
  // effect's output (the pulse envelope rides on top of it); unset (-1)
  // leaves whatever level the light has - from HA or its own defaults.
  auto call = this->ambient_light_->turn_on().set_rgb(((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f,
                                                      (rgb & 0xFF) / 255.0f);
  if (level >= 0)
    call.set_brightness(static_cast<float>(level) / 255.0f);
  call.set_effect(this->ambient_effect_).perform();
#endif
}

// --- mock mode (local HA simulation) -------------------------------------------------------------------

void ClimateDisplay::set_mock() {
  this->vm_.start_mock();
  this->dial_.set_offline(false);
  // Never deleted: like the housekeeping timer (and the one-shot capture
  // timer), it holds `this`/the view as user_data and runs until reboot.
  this->mock_timer_ = lv_timer_create(&ClimateDisplay::on_mock_timer_, MOCK_PERIOD_MS, this);
  this->maybe_render_();
}

void ClimateDisplay::on_mock_timer_(lv_timer_t *timer) {
  auto *self = static_cast<ClimateDisplay *>(lv_timer_get_user_data(timer));
  self->vm_.mock_tick();
  self->maybe_render_();
}

}  // namespace esphome::climate_display
