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
constexpr int32_t DIAL_SIZE = 420;
constexpr int32_t RING_WIDTH = 22;
/// The arc is drawn inwards from the object's outer size (the ring spans
/// half_size - width .. half_size), so the ring path — and the setpoint
/// handles — sit at half_size - width/2.
constexpr int32_t RING_RADIUS = (DIAL_SIZE - RING_WIDTH) / 2;
constexpr int32_t HANDLE_SIZE = 34;
constexpr int32_t HANDLE_RING_WIDTH = 5;
constexpr float DIAL_START_ANGLE = 135.0f;
constexpr float DIAL_SWEEP = 270.0f;
constexpr float PI = 3.14159265f;

// Colors from the reference screenshot (fixed, not theme-derived): a dark
// track, a red heat-zone arc (dial start .. low setpoint) and a blue cool-zone
// arc (high setpoint .. dial end).
const lv_color_t TRACK_COLOR = lv_color_make(0x0F, 0x0F, 0x0F);
const lv_color_t HEAT_COLOR = lv_color_make(0x88, 0x3F, 0x35);
const lv_color_t COOL_COLOR = lv_color_make(0x09, 0x56, 0x77);
/// Setpoint handle rings: bright tints of the zone colors (per the reference).
const lv_color_t RING_HEAT_COLOR = lv_color_make(0xFF, 0x6C, 0x59);
const lv_color_t RING_COOL_COLOR = lv_color_make(0x00, 0x9B, 0xDD);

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

  // --- dial: dark track + heat-zone arc + cool-zone arc ------------------------
  // The track spans the full dial; the colored zone arcs are drawn on top of
  // it (render() sets their spans). The comfort band between the setpoints
  // shows the dark track.
  this->track_ = lv_arc_create(parent);
  lv_obj_set_size(this->track_, DIAL_SIZE, DIAL_SIZE);
  lv_obj_center(this->track_);
  lv_obj_clear_flag(this->track_, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(this->track_, LV_OBJ_FLAG_SCROLLABLE);
  lv_arc_set_bg_angles(this->track_, DIAL_START_ANGLE, DIAL_START_ANGLE + DIAL_SWEEP);
  // Keep the value-arc span empty: with a non-empty span, LVGL's draw-dsc
  // init quirk would still draw a 1 px line for the transparent indicator.
  lv_arc_set_angles(this->track_, DIAL_START_ANGLE, DIAL_START_ANGLE);
  lv_obj_set_style_arc_width(this->track_, RING_WIDTH, LV_PART_MAIN);
  lv_obj_set_style_arc_color(this->track_, TRACK_COLOR, LV_PART_MAIN);
  lv_obj_set_style_arc_rounded(this->track_, true, LV_PART_MAIN);
  // No value arc on the track, no background rect; the arc's own knob is
  // hidden (the setpoint handles are drawn separately).
  lv_obj_set_style_arc_opa(this->track_, LV_OPA_TRANSP, LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(this->track_, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(this->track_, LV_OPA_TRANSP, LV_PART_KNOB);

  this->heat_arc_ = this->create_zone_arc_(HEAT_COLOR);
  this->cool_arc_ = this->create_zone_arc_(COOL_COLOR);

  // --- setpoint handles (children of the widget, after the zone arcs so they
  // draw on top of the arcs; positioned on the ring) ------------------------------
  // White fill with a colored ring: heat-side handles red, the cool-side
  // handle blue. The target handle's ring follows the mode (render()).
  this->handle_target_ = this->create_handle_(RING_HEAT_COLOR);
  this->handle_low_ = this->create_handle_(RING_HEAT_COLOR);
  this->handle_high_ = this->create_handle_(RING_COOL_COLOR);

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
  // The colored zone arcs follow the mode: in heat only the heat zone
  // (dial start .. setpoint), in cool only the cool zone (setpoint .. dial
  // end), in heat_cool both (the dark track between the setpoints is the
  // comfort band). Other modes show the plain dark track.
  float heat_end = DIAL_START_ANGLE;
  float cool_start = DIAL_START_ANGLE + DIAL_SWEEP;
  if (heat_cool) {
    const bool low_valid = vm.target_low_valid();
    const bool high_valid = vm.target_high_valid();
    const float low = vm.displayed_setpoint(Control::LOW);
    const float high = vm.displayed_setpoint(Control::HIGH);
    if (low_valid)
      heat_end = this->angle_for_(low);
    if (high_valid)
      cool_start = this->angle_for_(high);
    this->place_handle_(this->handle_low_, low_valid, low);
    this->place_handle_(this->handle_high_, high_valid, high);
    lv_obj_add_flag(this->handle_target_, LV_OBJ_FLAG_HIDDEN);
  } else {
    const bool valid = vm.temperature_valid();
    const float target = vm.displayed_setpoint(Control::TARGET);
    this->place_handle_(this->handle_target_, valid, target);
    lv_obj_add_flag(this->handle_low_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(this->handle_high_, LV_OBJ_FLAG_HIDDEN);
    // The target handle's ring follows the zone the target belongs to.
    const lv_color_t ring = vm.mode() == "heat" ? RING_HEAT_COLOR
                             : vm.mode() == "cool" ? RING_COOL_COLOR
                             : lv_color_white();
    lv_obj_set_style_border_color(this->handle_target_, ring, 0);
    if (valid) {
      if (vm.mode() == "heat")
        heat_end = this->angle_for_(target);
      else if (vm.mode() == "cool")
        cool_start = this->angle_for_(target);
      // other modes (off, auto, ...): plain track, no zone arc
    }
  }
  lv_arc_set_angles(this->heat_arc_, static_cast<int32_t>(DIAL_START_ANGLE), static_cast<int32_t>(heat_end));
  lv_arc_set_angles(this->cool_arc_, static_cast<int32_t>(cool_start),
                    static_cast<int32_t>(DIAL_START_ANGLE + DIAL_SWEEP));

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

lv_obj_t *DialView::create_zone_arc_(const lv_color_t &color) {
  lv_obj_t *arc = lv_arc_create(this->parent_);
  lv_obj_set_size(arc, DIAL_SIZE, DIAL_SIZE);
  lv_obj_center(arc);
  lv_obj_clear_flag(arc, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(arc, LV_OBJ_FLAG_SCROLLABLE);
  // No track, no knob of its own; render() sets the visible span. The bg
  // span is kept empty: with a non-empty span, LVGL's draw-dsc init quirk
  // would still draw a black ring from the (transparent) MAIN part.
  lv_arc_set_angles(arc, DIAL_START_ANGLE, DIAL_START_ANGLE);
  lv_arc_set_bg_angles(arc, DIAL_START_ANGLE, DIAL_START_ANGLE);
  // The visible span is the INDICATOR part, and in this LVGL build the arc
  // styles are not inherited from MAIN — set them explicitly there.
  lv_obj_set_style_arc_width(arc, RING_WIDTH, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(arc, color, LV_PART_INDICATOR);
  lv_obj_set_style_arc_opa(arc, LV_OPA_COVER, LV_PART_INDICATOR);
  lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
  return arc;
}

lv_obj_t *DialView::create_handle_(const lv_color_t &ring) {
  lv_obj_t *handle = lv_obj_create(this->parent_);
  lv_obj_remove_style_all(handle);
  lv_obj_set_size(handle, HANDLE_SIZE, HANDLE_SIZE);
  lv_obj_set_style_radius(handle, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(handle, lv_color_white(), 0);
  lv_obj_set_style_bg_opa(handle, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(handle, HANDLE_RING_WIDTH, 0);
  lv_obj_set_style_border_color(handle, ring, 0);
  lv_obj_set_style_outline_color(handle, ring, 0);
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
  // Aligned to the widget center (the dial is centered in the widget);
  // LV_ALIGN_CENTER offsets the object's center, so no half-size correction.
  const int32_t x = static_cast<int32_t>(lroundf(RING_RADIUS * cosf(rad)));
  const int32_t y = static_cast<int32_t>(lroundf(RING_RADIUS * sinf(rad)));
  lv_obj_align(handle, LV_ALIGN_CENTER, x, y);
}

void DialView::format_(float value, char *buf, size_t size) {
  snprintf(buf, size, "%.1f", value);
}

}  // namespace esphome::climate_display
