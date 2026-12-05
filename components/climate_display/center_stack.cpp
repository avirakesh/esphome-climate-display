#include "center_stack.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>

#include "lvgl_compat.h"

namespace esphome::climate_display {

std::string capitalize_(const std::string &text) {
  if (text.empty() || !islower(static_cast<unsigned char>(text[0])))
    return text;
  std::string out = text;
  out[0] = static_cast<char>(toupper(static_cast<unsigned char>(text[0])));
  return out;
}

namespace {

/// Size of the scratch buffers used to format label text.
constexpr size_t TEXT_BUFFER_SIZE = 24;

}  // namespace

void CenterStack::attach(lv_obj_t *parent, const DialGeometry &geom, const Style &style) {
  this->geom_ = &geom;
  this->style_ = style;

  // The HVAC action, above the current temperature:
  this->action_label_ = lv_label_create(parent);
  lv_label_set_text(this->action_label_, "--");
  lv_obj_set_style_text_color(this->action_label_, this->style_.text, 0);
  lv_obj_align(this->action_label_, LV_ALIGN_CENTER, 0, this->action_y());

  // The current temperature: large digits, with the °C unit (ink top at the
  // digits' ink top) and the smaller decimal digit (ink bottom at the digits'
  // ink bottom) stacked in a right-hand column. layout_temp_() centers the
  // group (its widths follow the text).
  this->temp_int_label_ = lv_label_create(parent);
  lv_label_set_text(this->temp_int_label_, "--");
  lv_obj_set_style_text_color(this->temp_int_label_, this->style_.text, 0);
  // The reference's digits sit looser than Montserrat's natural tracking;
  // widen the inter-digit gap to match.
  lv_obj_set_style_text_letter_space(this->temp_int_label_, this->geom_->digit_letter_space, 0);

  this->temp_dec_label_ = lv_label_create(parent);
  lv_label_set_text(this->temp_dec_label_, "");
  lv_obj_set_style_text_color(this->temp_dec_label_, this->style_.text, 0);
  set_hidden(this->temp_dec_label_, true);

  this->temp_unit_label_ = lv_label_create(parent);
  lv_label_set_text(this->temp_unit_label_, "°C");
  lv_obj_set_style_text_color(this->temp_unit_label_, this->style_.text, 0);

  // The target row: the "low · high" range label (a flex row keeps it
  // centered).
  this->target_row_ = this->create_flex_row_(parent);
  lv_obj_align(this->target_row_, LV_ALIGN_CENTER, 0, this->target_y());

  this->target_label_ = lv_label_create(this->target_row_);
  lv_label_set_text(this->target_label_, "--");
  lv_obj_set_style_text_color(this->target_label_, this->style_.text_dim, 0);

  // Initial placement of the temperature group ("--" state).
  this->layout_temp_();
}

lv_obj_t *CenterStack::create_flex_row_(lv_obj_t *parent) {
  // A content-sized centered flex row with no box of its own: the default
  // object style would give it a (white) background.
  lv_obj_t *row = lv_obj_create(parent);
  lv_obj_remove_style_all(row);
  lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  set_scrollable(row, false);
  set_clickable(row, false);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  return row;
}

void CenterStack::attach_pill(lv_obj_t *parent) {
  this->offline_pill_ = lv_obj_create(parent);
  lv_obj_set_size(this->offline_pill_, LV_SIZE_CONTENT, this->pill_h_());
  lv_obj_align(this->offline_pill_, LV_ALIGN_TOP_MID, 0, this->geom_->pill_top_y);
  lv_obj_set_style_radius(this->offline_pill_, this->pill_h_() / 2, 0);
  lv_obj_set_style_bg_color(this->offline_pill_, lv_palette_main(LV_PALETTE_RED), 0);
  lv_obj_set_style_pad_all(this->offline_pill_, this->geom_->pill_pad, 0);
  set_scrollable(this->offline_pill_, false);
  set_clickable(this->offline_pill_, false);
  lv_obj_t *offline_text = lv_label_create(this->offline_pill_);
  lv_obj_center(offline_text);
  lv_label_set_text(offline_text, "HA offline");
  lv_obj_set_style_text_color(offline_text, lv_color_white(), 0);
  set_hidden(this->offline_pill_, true);
}

// --- center-stack fonts -------------------------------------------------------------

// get_lv_font() exists under USE_LVGL_FONT, which the widget registers
// through its LVGL "font" use. (The font::Font* convenience overload in
// lvgl_esphome.h lives in namespace esphome::lvgl and is not visible here.)
void CenterStack::apply_font_(const font::Font *font, const font::Font **slot, lv_obj_t *label) {
  *slot = font;
  if (font != nullptr && label != nullptr)
    lv_obj_set_style_text_font(label, font->get_lv_font(), 0);
}

void CenterStack::apply_font(const font::Font *font) {
  this->apply_font_(font, &this->font_large_, this->temp_int_label_);
  this->relayout();  // the digits' ink metrics feed the derived offsets
}

void CenterStack::apply_decimal_font(const font::Font *font) {
  this->apply_font_(font, &this->font_decimal_, this->temp_dec_label_);
}

void CenterStack::apply_unit_font(const font::Font *font) {
  this->apply_font_(font, &this->font_unit_, this->temp_unit_label_);
}

void CenterStack::apply_text_font(const font::Font *font) {
  this->apply_font_(font, &this->font_text_, this->action_label_);
  this->apply_font_(font, &this->font_text_, this->target_label_);
  this->relayout();  // the cap/digit ink metrics feed the derived offsets
}

void CenterStack::set_offline(bool offline) {
  if (this->offline_pill_ == nullptr)
    return;
  set_hidden(this->offline_pill_, !offline);
}

void CenterStack::relayout() {
  lv_obj_set_style_text_letter_space(this->temp_int_label_, this->geom_->digit_letter_space, 0);
  lv_obj_align(this->action_label_, LV_ALIGN_CENTER, 0, this->action_y());
  lv_obj_align(this->target_row_, LV_ALIGN_CENTER, 0, this->target_y());
  const int32_t ph = this->pill_h_();
  lv_obj_set_size(this->offline_pill_, LV_SIZE_CONTENT, ph);
  lv_obj_set_style_radius(this->offline_pill_, ph / 2, 0);
  lv_obj_set_style_pad_all(this->offline_pill_, this->geom_->pill_pad, 0);
  lv_obj_align(this->offline_pill_, LV_ALIGN_TOP_MID, 0, this->geom_->pill_top_y);
  this->layout_temp_();
}

// --- font-metric-derived center-stack placement -----------------------------------
//
// The action label and target row use the fixed geometry offsets only as a
// fallback: the real placement derives from the fonts' ink metrics, so the
// vertical rhythm (ink gaps) holds when the user scales fonts without a
// proportional line height (those ratios differ across font families, and
// the geometry constants encode one family's metrics at 480). At the design
// pairing the derivation reproduces the design constants exactly.

CenterStack::GlyphInk CenterStack::ink_for_(const lv_font_t *font, uint32_t letter) const {
  GlyphInk ink;
  lv_font_glyph_dsc_t dsc;
  if (font == nullptr || !lv_font_get_glyph_dsc(font, &dsc, letter, letter))
    return ink;
  const int32_t line_center = font->line_height / 2;
  // The ink box's TOP in line-box coordinates, exactly as lv_draw_letter
  // positions it (lv_draw_label.c: line_height - base_line - box_h - ofs_y);
  // the ink center is half a box height below it. Mirroring the renderer
  // keeps this consistent with whatever ofs_y convention a font uses.
  const int32_t ink_center = font->line_height - font->base_line - dsc.ofs_y - dsc.box_h / 2;
  ink.height = dsc.box_h;
  ink.offset = line_center - ink_center;
  return ink;
}

CenterStack::GlyphInk CenterStack::digits_ink() const {
  return this->ink_for_(this->font_large_ == nullptr ? nullptr : this->font_large_->get_lv_font(), '2');
}

int32_t CenterStack::action_y() const {
  const lv_font_t *large = this->font_large_ == nullptr ? nullptr : this->font_large_->get_lv_font();
  const lv_font_t *text = this->font_text_ == nullptr ? nullptr : this->font_text_->get_lv_font();
  const GlyphInk digits = this->ink_for_(large, '2');
  const GlyphInk cap = this->ink_for_(text, 'H');  // cap height: the action's stable top
  if (digits.height == 0 || cap.height == 0)
    return this->geom_->action_y;
  // The digits are ink-centered on the dial center, their ink top at
  // -(h/2); lift the action by the ink gap and center its cap box there.
  const int32_t digits_ink_top = -(digits.height / 2);
  const int32_t cap_center =
      digits_ink_top - this->geom_->action_ink_gap - (cap.height + 1) / 2;  // ceil half-height
  return cap_center + cap.offset;  // label box center from the ink center (ink_for_ sign)
}

int32_t CenterStack::target_y() const {
  const lv_font_t *large = this->font_large_ == nullptr ? nullptr : this->font_large_->get_lv_font();
  const lv_font_t *text = this->font_text_ == nullptr ? nullptr : this->font_text_->get_lv_font();
  const GlyphInk digits = this->ink_for_(large, '2');
  const GlyphInk digit = this->ink_for_(text, '2');  // the row shows digits ("22.0 · 26.0")
  if (digits.height == 0 || digit.height == 0)
    return this->geom_->target_y;
  const int32_t digits_ink_bottom = -(digits.height / 2) + digits.height;
  const int32_t target_ink_top = digits_ink_bottom + this->geom_->target_ink_gap;
  const int32_t digit_center = target_ink_top + digit.height / 2;
  return digit_center + digit.offset;
}

int32_t CenterStack::pill_h_() const {
  // The pill's label carries the fixed-size LVGL default font, so a shrunk
  // pill must never clip it; the design height wins whenever it clears the
  // text.
  const lv_font_t *lf = lv_obj_get_style_text_font(this->offline_pill_, LV_PART_MAIN);
  const int32_t min_h = (lf == nullptr ? 0 : lf->line_height) + 4;
  return std::max(this->geom_->pill_h, min_h);
}

void CenterStack::layout_temp_() {
  // Center the temperature group on the dial: [digits][unit/decimal column].
  // The column's unit and decimal share the digits' ink span (unit top at the
  // digits' ink top, decimal bottom at the digits' ink bottom).
  //
  // A label's LV_SIZE_CONTENT box is only recomputed in a layout pass, so
  // measuring right after set_text would see the *previous* text's width -
  // 0 on the very first render. Flush the pending layout before measuring
  // (troubleshooting/first-render-overlapping-temperature-column.md).
  lv_obj_update_layout(this->temp_int_label_);
  const int32_t w_int = lv_obj_get_width(this->temp_int_label_);
  const int32_t w_unit = lv_obj_get_width(this->temp_unit_label_);
  const int32_t w_dec = lv_obj_is_visible(this->temp_dec_label_) ? lv_obj_get_width(this->temp_dec_label_) : 0;
  const int32_t w_col = w_dec > w_unit ? w_dec : w_unit;
  const int32_t x0 = -(w_int + w_col) / 2;

  const GlyphInk ink_int = this->digits_ink();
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

// --- render sections (each owns the gating caches of the objects it writes) -------

void CenterStack::render_action(const ClimateViewModel &vm) {
  // The HVAC action, first letter capitalized. The cache holds the raw
  // pushed value (capitalize_ would allocate on every render); the empty
  // action's "--" is the label's creation text, so the initial state needs
  // no write.
  const std::string &action = vm.hvac_action();
  if (action == this->action_cache_.action)
    return;
  this->action_cache_.action = action;
  if (action.empty())
    lv_label_set_text(this->action_label_, "--");
  else
    lv_label_set_text(this->action_label_, capitalize_(action).c_str());
}

void CenterStack::render_temperature(const ClimateViewModel &vm) {
  char buf[TEXT_BUFFER_SIZE];
  // The current temperature: the integer part in the large font, the decimal
  // (point + digit, per the reference screenshot) in the smaller font
  // (hidden while no current temperature is known).
  bool temp_changed = false;
  if (vm.current_valid()) {
    snprintf(buf, sizeof(buf), "%.1f", vm.current_temperature());
    char *dot = strchr(buf, '.');
    if (dot != nullptr)
      *dot = '\0';
    temp_changed = set_text_if_changed_(this->temp_int_label_, this->temp_cache_.temp_int, buf);
    if (dot != nullptr) {
      char dec[TEXT_BUFFER_SIZE];
      snprintf(dec, sizeof(dec), ".%s", dot + 1);
      temp_changed |= set_text_if_changed_(this->temp_dec_label_, this->temp_cache_.temp_dec, dec);
      set_hidden(this->temp_dec_label_, false);
    }
  } else {
    temp_changed = set_text_if_changed_(this->temp_int_label_, this->temp_cache_.temp_int, "--");
    set_hidden(this->temp_dec_label_, true);
  }
  if (temp_changed)
    this->layout_temp_();
}

void CenterStack::render_target_row(const ClimateViewModel &vm) {
  char buf[TEXT_BUFFER_SIZE];
  // The target row: "low · high" in heat_cool, the single target in heat/cool
  // (per the reference screenshot; no "target" prefix). Modes without a
  // setpoint (auto, dry, fan_only, off) hide the row - showing a stale
  // target would imply a setpoint the mode does not have.
  const bool heat_cool = vm.heat_cool();
  if (!vm.setpoint_mode()) {
    set_hidden(this->target_row_, true);
  } else {
    set_hidden(this->target_row_, false);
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
    set_text_if_changed_(this->target_label_, this->target_cache_.text, buf);
  }
}

bool CenterStack::set_text_if_changed_(lv_obj_t *label, std::string &cache, const char *text) {
  if (text != nullptr && cache == text)
    return false;
  cache = text != nullptr ? text : "";
  lv_label_set_text(label, text);
  return true;
}

}  // namespace esphome::climate_display
