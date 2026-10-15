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

  // --- mode chip: M3 tonal pill in the dial's bottom gap ------------------------
  this->mode_chip_ = lv_button_create(parent);
  lv_obj_set_size(this->mode_chip_, LV_SIZE_CONTENT, CHIP_HEIGHT);
  lv_obj_align(this->mode_chip_, LV_ALIGN_CENTER, 0, CHIP_Y_OFFSET);
  lv_obj_set_style_radius(this->mode_chip_, CHIP_HEIGHT / 2, 0);
  lv_obj_set_style_bg_color(this->mode_chip_, primary, 0);
  lv_obj_set_style_bg_opa(this->mode_chip_, 25, 0);
  lv_obj_set_style_pad_hor(this->mode_chip_, 14, 0);
  this->mode_chip_label_ = lv_label_create(this->mode_chip_);
  lv_obj_center(this->mode_chip_label_);
  lv_label_set_text(this->mode_chip_label_, "--");
  lv_obj_set_style_text_color(this->mode_chip_label_,
                              lv_obj_get_style_text_color(parent, LV_PART_MAIN), 0);
  lvgl::LvglComponent::add_event_cb(this->mode_chip_, &DialView::on_chip_, LV_EVENT_CLICKED, this);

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

  if (vm.current_valid()) {
    this->format_(vm.current_temperature(), buf, sizeof(buf));
    lv_label_set_text(this->current_temp_label_, buf);
  }
  lv_label_set_text(this->action_label_, vm.hvac_action().empty() ? "--" : vm.hvac_action().c_str());

  this->render_focus_(vm);
}

void DialView::render_focus_(const ClimateViewModel &vm) const {
  lv_obj_t *objects[] = {this->mode_chip_, this->handle_target_, this->handle_low_, this->handle_high_};
  for (lv_obj_t *obj : objects)
    lv_obj_set_style_outline_width(obj, 0, 0);
  lv_obj_t *focus_obj = nullptr;
  if (vm.control_active(vm.focus())) {
    switch (vm.focus()) {
      case Control::MODE:
        focus_obj = this->mode_chip_;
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
  lvgl::LvglComponent::add_event_cb(handle, &DialView::on_handle_, LV_EVENT_CLICKED, this);
  lvgl::LvglComponent::add_event_cb(handle, &DialView::on_handle_, LV_EVENT_PRESSING, this);
  lvgl::LvglComponent::add_event_cb(handle, &DialView::on_handle_, LV_EVENT_RELEASED, this);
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

float DialView::temperature_at_(Control control) const {
  lv_indev_t *indev = lv_indev_active();
  lv_point_t p;
  if (indev == nullptr || this->vm_ == nullptr)
    return 0.0f;
  lv_indev_get_point(indev, &p);
  lv_area_t coords;
  lv_obj_get_coords(this->arc_, &coords);
  const float cx = (coords.x1 + coords.x2) / 2.0f;
  const float cy = (coords.y1 + coords.y2) / 2.0f;
  const float dx = static_cast<float>(p.x) - cx;
  const float dy = static_cast<float>(p.y) - cy;
  if (dx == 0.0f && dy == 0.0f)
    return 0.0f;
  // Screen angles: 0 deg at 3 o'clock, increasing clockwise (y points down).
  float theta = atan2f(dy, dx) * 180.0f / PI;
  while (theta < 0.0f)
    theta += 360.0f;
  while (theta >= 360.0f)
    theta -= 360.0f;
  // The dial spans 135..405 with the bottom gap at 45..135; map a point in
  // the gap to the nearest dial end.
  if (theta < 45.0f)
    theta += 360.0f;
  else if (theta < 135.0f)
    theta = (theta < 90.0f) ? DIAL_START_ANGLE + DIAL_SWEEP : DIAL_START_ANGLE;
  const float t = (theta - DIAL_START_ANGLE) / DIAL_SWEEP;
  float temp = this->vm_->min_temperature() + t * (this->vm_->max_temperature() - this->vm_->min_temperature());
  temp = roundf(temp * 10.0f) / 10.0f;  // 0.1 resolution
  return this->vm_->clamp_setpoint(control, temp);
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

// --- touch handlers ------------------------------------------------------------------------

void DialView::on_handle_(lv_event_t *event) {
  auto *self = static_cast<DialView *>(lv_event_get_user_data(event));
  lv_obj_t *handle = static_cast<lv_obj_t *>(lv_event_get_target(event));
  Control control;
  if (handle == self->handle_target_)
    control = Control::TARGET;
  else if (handle == self->handle_low_)
    control = Control::LOW;
  else
    control = Control::HIGH;
  const auto code = lv_event_get_code(event);
  if (code == LV_EVENT_CLICKED) {
    // A tap (or the end of a drag) selects the control.
    if (self->select_cb_)
      self->select_cb_(control);
  } else if (code == LV_EVENT_PRESSING) {
    self->pressing_ = true;
    self->pressing_control_ = control;
    if (self->drag_cb_)
      self->drag_cb_(control, self->temperature_at_(control));
  } else if (code == LV_EVENT_RELEASED) {
    const bool was_pressed = self->pressing_ && self->pressing_control_ == control;
    self->pressing_ = false;
    if (was_pressed && self->drag_end_cb_)
      self->drag_end_cb_(control);
  }
}

void DialView::on_chip_(lv_event_t *event) {
  auto *self = static_cast<DialView *>(lv_event_get_user_data(event));
  if (lv_event_get_code(event) == LV_EVENT_CLICKED && self->select_cb_)
    self->select_cb_(Control::MODE);
}

}  // namespace esphome::climate_display
