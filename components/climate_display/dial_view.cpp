#include "dial_view.h"

#include <cmath>
#include <cstdio>
#include <cstring>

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
// background and a darker track, a red heat-zone arc (dial start .. low
// setpoint), a blue cool-zone arc (high setpoint .. dial end), light text.
const lv_color_t BG_COLOR = lv_color_make(0x16, 0x16, 0x16);
const lv_color_t TRACK_COLOR = lv_color_make(0x0F, 0x0F, 0x0F);
const lv_color_t HEAT_COLOR = lv_color_make(0x88, 0x3F, 0x35);
const lv_color_t COOL_COLOR = lv_color_make(0x09, 0x56, 0x77);
/// Setpoint handle rings: bright tints of the zone colors (per the reference).
const lv_color_t RING_HEAT_COLOR = lv_color_make(0xFF, 0x6C, 0x59);
const lv_color_t RING_COOL_COLOR = lv_color_make(0x00, 0x9B, 0xDD);
const lv_color_t TEXT_COLOR = lv_color_make(0xE2, 0xE2, 0xE2);
/// The dimmer text of the target row (range label + knob icon).
const lv_color_t TEXT_DIM_COLOR = lv_color_make(0xC8, 0xC8, 0xC8);

// Center-stack positions, relative to the widget center (LV_ALIGN_CENTER):
// the HVAC action above the current temperature, the target row below it
// (the temperature group is centered on the dial).
constexpr int32_t ACTION_Y_OFFSET = -87;
constexpr int32_t TARGET_Y_OFFSET = 89;
constexpr int32_t CHIP_HEIGHT = 36;
constexpr int32_t CHIP_Y_OFFSET = RING_RADIUS - 34;  // in the dial's bottom gap

// Target-row knob icon: a thin outer ring with a thick dial arc inside (the
// gap at the top), per the reference screenshot.
constexpr int32_t ICON_SIZE = 20;
constexpr int32_t ICON_RING_WIDTH = 3;
constexpr int32_t ICON_DIAL_SIZE = 14;  // inset so the thick arc meets the ring
constexpr int32_t ICON_DIAL_WIDTH = 6;
constexpr int32_t TARGET_ROW_PAD = 10;

}  // namespace

void DialView::attach(lv_obj_t *parent) {
  this->parent_ = parent;
  lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);

  // Fixed dark background (the reference look; the widget fills its page).
  lv_obj_set_style_bg_color(parent, BG_COLOR, 0);
  lv_obj_set_style_bg_opa(parent, LV_OPA_COVER, 0);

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

  // --- center stack ---------------------------------------------------------------
  // The HVAC action, above the current temperature:
  this->action_label_ = lv_label_create(parent);
  lv_label_set_text(this->action_label_, "--");
  lv_obj_set_style_text_color(this->action_label_, TEXT_COLOR, 0);
  lv_obj_align(this->action_label_, LV_ALIGN_CENTER, 0, ACTION_Y_OFFSET);

  // The current temperature: large digits, with the °C unit (ink top at the
  // digits' ink top) and the smaller decimal digit (ink bottom at the digits'
  // ink bottom) stacked in a right-hand column. layout_temp_() centers the
  // group (its widths follow the text).
  this->temp_int_label_ = lv_label_create(parent);
  lv_label_set_text(this->temp_int_label_, "--");
  lv_obj_set_style_text_color(this->temp_int_label_, TEXT_COLOR, 0);

  this->temp_dec_label_ = lv_label_create(parent);
  lv_label_set_text(this->temp_dec_label_, "");
  lv_obj_set_style_text_color(this->temp_dec_label_, TEXT_COLOR, 0);
  lv_obj_add_flag(this->temp_dec_label_, LV_OBJ_FLAG_HIDDEN);

  this->temp_unit_label_ = lv_label_create(parent);
  lv_label_set_text(this->temp_unit_label_, "°C");
  lv_obj_set_style_text_color(this->temp_unit_label_, TEXT_COLOR, 0);

  // The target row: a knob icon + the "low · high" range label; a flex row
  // keeps the pair centered as a unit.
  this->target_row_ = lv_obj_create(parent);
  // No box: the default object style has a (white) background.
  lv_obj_remove_style_all(this->target_row_);
  lv_obj_set_size(this->target_row_, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_clear_flag(this->target_row_, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(this->target_row_, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_flex_flow(this->target_row_, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(this->target_row_, TARGET_ROW_PAD, 0);
  lv_obj_set_flex_align(this->target_row_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_align(this->target_row_, LV_ALIGN_CENTER, 0, TARGET_Y_OFFSET);

  this->create_icon_(this->target_row_);

  this->target_label_ = lv_label_create(this->target_row_);
  lv_label_set_text(this->target_label_, "--");
  lv_obj_set_style_text_color(this->target_label_, TEXT_DIM_COLOR, 0);

  // --- mode + fan chips: M3 tonal pills in the dial's bottom gap -----------------
  // A flex row keeps the chips centered as a pair (and the mode chip centered
  // alone while the fan chip is hidden).
  this->chip_row_ = lv_obj_create(parent);
  // No box: the default object style has a (white) background.
  lv_obj_remove_style_all(this->chip_row_);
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

  // --- offline pill ----------------------------------------------------------------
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

  // Initial placement of the temperature group ("--" state).
  this->layout_temp_();
}

// --- center-stack fonts -------------------------------------------------------------

void DialView::apply_font(const font::Font *font) {
  this->font_large_ = font;
  // get_lv_font() exists under USE_LVGL_FONT, which the widget registers
  // through its LVGL "font" use. (The font::Font* convenience overload in
  // lvgl_esphome.h lives in namespace esphome::lvgl and is not visible
  // here.)
  if (font != nullptr && this->temp_int_label_ != nullptr)
    lv_obj_set_style_text_font(this->temp_int_label_, font->get_lv_font(), 0);
  if (this->vm_ != nullptr)
    this->render(*this->vm_);
}

void DialView::apply_decimal_font(const font::Font *font) {
  this->font_decimal_ = font;
  if (font != nullptr && this->temp_dec_label_ != nullptr)
    lv_obj_set_style_text_font(this->temp_dec_label_, font->get_lv_font(), 0);
  if (this->vm_ != nullptr)
    this->render(*this->vm_);
}

void DialView::apply_unit_font(const font::Font *font) {
  this->font_unit_ = font;
  if (font != nullptr && this->temp_unit_label_ != nullptr)
    lv_obj_set_style_text_font(this->temp_unit_label_, font->get_lv_font(), 0);
  if (this->vm_ != nullptr)
    this->render(*this->vm_);
}

void DialView::apply_text_font(const font::Font *font) {
  this->font_text_ = font;
  if (font != nullptr && this->action_label_ != nullptr)
    lv_obj_set_style_text_font(this->action_label_, font->get_lv_font(), 0);
  if (font != nullptr && this->target_label_ != nullptr)
    lv_obj_set_style_text_font(this->target_label_, font->get_lv_font(), 0);
  if (this->vm_ != nullptr)
    this->render(*this->vm_);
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
  // The target row: "low · high" in heat_cool, the single target otherwise
  // (per the reference screenshot; no "target" prefix).
  if (heat_cool) {
    if (vm.target_low_valid() && vm.target_high_valid()) {
      snprintf(buf, sizeof(buf), "%.1f \u00B7 %.1f", vm.displayed_setpoint(Control::LOW),
               vm.displayed_setpoint(Control::HIGH));
    } else if (vm.target_high_valid()) {
      snprintf(buf, sizeof(buf), "\u00B7 %.1f", vm.displayed_setpoint(Control::HIGH));
    } else if (vm.target_low_valid()) {
      snprintf(buf, sizeof(buf), "%.1f \u00B7", vm.displayed_setpoint(Control::LOW));
    } else {
      snprintf(buf, sizeof(buf), "--");
    }
  } else if (vm.temperature_valid()) {
    snprintf(buf, sizeof(buf), "%.1f", vm.displayed_setpoint(Control::TARGET));
  } else {
    snprintf(buf, sizeof(buf), "--");
  }
  lv_label_set_text(this->target_label_, buf);
  lv_label_set_text(this->mode_chip_label_, vm.displayed_mode().c_str());
  if (vm.fan_mode_enabled()) {
    lv_label_set_text(this->fan_chip_label_, vm.displayed_fan_mode().c_str());
    lv_obj_clear_flag(this->fan_chip_, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(this->fan_chip_, LV_OBJ_FLAG_HIDDEN);
  }

  // The current temperature: the integer part in the large font, the decimal
  // digit in the smaller font (hidden while no current temperature is known).
  if (vm.current_valid()) {
    this->format_(vm.current_temperature(), buf, sizeof(buf));
    char *dot = strchr(buf, '.');
    if (dot != nullptr)
      *dot = '\0';
    lv_label_set_text(this->temp_int_label_, buf);
    if (dot != nullptr) {
      lv_label_set_text(this->temp_dec_label_, dot + 1);
      lv_obj_clear_flag(this->temp_dec_label_, LV_OBJ_FLAG_HIDDEN);
    }
  } else {
    lv_label_set_text(this->temp_int_label_, "--");
    lv_obj_add_flag(this->temp_dec_label_, LV_OBJ_FLAG_HIDDEN);
  }
  this->layout_temp_();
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

lv_obj_t *DialView::create_icon_(lv_obj_t *parent) {
  // The target-row knob icon (per the reference screenshot): a thin outer
  // ring with a thick dial arc inside, the arc's gap at the top.
  lv_obj_t *icon = lv_obj_create(parent);
  lv_obj_remove_style_all(icon);
  lv_obj_set_size(icon, ICON_SIZE, ICON_SIZE);
  lv_obj_clear_flag(icon, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(icon, LV_OBJ_FLAG_CLICKABLE);

  // The ring is the arc's MAIN part (a full circle); the indicator span is
  // kept empty (with a non-empty span, LVGL's draw-dsc init quirk would draw
  // a line for the transparent indicator).
  lv_obj_t *ring = lv_arc_create(icon);
  lv_obj_remove_style_all(ring);
  lv_obj_set_size(ring, ICON_SIZE, ICON_SIZE);
  lv_obj_center(ring);
  lv_obj_clear_flag(ring, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(ring, LV_OBJ_FLAG_SCROLLABLE);
  lv_arc_set_bg_angles(ring, 0, 360);
  lv_arc_set_angles(ring, 0, 0);
  lv_obj_set_style_arc_width(ring, ICON_RING_WIDTH, LV_PART_MAIN);
  lv_obj_set_style_arc_color(ring, TEXT_DIM_COLOR, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(ring, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(ring, LV_OPA_TRANSP, LV_PART_KNOB);

  // The thick dial arc is the INDICATOR part (in this LVGL build the arc
  // styles are not inherited from MAIN): a 300-degree span from 300 to 240,
  // i.e. the gap at the top.
  lv_obj_t *dial = lv_arc_create(icon);
  lv_obj_remove_style_all(dial);
  lv_obj_set_size(dial, ICON_DIAL_SIZE, ICON_DIAL_SIZE);
  lv_obj_center(dial);
  lv_obj_clear_flag(dial, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(dial, LV_OBJ_FLAG_SCROLLABLE);
  lv_arc_set_angles(dial, 300, 240);
  lv_arc_set_bg_angles(dial, 0, 0);
  lv_obj_set_style_arc_width(dial, ICON_DIAL_WIDTH, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(dial, TEXT_DIM_COLOR, LV_PART_INDICATOR);
  lv_obj_set_style_arc_opa(dial, LV_OPA_COVER, LV_PART_INDICATOR);
  lv_obj_set_style_arc_rounded(dial, true, LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(dial, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(dial, LV_OPA_TRANSP, LV_PART_KNOB);
  return icon;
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

DialView::GlyphInk DialView::ink_for_(const lv_font_t *font, uint32_t letter) const {
  GlyphInk ink;
  lv_font_glyph_dsc_t dsc;
  if (font == nullptr || !lv_font_get_glyph_dsc(font, &dsc, letter, letter))
    return ink;
  const int32_t line_center = font->line_height / 2;
  // base_line - ofs_y is the ink box's TOP in line-box coordinates, so the
  // ink center is half a box height below it.
  const int32_t ink_center = font->base_line - dsc.ofs_y + dsc.box_h / 2;
  ink.height = dsc.box_h;
  ink.offset = line_center - ink_center;
  return ink;
}

void DialView::layout_temp_() {
  // Center the temperature group on the dial: [digits][unit/decimal column].
  // The column's unit and decimal share the digits' ink span (unit top at the
  // digits' ink top, decimal bottom at the digits' ink bottom).
  const int32_t w_int = lv_obj_get_width(this->temp_int_label_);
  const int32_t w_unit = lv_obj_get_width(this->temp_unit_label_);
  const int32_t w_dec = lv_obj_is_visible(this->temp_dec_label_) ? lv_obj_get_width(this->temp_dec_label_) : 0;
  const int32_t w_col = w_dec > w_unit ? w_dec : w_unit;
  const int32_t x0 = -(w_int + w_col) / 2;

  const GlyphInk ink_int = this->ink_for_(this->font_large_ == nullptr ? nullptr : this->font_large_->get_lv_font(), '2');
  if (ink_int.height == 0) {
    // No font metrics (default font): fall back to line-box alignment.
    const int32_t h_int = lv_obj_get_height(this->temp_int_label_);
    const int32_t h_unit = lv_obj_get_height(this->temp_unit_label_);
    const int32_t h_dec = lv_obj_get_height(this->temp_dec_label_);
    lv_obj_align(this->temp_int_label_, LV_ALIGN_CENTER, x0 + w_int / 2, 0);
    lv_obj_align(this->temp_unit_label_, LV_ALIGN_CENTER, x0 + w_int + w_unit / 2, -h_int / 2 + h_unit / 2);
    lv_obj_align(this->temp_dec_label_, LV_ALIGN_CENTER, x0 + w_int + w_dec / 2, h_int / 2 - h_dec / 2);
    return;
  }
  const GlyphInk ink_unit =
      this->ink_for_(this->font_unit_ == nullptr ? nullptr : this->font_unit_->get_lv_font(), 'C');
  const GlyphInk ink_dec =
      this->ink_for_(this->font_decimal_ == nullptr ? nullptr : this->font_decimal_->get_lv_font(), '7');

  // Digits: ink centered on the dial center; they span [x0, x0 + w_int] so
  // the column starts right where the digits end.
  lv_obj_align(this->temp_int_label_, LV_ALIGN_CENTER, x0 + w_int / 2, ink_int.offset);
  // Unit: ink top at the digits' ink top.
  const int32_t unit_y = -ink_int.height / 2 + ink_unit.height / 2;
  lv_obj_align(this->temp_unit_label_, LV_ALIGN_CENTER, x0 + w_int + w_unit / 2, unit_y + ink_unit.offset);
  // Decimal: ink bottom at the digits' ink bottom.
  const int32_t dec_y = ink_int.height / 2 - ink_dec.height / 2;
  lv_obj_align(this->temp_dec_label_, LV_ALIGN_CENTER, x0 + w_int + w_dec / 2, dec_y + ink_dec.offset);
}

void DialView::format_(float value, char *buf, size_t size) {
  snprintf(buf, size, "%.1f", value);
}

}  // namespace esphome::climate_display
