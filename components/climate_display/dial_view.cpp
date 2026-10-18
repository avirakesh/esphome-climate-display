#include "dial_view.h"

#include <cmath>
#include <cstdio>

namespace esphome::climate_display {

namespace {

/// Size of the scratch buffers used to format label text.
constexpr size_t TEXT_BUFFER_SIZE = 24;

// Dial geometry. The dial is a 270-degree arc with the gap at the bottom:
// 135 deg is bottom-left, 270 deg is the top, 405 deg (=45) bottom-right.
// LVGL angles are 0 deg at 3 o'clock, increasing clockwise.
constexpr int32_t DIAL_SIZE = 400;
constexpr int32_t RING_WIDTH = 16;
/// The arc path (and the setpoint handles) sit at the half size of the arc
/// object; the arc width is drawn centered on that path.
constexpr int32_t RING_RADIUS = DIAL_SIZE / 2;
constexpr int32_t HANDLE_SIZE = 32;
constexpr float DIAL_START_ANGLE = 135.0f;
constexpr float DIAL_SWEEP = 270.0f;
constexpr float PI = 3.14159265f;

// Label/chip positions, relative to the widget center (LV_ALIGN_CENTER).
constexpr int32_t CURRENT_TEMP_Y_OFFSET = -36;
constexpr int32_t TARGET_Y_OFFSET = 38;
constexpr int32_t CHIP_HEIGHT = 36;
constexpr int32_t CHIP_Y_OFFSET = RING_RADIUS - 34;  // in the dial's bottom gap
constexpr int32_t ACTION_Y_OFFSET = CHIP_Y_OFFSET + CHIP_HEIGHT / 2 + 22;

}  // namespace

void DialView::attach(lv_obj_t *parent) {
  this->parent_ = parent;
  lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);

  const lv_color_t primary = lv_theme_get_color_primary(parent);

  // --- dial: track (background arc) + value arc (indicator) ------------------
  this->arc_ = lv_arc_create(parent);
  lv_obj_set_size(this->arc_, DIAL_SIZE, DIAL_SIZE);
  lv_obj_center(this->arc_);
  lv_obj_clear_flag(this->arc_, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(this->arc_, LV_OBJ_FLAG_SCROLLABLE);
  lv_arc_set_angles(this->arc_, DIAL_START_ANGLE, DIAL_START_ANGLE);
  lv_arc_set_bg_angles(this->arc_, DIAL_START_ANGLE, DIAL_START_ANGLE + DIAL_SWEEP);
  // The arc's own knob is hidden; the setpoint handles are drawn separately.
  lv_obj_set_style_bg_opa(this->arc_, LV_OPA_TRANSP, LV_PART_KNOB);
  lv_obj_set_style_arc_width(this->arc_, RING_WIDTH, LV_PART_MAIN);
  lv_obj_set_style_bg_color(this->arc_, primary, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(this->arc_, 30, LV_PART_MAIN);
  lv_obj_set_style_arc_color(this->arc_, primary, LV_PART_INDICATOR);

  // --- setpoint handles (children of the dial, positioned on the ring) --------
  this->handle_target_ = this->create_handle_(primary);
  this->handle_low_ = this->create_handle_(primary);
  this->handle_high_ = this->create_handle_(primary);

  // --- center text --------------------------------------------------------------
  this->current_temp_label_ = lv_label_create(parent);
  lv_label_set_text(this->current_temp_label_, "--");
  lv_obj_align(this->current_temp_label_, LV_ALIGN_CENTER, 0, CURRENT_TEMP_Y_OFFSET);

  this->target_label_ = lv_label_create(parent);
  lv_label_set_text(this->target_label_, "target --");
  lv_obj_align(this->target_label_, LV_ALIGN_CENTER, 0, TARGET_Y_OFFSET);

  // --- mode + fan chips: M3 tonal pills in the dial's bottom gap -----------------
  // A flex row keeps the chips centered as a pair (and the mode chip centered
  // alone while the fan chip is hidden).
  this->chip_row_ = lv_obj_create(parent);
  lv_obj_set_size(this->chip_row_, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_clear_flag(this->chip_row_, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(this->chip_row_, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_flex_flow(this->chip_row_, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(this->chip_row_, 8, 0);
  lv_obj_set_flex_align(this->chip_row_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_align(this->chip_row_, LV_ALIGN_CENTER, 0, CHIP_Y_OFFSET);

  this->mode_chip_ = this->create_chip_(this->chip_row_, primary, &this->mode_chip_label_, parent);
  this->fan_chip_ = this->create_chip_(this->chip_row_, primary, &this->fan_chip_label_, parent);
  // Hidden until the entity exposes fan modes (render() toggles this).
  lv_obj_add_flag(this->fan_chip_, LV_OBJ_FLAG_HIDDEN);

  // --- action + offline pill -------------------------------------------------------
  this->action_label_ = lv_label_create(parent);
  lv_label_set_text(this->action_label_, "--");
  lv_obj_align(this->action_label_, LV_ALIGN_CENTER, 0, ACTION_Y_OFFSET);

  this->offline_pill_ = lv_obj_create(parent);
  lv_obj_set_size(this->offline_pill_, LV_SIZE_CONTENT, 28);
  lv_obj_align(this->offline_pill_, LV_ALIGN_TOP_MID, 0, 8);
  lv_obj_set_style_radius(this->offline_pill_, 14, 0);
  lv_obj_set_style_bg_color(this->offline_pill_, lv_palette_main(LV_PALETTE_RED), 0);
  lv_obj_set_style_pad_all(this->offline_pill_, 6, 0);
  lv_obj_clear_flag(this->offline_pill_, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(this->offline_pill_, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_t *offline_text = lv_label_create(this->offline_pill_);
  lv_obj_center(offline_text);
  lv_label_set_text(offline_text, "HA offline");
  lv_obj_set_style_text_color(offline_text, lv_color_white(), 0);
  lv_obj_add_flag(this->offline_pill_, LV_OBJ_FLAG_HIDDEN);
}

void DialView::apply_font(const font::Font *font) {
  if (font == nullptr || this->current_temp_label_ == nullptr)
    return;
  // get_lv_font() exists under USE_LVGL_FONT, which the widget registers
  // through its LVGL "font" use. (The font::Font* convenience overload in
  // lvgl_esphome.h lives in namespace esphome::lvgl and is not visible
  // here.)
  lv_obj_set_style_text_font(this->current_temp_label_, font->get_lv_font(), 0);
}

void DialView::set_offline(bool offline) {
  if (this->offline_pill_ == nullptr)
    return;
  if (offline)
    lv_obj_clear_flag(this->offline_pill_, LV_OBJ_FLAG_HIDDEN);
  else
    lv_obj_add_flag(this->offline_pill_, LV_OBJ_FLAG_HIDDEN);
}

// --- rendering --------------------------------------------------------------------

void DialView::render(const ClimateViewModel &vm) {
  this->vm_ = &vm;
  const bool heat_cool = vm.heat_cool();
  float start = DIAL_START_ANGLE;
  float end = DIAL_START_ANGLE;
  if (heat_cool) {
    const bool low_valid = vm.target_low_valid();
    const bool high_valid = vm.target_high_valid();
    const float low = vm.displayed_setpoint(Control::LOW);
    const float high = vm.displayed_setpoint(Control::HIGH);
    if (low_valid && high_valid) {
      start = this->angle_for_(low);
      end = this->angle_for_(high);
    } else if (high_valid) {
      end = this->angle_for_(high);
    } else if (low_valid) {
      start = this->angle_for_(low);
      end = DIAL_START_ANGLE + DIAL_SWEEP;
    }
    this->place_handle_(this->handle_low_, low_valid, low);
    this->place_handle_(this->handle_high_, high_valid, high);
    lv_obj_add_flag(this->handle_target_, LV_OBJ_FLAG_HIDDEN);
  } else {
    if (vm.temperature_valid())
      end = this->angle_for_(vm.displayed_setpoint(Control::TARGET));
    this->place_handle_(this->handle_target_, vm.temperature_valid(),
                        vm.displayed_setpoint(Control::TARGET));
    lv_obj_add_flag(this->handle_low_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(this->handle_high_, LV_OBJ_FLAG_HIDDEN);
  }
  lv_arc_set_angles(this->arc_, static_cast<int32_t>(start), static_cast<int32_t>(end));

  char buf[TEXT_BUFFER_SIZE];
  if (heat_cool) {
    if (vm.target_low_valid() && vm.target_high_valid()) {
      snprintf(buf, sizeof(buf), "%.1f - %.1f", vm.displayed_setpoint(Control::LOW),
               vm.displayed_setpoint(Control::HIGH));
    } else if (vm.target_high_valid()) {
      snprintf(buf, sizeof(buf), "- %.1f", vm.displayed_setpoint(Control::HIGH));
    } else if (vm.target_low_valid()) {
      snprintf(buf, sizeof(buf), "%.1f -", vm.displayed_setpoint(Control::LOW));
    } else {
      snprintf(buf, sizeof(buf), "target --");
    }
  } else if (vm.temperature_valid()) {
    snprintf(buf, sizeof(buf), "target %.1f", vm.displayed_setpoint(Control::TARGET));
  } else {
    snprintf(buf, sizeof(buf), "target --");
  }
  lv_label_set_text(this->target_label_, buf);
  lv_label_set_text(this->mode_chip_label_, vm.displayed_mode().c_str());
  if (vm.fan_mode_enabled()) {
    lv_label_set_text(this->fan_chip_label_, vm.displayed_fan_mode().c_str());
    lv_obj_clear_flag(this->fan_chip_, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(this->fan_chip_, LV_OBJ_FLAG_HIDDEN);
  }

  if (vm.current_valid()) {
    this->format_(vm.current_temperature(), buf, sizeof(buf));
    lv_label_set_text(this->current_temp_label_, buf);
  }
  lv_label_set_text(this->action_label_, vm.hvac_action().empty() ? "--" : vm.hvac_action().c_str());

  this->render_focus_(vm);
}

void DialView::render_focus_(const ClimateViewModel &vm) const {
  lv_obj_t *objects[] = {
      this->mode_chip_, this->fan_chip_, this->handle_target_, this->handle_low_, this->handle_high_};
  for (lv_obj_t *obj : objects)
    lv_obj_set_style_outline_width(obj, 0, 0);
  lv_obj_t *focus_obj = nullptr;
  if (vm.control_active(vm.focus())) {
    switch (vm.focus()) {
      case Control::MODE:
        focus_obj = this->mode_chip_;
        break;
      case Control::FAN:
        focus_obj = this->fan_chip_;
        break;
      case Control::TARGET:
        focus_obj = this->handle_target_;
        break;
      case Control::LOW:
        focus_obj = this->handle_low_;
        break;
      case Control::HIGH:
        focus_obj = this->handle_high_;
        break;
    }
  }
  if (focus_obj == nullptr)
    return;
  if (vm.ui_state() == UiState::SELECTED) {
    lv_obj_set_style_outline_width(focus_obj, 3, 0);
    lv_obj_set_style_outline_opa(focus_obj, LV_OPA_COVER, 0);
    lv_obj_set_style_outline_pad(focus_obj, 3, 0);
  } else if (vm.ui_state() == UiState::HIGHLIGHT) {
    lv_obj_set_style_outline_width(focus_obj, 2, 0);
    lv_obj_set_style_outline_opa(focus_obj, 160, 0);
    lv_obj_set_style_outline_pad(focus_obj, 2, 0);
  }
}

// --- geometry ------------------------------------------------------------------------

lv_obj_t *DialView::create_chip_(lv_obj_t *parent, const lv_color_t &primary, lv_obj_t **label,
                                 lv_obj_t *color_parent) {
  lv_obj_t *chip = lv_button_create(parent);
  lv_obj_set_size(chip, LV_SIZE_CONTENT, CHIP_HEIGHT);
  lv_obj_set_style_radius(chip, CHIP_HEIGHT / 2, 0);
  lv_obj_set_style_bg_color(chip, primary, 0);
  lv_obj_set_style_bg_opa(chip, 25, 0);
  lv_obj_set_style_pad_hor(chip, 14, 0);
  *label = lv_label_create(chip);
  lv_obj_center(*label);
  lv_label_set_text(*label, "--");
  lv_obj_set_style_text_color(*label, lv_obj_get_style_text_color(color_parent, LV_PART_MAIN), 0);
  return chip;
}

lv_obj_t *DialView::create_handle_(const lv_color_t &primary) {
  lv_obj_t *handle = lv_obj_create(this->arc_);
  lv_obj_remove_style_all(handle);
  lv_obj_set_size(handle, HANDLE_SIZE, HANDLE_SIZE);
  lv_obj_set_style_radius(handle, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(handle, primary, 0);
  lv_obj_set_style_bg_opa(handle, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(handle, 3, 0);
  lv_obj_set_style_border_color(handle, lv_color_white(), 0);
  lv_obj_set_style_outline_color(handle, primary, 0);
  lv_obj_clear_flag(handle, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(handle, LV_OBJ_FLAG_HIDDEN);
  return handle;
}

float DialView::angle_for_(float temp) const {
  if (this->vm_ == nullptr || this->vm_->max_temperature() <= this->vm_->min_temperature())
    return DIAL_START_ANGLE;
  float t = (temp - this->vm_->min_temperature()) / (this->vm_->max_temperature() - this->vm_->min_temperature());
  if (t < 0.0f)
    t = 0.0f;
  else if (t > 1.0f)
    t = 1.0f;
  return DIAL_START_ANGLE + t * DIAL_SWEEP;
}

void DialView::place_handle_(lv_obj_t *handle, bool visible, float temp) const {
  if (!visible) {
    lv_obj_add_flag(handle, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  lv_obj_clear_flag(handle, LV_OBJ_FLAG_HIDDEN);
  const float rad = this->angle_for_(temp) * PI / 180.0f;
  const int32_t x = DIAL_SIZE / 2 + static_cast<int32_t>(lroundf(RING_RADIUS * cosf(rad))) - HANDLE_SIZE / 2;
  const int32_t y = DIAL_SIZE / 2 + static_cast<int32_t>(lroundf(RING_RADIUS * sinf(rad))) - HANDLE_SIZE / 2;
  lv_obj_set_pos(handle, x, y);
}

void DialView::format_(float value, char *buf, size_t size) {
  snprintf(buf, size, "%.1f", value);
}

}  // namespace esphome::climate_display
