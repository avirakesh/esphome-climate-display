#pragma once

#include <cstddef>
#include <functional>

#include "esphome/components/font/font.h"
#include "esphome/components/lvgl/lvgl_esphome.h"

#include "view_model.h"

namespace esphome::climate_display {

/// The LVGL view of the thermostat: owns all LVGL objects (the dial arc, the
/// setpoint handles, the labels, the mode chip and the offline pill), the
/// dial geometry and the touch event handling. It renders the view model
/// state and reports user input back through callbacks.
class DialView {
 public:
  /// Build all LVGL objects inside ``parent``.
  void attach(lv_obj_t *parent);
  /// Apply the large current-temperature font (may arrive after attach).
  void apply_font(const font::Font *font);
  /// Render the view model state (call when ``vm.version()`` moves).
  void render(const ClimateViewModel &vm);
  /// Show or hide the "HA offline" pill.
  void set_offline(bool offline);

  /// View input callbacks (set before the first render).
  void set_select_callback(std::function<void(Control)> callback) { this->select_cb_ = std::move(callback); }
  void set_drag_callback(std::function<void(Control, float)> callback) { this->drag_cb_ = std::move(callback); }
  void set_drag_end_callback(std::function<void(Control)> callback) { this->drag_end_cb_ = std::move(callback); }

 private:
  /// Create a setpoint handle on the dial ring.
  lv_obj_t *create_handle_(const lv_color_t &primary);
  /// Map a temperature to a dial angle in degrees (135..405; 0 deg is right,
  /// angles increase clockwise, so 135 is bottom-left and 405 bottom-right).
  float angle_for_(float temp) const;
  /// Map the current touch point to a temperature for ``control``.
  float temperature_at_(Control control) const;
  /// Position a setpoint handle at the angle of ``temp`` (or hide it).
  void place_handle_(lv_obj_t *handle, bool visible, float temp) const;
  /// Apply or clear the focus outline from the view model state.
  void render_focus_(const ClimateViewModel &vm) const;
  /// Format a temperature with one decimal into ``buf``.
  static void format_(float value, char *buf, size_t size);

  static void on_handle_(lv_event_t *event);
  static void on_chip_(lv_event_t *event);

  lv_obj_t *parent_{nullptr};
  lv_obj_t *arc_{nullptr};
  lv_obj_t *handle_target_{nullptr};
  lv_obj_t *handle_low_{nullptr};
  lv_obj_t *handle_high_{nullptr};
  lv_obj_t *current_temp_label_{nullptr};
  lv_obj_t *target_label_{nullptr};
  lv_obj_t *mode_chip_{nullptr};
  lv_obj_t *mode_chip_label_{nullptr};
  lv_obj_t *action_label_{nullptr};
  lv_obj_t *offline_pill_{nullptr};

  /// The view model the touch handlers read the dial range from; set on every
  /// render, which happens before the LVGL loop processes any touch.
  const ClimateViewModel *vm_{nullptr};
  /// Mirror of the pressed handle, to pair PRESSING with RELEASED.
  bool pressing_{false};
  Control pressing_control_{Control::TARGET};

  std::function<void(Control)> select_cb_{};
  std::function<void(Control, float)> drag_cb_{};
  std::function<void(Control)> drag_end_cb_{};
};

}  // namespace esphome::climate_display
