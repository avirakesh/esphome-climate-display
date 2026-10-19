#pragma once

#include <cstddef>

#include "esphome/components/font/font.h"
#include "esphome/components/lvgl/lvgl_esphome.h"

#include "view_model.h"

namespace esphome::climate_display {

/// The LVGL view of the thermostat: owns all LVGL objects (the dial arc, the
/// setpoint handles, the labels, the mode/fan chips and the offline pill) and
/// the dial geometry. It renders the view model state.
class DialView {
 public:
  /// Build all LVGL objects inside ``parent``.
  void attach(lv_obj_t *parent);
  /// Apply a center-stack font (may arrive after attach); the view re-lays
  /// out the temperature group.
  void apply_font(const font::Font *font);
  void apply_decimal_font(const font::Font *font);
  void apply_unit_font(const font::Font *font);
  void apply_text_font(const font::Font *font);
  /// Render the view model state (call when ``vm.version()`` moves).
  void render(const ClimateViewModel &vm);
  /// Show or hide the "HA offline" pill.
  void set_offline(bool offline);

 private:
  /// The ink (glyph box) metrics of one letter, used to align label text by
  /// its ink instead of its line box.
  struct GlyphInk {
    int32_t height{0};  ///< ink box height in px
    int32_t offset{0};  ///< line box center minus ink center in px
  };
  /// Create a colored zone arc (no track, no knob) for the heat/cool spans.
  lv_obj_t *create_zone_arc_(const lv_color_t &color);
  /// Create a setpoint handle on the dial ring (white fill, colored ring).
  lv_obj_t *create_handle_(const lv_color_t &ring);
  /// Create the target-row knob icon (a thin ring with a thick dial arc).
  lv_obj_t *create_icon_(lv_obj_t *parent);
  /// Create a tonal chip (a button with a centered label) in ``parent``; the
  /// label is reported through ``label``. The label's text color is taken
  /// from ``color_parent``.
  lv_obj_t *create_chip_(lv_obj_t *parent, const lv_color_t &primary, lv_obj_t **label, lv_obj_t *color_parent);
  /// Map a temperature to a dial angle in degrees (135..405; 0 deg is right,
  /// angles increase clockwise, so 135 is bottom-left and 405 bottom-right).
  float angle_for_(float temp) const;
  /// Position a setpoint handle at the angle of ``temp`` (or hide it).
  void place_handle_(lv_obj_t *handle, bool visible, float temp) const;
  /// The ink metrics of ``letter`` in ``font`` (all zeros when the font or
  /// the glyph is unavailable).
  GlyphInk ink_for_(const lv_font_t *font, uint32_t letter) const;
  /// Center the temperature group (digits + unit/decimal column) on the
  /// dial, ink-aligned.
  void layout_temp_();
  /// Apply or clear the focus outline from the view model state.
  void render_focus_(const ClimateViewModel &vm) const;
  /// Format a temperature with one decimal into ``buf``.
  static void format_(float value, char *buf, size_t size);

  lv_obj_t *parent_{nullptr};
  /// Dark background arc spanning the full dial.
  lv_obj_t *track_{nullptr};
  /// Heat-zone arc: from the dial start to the low setpoint (red).
  lv_obj_t *heat_arc_{nullptr};
  /// Cool-zone arc: from the high setpoint to the dial end (blue).
  lv_obj_t *cool_arc_{nullptr};
  lv_obj_t *handle_target_{nullptr};
  lv_obj_t *handle_low_{nullptr};
  lv_obj_t *handle_high_{nullptr};
  /// Center stack (per the reference screenshot): the HVAC action above the
  /// current temperature (large digits, with the °C unit and the smaller
  /// decimal digit stacked in a right-hand column), and the target row
  /// (knob icon + low·high range) below it.
  lv_obj_t *action_label_{nullptr};
  lv_obj_t *temp_int_label_{nullptr};
  /// Hidden while no current temperature is available.
  lv_obj_t *temp_dec_label_{nullptr};
  lv_obj_t *temp_unit_label_{nullptr};
  /// Horizontal row holding the knob icon and the target label.
  lv_obj_t *target_row_{nullptr};
  lv_obj_t *target_label_{nullptr};
  /// Horizontal row holding the mode and fan chips in the dial's bottom gap.
  lv_obj_t *chip_row_{nullptr};
  lv_obj_t *mode_chip_{nullptr};
  lv_obj_t *mode_chip_label_{nullptr};
  /// Hidden while the entity exposes no fan modes.
  lv_obj_t *fan_chip_{nullptr};
  lv_obj_t *fan_chip_label_{nullptr};
  lv_obj_t *offline_pill_{nullptr};

  /// Center-stack fonts (optional; the LVGL default font applies when null).
  const font::Font *font_large_{nullptr};
  const font::Font *font_decimal_{nullptr};
  const font::Font *font_unit_{nullptr};
  const font::Font *font_text_{nullptr};

  /// The view model the geometry helpers read the dial range from; set on
  /// every render.
  const ClimateViewModel *vm_{nullptr};
};

}  // namespace esphome::climate_display
