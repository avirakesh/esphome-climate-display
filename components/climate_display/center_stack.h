#pragma once

#include <string>

#include "esphome/components/font/font.h"
#include "esphome/components/lvgl/lvgl_esphome.h"

#include "dial_geometry.h"
#include "view_model.h"

namespace esphome::climate_display {

/// First letter capitalized for display (the reference shows "Idle"); the
/// view model keeps the raw value HA pushed. Shared with the mode/fan card
/// labels (dial_view.cpp capitalizes the same way - one rule, one place).
std::string capitalize_(const std::string &text);

/// The thermostat's center stack: the HVAC action label, the current-
/// temperature group (large digits with the °C unit and the smaller decimal
/// stacked in a right-hand column), the target row, and the "HA offline"
/// pill. It owns the center-stack objects, the fonts that go on them, the
/// text-write gating caches, and the font-metric-derived placement that
/// holds the vertical rhythm when the user scales fonts without proportional
/// line heights. DialView owns the dial around it, and measures the stack
/// through the read surface at the bottom (warn_fit).
class CenterStack {
 public:
  /// The stack's fixed colors (from the reference screenshot, not
  /// theme-derived).
  struct Style {
    lv_color_t text;      ///< action label and temperature group
    lv_color_t text_dim;  ///< the target row's range label
  };

  /// The ink (glyph box) metrics of one letter, used to align label text by
  /// its ink instead of its line box.
  struct GlyphInk {
    int32_t height{0};  ///< ink box height in px
    int32_t offset{0};  ///< line box center minus ink center in px
  };

  /// Create the text objects inside ``parent``, referencing (not copying)
  /// the dial geometry - the same DialGeometry DialView re-seeds on a box
  /// change. The pill is NOT created here: it must be the last child so it
  /// draws above everything, so it comes through attach_pill after
  /// DialView has created its cards (creation order is LVGL's z-order).
  void attach(lv_obj_t *parent, const DialGeometry &geom, const Style &style);
  /// Create the offline pill (see attach for why it is a separate phase).
  void attach_pill(lv_obj_t *parent);

  /// Apply a center-stack font (optional; the LVGL default font applies
  /// when null). The fonts whose placement math reads their metrics
  /// (digits, action/target text) re-align the stack.
  void apply_font(const font::Font *font);
  void apply_decimal_font(const font::Font *font);
  void apply_unit_font(const font::Font *font);
  void apply_text_font(const font::Font *font);

  /// Render sections (called by DialView::render, in its order; each owns
  /// the gating caches of the objects it writes).
  void render_action(const ClimateViewModel &vm);
  void render_temperature(const ClimateViewModel &vm);
  void render_target_row(const ClimateViewModel &vm);

  /// Show or hide the "HA offline" pill.
  void set_offline(bool offline);

  /// Re-align every object whose placement is font-metric- or
  /// geometry-derived (after attach, a font change, or a box rebuild).
  void relayout();

  // --- read surface for DialView::warn_fit (measure-only: the sole-writer
  /// invariant still holds, warn_fit never writes these objects) -----------
  int32_t action_y() const;
  int32_t target_y() const;
  /// The ink metrics of a digit in the large font (zeros without metrics).
  GlyphInk digits_ink() const;
  lv_obj_t *action_label() const { return this->action_label_; }
  lv_obj_t *temp_int_label() const { return this->temp_int_label_; }
  lv_obj_t *temp_dec_label() const { return this->temp_dec_label_; }
  lv_obj_t *temp_unit_label() const { return this->temp_unit_label_; }
  lv_obj_t *target_row() const { return this->target_row_; }

 private:
  /// Create a content-sized centered flex row with no box of its own (the
  /// target row's shape; the mode/fan card rows share it in dial_view.cpp).
  lv_obj_t *create_flex_row_(lv_obj_t *parent);
  /// The ink metrics of ``letter`` in ``font`` (all zeros when either is
  /// unavailable).
  GlyphInk ink_for_(const lv_font_t *font, uint32_t letter) const;
  /// The offline pill's height: geom_.pill_h, but never below its
  /// (unscaled, LVGL-default) label font's line height plus a gap.
  int32_t pill_h_() const;
  /// Center the temperature group (digits + unit/decimal column) on the
  /// dial, ink-aligned.
  void layout_temp_();
  /// Set a label's text only when it differs from ``cache`` (and update the
  /// cache); returns true when the label was written.
  static bool set_text_if_changed_(lv_obj_t *label, std::string &cache, const char *text);
  /// Store a font in ``slot`` and set it on ``label`` when both are present.
  static void apply_font_(const font::Font *font, const font::Font **slot, lv_obj_t *label);

  /// The dial geometry (the owner's object, referenced not copied): the
  /// placement math and pill sizing read it per call, so a box rebuild only
  /// re-seeds DialView's instance.
  const DialGeometry *geom_{nullptr};
  Style style_{};

  lv_obj_t *action_label_{nullptr};
  lv_obj_t *temp_int_label_{nullptr};
  /// Hidden while no current temperature is available.
  lv_obj_t *temp_dec_label_{nullptr};
  lv_obj_t *temp_unit_label_{nullptr};
  /// Horizontal flex row holding the target label.
  lv_obj_t *target_row_{nullptr};
  lv_obj_t *target_label_{nullptr};
  lv_obj_t *offline_pill_{nullptr};

  /// Center-stack fonts (optional; the LVGL default font applies when null).
  const font::Font *font_large_{nullptr};
  const font::Font *font_decimal_{nullptr};
  const font::Font *font_unit_{nullptr};
  const font::Font *font_text_{nullptr};

  /// Gating caches (the LVGL-setter-always-refreshes rule - see the cache
  /// block in dial_view.h): one struct per render section above, each
  /// written only by its section.
  struct ActionCache {
    std::string action;
  };
  struct TemperatureCache {
    std::string temp_int, temp_dec;
  };
  struct TargetRowCache {
    std::string text;
  };
  ActionCache action_cache_;
  TemperatureCache temp_cache_;
  TargetRowCache target_cache_;
};

}  // namespace esphome::climate_display
