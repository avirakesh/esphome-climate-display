#include "dial_view.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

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
/// The current-temperature pip: a soft-edged dot on the ring (radial
/// gradient: opaque core, transparent edge), slightly smaller than the
/// track width (drawn above the zone arcs, below the setpoint handles).
constexpr int32_t PIP_SIZE = RING_WIDTH - 4;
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
/// The dry-mode icon's tint (the sun glyph reads as sunlight).
const lv_color_t DRY_COLOR = lv_color_make(0xFF, 0xB7, 0x4D);
const lv_color_t TEXT_COLOR = lv_color_make(0xE2, 0xE2, 0xE2);
/// The dimmer text of the target row (the range label).
const lv_color_t TEXT_DIM_COLOR = lv_color_make(0xC8, 0xC8, 0xC8);
/// The mode/fan card surface: a lighter tone than the panel background.
const lv_color_t CARD_BG_COLOR = lv_color_make(0x24, 0x24, 0x24);
/// The card fill while its control is SELECTED (a clear step brighter than
/// the resting surface — the selection feedback).
const lv_color_t CARD_BG_ACTIVE_COLOR = lv_color_make(0x3A, 0x3A, 0x3A);
/// The current-temperature pip: neutral white, opaque at the pip's center
/// and fading to fully transparent at the ring edge (radial gradient stops,
/// position on the 0..255 scale LVGL uses).
const lv_color_t PIP_STOP_COLORS[] = {lv_color_white(), lv_color_white()};
const lv_opa_t PIP_STOP_OPAS[] = {LV_OPA_COVER, LV_OPA_TRANSP};
const uint8_t PIP_STOP_FRACS[] = {0, 255};
/// Radius (px) of the fully-opaque core; the falloff runs from here to the
/// pip's edge.
constexpr int32_t PIP_CORE_RADIUS = 3;

// Center-stack positions, relative to the widget center (LV_ALIGN_CENTER):
// the HVAC action above the current temperature, the target row below it
// (the temperature group is centered on the dial).
constexpr int32_t ACTION_Y_OFFSET = -87;
constexpr int32_t TARGET_Y_OFFSET = 89;

// Mode/fan cards in the dial's bottom gap: rounded rectangles with a filled
// surface (a lighter tone than the panel background), no border. The fan
// card is wider than the mode card: it holds the fan glyph plus the mode
// word ("Medium" at chip size is the longest), while the mode card is icon-
// only (or short words like "Heat Cool"). The offsets center the unequal
// pair as a block, and keep the cards' outer top corners clear of the dial
// ring's end caps (the closest point sits ~13 px from the cap center).
constexpr int32_t CARD_WIDTH = 92;
constexpr int32_t FAN_CARD_WIDTH = 134;
constexpr int32_t CARD_HEIGHT = 52;
constexpr int32_t CARD_RADIUS = 14;
// The offsets center the unequal pair as a block (pair block spans ±119).
constexpr int32_t MODE_CARD_X_OFFSET = 73;  // mode at −X (the "−" position)
constexpr int32_t FAN_CARD_X_OFFSET = 52;   // fan at +X (the "+" position)
constexpr int32_t CARD_Y_OFFSET = RING_RADIUS - 34;  // in the dial's bottom gap
/// Size pop (px added to width and height) for a setpoint handle while its
/// control is HIGHLIGHTED (+4) or SELECTED (+8) — a stepped pop so the two
/// focus states are easy to tell apart.
constexpr int32_t HANDLE_HIGHLIGHT_GROW = 4;
constexpr int32_t HANDLE_SELECTED_GROW = 8;

/// First letter capitalized for display (the reference shows "Idle"); the
/// view model keeps the raw value HA pushed.
std::string capitalize_(std::string text) {
  if (!text.empty() && islower(static_cast<unsigned char>(text[0])))
    text[0] = static_cast<char>(toupper(static_cast<unsigned char>(text[0])));
  return text;
}

/// Card label text: every word capitalized (the reference shows "Idle"), and
/// multi-word values (heat_cool, fan_only) split at the underscore into words
/// separated by spaces ("Heat Cool").
std::string card_label_(const std::string &value) {
  std::string text;
  auto add_word = [&text](std::string word) {
    if (word.empty())
      return;
    if (!text.empty())
      text += ' ';
    text += capitalize_(word);
  };
  std::string word;
  for (char c : value) {
    if (c == '_') {
      add_word(word);
      word.clear();
    } else {
      word += c;
    }
  }
  add_word(word);
  return text;
}

/// The Material Symbols codepoints (as UTF-8) of the HVAC mode icon. The icon
/// font (see the widget's font_mode_icon) carries these glyphs — the official
/// Material Symbols codepoints, so any full Material Symbols font works;
/// modes without a mapping fall back to the card's text label. The second
/// glyph is only set for heat_cool: a two-color pair (red flame, blue
/// snowflake) that needs a label per glyph, unlike a single colored label.
std::pair<const char *, const char *> mode_icon_(const std::string &mode) {
  if (mode == "off")
    return {"\uF8C7", nullptr};  // power_settings_new
  if (mode == "heat")
    return {"\uEF55", nullptr};  // local_fire_department
  if (mode == "cool")
    return {"\uEB3B", nullptr};  // ac_unit
  if (mode == "heat_cool")
    return {"\uEF55", "\uEB3B"};  // local_fire_department + ac_unit
  if (mode == "auto")
    return {"\uEC20", nullptr};  // auto_mode (the M3 sparkle-circle Auto glyph)
  if (mode == "fan_only")
    return {"\uEFD8", nullptr};  // air
  if (mode == "dry")
    return {"\uE430", nullptr};  // wb_sunny
  return {nullptr, nullptr};
}

/// The icon colors: the mode's zone tint (the setpoint handle rings' colors),
/// dim for off, the sun's yellow for dry, neutral white for the remaining
/// non-zone modes. heat_cool is two-toned: the flame red, the snowflake blue
/// (the second color belongs to the second label).
std::pair<lv_color_t, lv_color_t> mode_icon_colors_(const std::string &mode) {
  if (mode == "heat")
    return {RING_HEAT_COLOR, RING_HEAT_COLOR};
  if (mode == "cool")
    return {RING_COOL_COLOR, RING_COOL_COLOR};
  if (mode == "heat_cool")
    return {RING_HEAT_COLOR, RING_COOL_COLOR};
  if (mode == "dry")
    return {DRY_COLOR, DRY_COLOR};
  if (mode == "off")
    return {TEXT_DIM_COLOR, TEXT_DIM_COLOR};
  return {TEXT_COLOR, TEXT_COLOR};
}

}  // namespace

void DialView::attach(lv_obj_t *parent) {
  this->parent_ = parent;
  // The widget builds and paints its own look: drop the LVGL default-theme
  // styles (light bg, 1 px border, padding) so no light border or gap shows
  // along its edges.
  lv_obj_remove_style_all(parent);
  lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);

  // Fixed dark background (the reference look; the widget fills its page).
  lv_obj_set_style_bg_color(parent, BG_COLOR, 0);
  lv_obj_set_style_bg_opa(parent, LV_OPA_COVER, 0);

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

  // --- current-temperature pip (created after the zone arcs so it draws on
  // top of them, before the setpoint handles so they draw on top of it) -----
  this->pip_current_ = this->create_pip_(parent);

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
  // The reference's digits sit looser than Montserrat's natural tracking;
  // widen the inter-digit gap to match.
  lv_obj_set_style_text_letter_space(this->temp_int_label_, 5, 0);

  this->temp_dec_label_ = lv_label_create(parent);
  lv_label_set_text(this->temp_dec_label_, "");
  lv_obj_set_style_text_color(this->temp_dec_label_, TEXT_COLOR, 0);
  lv_obj_add_flag(this->temp_dec_label_, LV_OBJ_FLAG_HIDDEN);

  this->temp_unit_label_ = lv_label_create(parent);
  lv_label_set_text(this->temp_unit_label_, "°C");
  lv_obj_set_style_text_color(this->temp_unit_label_, TEXT_COLOR, 0);

  // The target row: the "low · high" range label (a flex row keeps it
  // centered).
  this->target_row_ = lv_obj_create(parent);
  // No box: the default object style has a (white) background.
  lv_obj_remove_style_all(this->target_row_);
  lv_obj_set_size(this->target_row_, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_clear_flag(this->target_row_, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(this->target_row_, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_flex_flow(this->target_row_, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(this->target_row_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_align(this->target_row_, LV_ALIGN_CENTER, 0, TARGET_Y_OFFSET);

  this->target_label_ = lv_label_create(this->target_row_);
  lv_label_set_text(this->target_label_, "--");
  lv_obj_set_style_text_color(this->target_label_, TEXT_DIM_COLOR, 0);

  // --- mode + fan cards: filled rounded rectangles in the dial's bottom gap.
  // The mode card sits at the "−" position (left), the fan card at the "+"
  // position (right); render() re-centers the mode card while the fan card
  // is hidden.
  this->mode_card_ = this->create_card_(parent, &this->mode_card_label_);
  lv_obj_align(this->mode_card_, LV_ALIGN_CENTER, -MODE_CARD_X_OFFSET, CARD_Y_OFFSET);
  // The mode card's icon(s): a centered flex row of one or two icon labels
  // (heat_cool needs a label per glyph for the two-color pair; the 6 px
  // column gap separates them — visible only with two labels). render()
  // shows the row or the text label.
  this->mode_icon_row_ = lv_obj_create(this->mode_card_);
  lv_obj_remove_style_all(this->mode_icon_row_);
  lv_obj_set_size(this->mode_icon_row_, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_clear_flag(this->mode_icon_row_, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(this->mode_icon_row_, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_flex_flow(this->mode_icon_row_, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(this->mode_icon_row_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(this->mode_icon_row_, 6, 0);
  lv_obj_center(this->mode_icon_row_);
  lv_obj_add_flag(this->mode_icon_row_, LV_OBJ_FLAG_HIDDEN);
  this->mode_card_icon_ = lv_label_create(this->mode_icon_row_);
  this->mode_card_icon2_ = lv_label_create(this->mode_icon_row_);
  lv_label_set_text(this->mode_card_icon_, "");
  lv_label_set_text(this->mode_card_icon2_, "");
  this->fan_card_ = this->create_card_(parent, &this->fan_card_label_);
  lv_obj_set_size(this->fan_card_, FAN_CARD_WIDTH, CARD_HEIGHT);
  lv_obj_align(this->fan_card_, LV_ALIGN_CENTER, FAN_CARD_X_OFFSET, CARD_Y_OFFSET);
  // Fan card contents in a centered flex row: fan glyph + mode text (the
  // icon shows when the icon font is set; render() picks the glyph).
  this->fan_row_ = lv_obj_create(this->fan_card_);
  lv_obj_remove_style_all(this->fan_row_);
  lv_obj_set_size(this->fan_row_, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_clear_flag(this->fan_row_, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(this->fan_row_, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_flex_flow(this->fan_row_, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(this->fan_row_, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(this->fan_row_, 6, 0);
  lv_obj_center(this->fan_row_);
  this->fan_icon_ = lv_label_create(this->fan_row_);
  lv_label_set_text(this->fan_icon_, "");
  lv_obj_add_flag(this->fan_icon_, LV_OBJ_FLAG_HIDDEN);
  lv_obj_set_parent(this->fan_card_label_, this->fan_row_);
  // Hidden until the entity exposes fan modes (render() toggles this).
  lv_obj_add_flag(this->fan_card_, LV_OBJ_FLAG_HIDDEN);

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

void DialView::apply_chip_font(const font::Font *font) {
  this->font_chip_ = font;
  if (font != nullptr && this->mode_card_label_ != nullptr)
    lv_obj_set_style_text_font(this->mode_card_label_, font->get_lv_font(), 0);
  if (font != nullptr && this->fan_card_label_ != nullptr)
    lv_obj_set_style_text_font(this->fan_card_label_, font->get_lv_font(), 0);
  if (this->vm_ != nullptr)
    this->render(*this->vm_);
}

void DialView::apply_mode_icon_font(const font::Font *font) {
  this->font_mode_icon_ = font;
  if (font != nullptr && this->mode_card_icon_ != nullptr) {
    lv_obj_set_style_text_font(this->mode_card_icon_, font->get_lv_font(), 0);
    lv_obj_set_style_text_font(this->mode_card_icon2_, font->get_lv_font(), 0);
    lv_obj_set_style_text_font(this->fan_icon_, font->get_lv_font(), 0);
  }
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
  // The current-temperature pip sits on the ring wherever the current
  // temperature falls (hidden until the entity pushes one).
  this->place_ring_dot_(this->pip_current_, vm.current_valid(), vm.current_temperature());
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
    this->place_ring_dot_(this->handle_low_, low_valid, low);
    this->place_ring_dot_(this->handle_high_, high_valid, high);
    lv_obj_add_flag(this->handle_target_, LV_OBJ_FLAG_HIDDEN);
  } else {
    const bool valid = vm.temperature_valid();
    const float target = vm.displayed_setpoint(Control::TARGET);
    this->place_ring_dot_(this->handle_target_, valid, target);
    lv_obj_add_flag(this->handle_low_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(this->handle_high_, LV_OBJ_FLAG_HIDDEN);
    // The target handle's ring follows the zone the target belongs to (the
    // outline color too, so highlight/selection match the handle's zone).
    const lv_color_t ring = vm.mode() == "heat" ? RING_HEAT_COLOR
                             : vm.mode() == "cool" ? RING_COOL_COLOR
                             : lv_color_white();
    lv_obj_set_style_border_color(this->handle_target_, ring, 0);
    lv_obj_set_style_outline_color(this->handle_target_, ring, 0);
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
  // The mode card: colored Material 3 icon(s) when the icon font is set and
  // the mode has a mapping, the text label otherwise.
  const std::string mode = vm.displayed_mode();
  const auto icon =
      this->font_mode_icon_ != nullptr ? mode_icon_(mode) : std::pair<const char *, const char *>{nullptr, nullptr};
  if (icon.first != nullptr) {
    lv_label_set_text(this->mode_card_icon_, icon.first);
    if (icon.second != nullptr) {
      lv_label_set_text(this->mode_card_icon2_, icon.second);
      lv_obj_clear_flag(this->mode_card_icon2_, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(this->mode_card_icon2_, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_clear_flag(this->mode_icon_row_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(this->mode_card_label_, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_label_set_text(this->mode_card_label_, card_label_(mode).c_str());
    lv_obj_add_flag(this->mode_icon_row_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(this->mode_card_label_, LV_OBJ_FLAG_HIDDEN);
  }
  if (vm.fan_mode_enabled()) {
    lv_label_set_text(this->fan_card_label_, card_label_(vm.displayed_fan_mode()).c_str());
    // The fan card's Material 3 glyph (font_mode_icon): a fan, or the
    // fan_off variant while the fan mode is off.
    if (this->font_mode_icon_ != nullptr) {
      lv_label_set_text(this->fan_icon_, vm.displayed_fan_mode() == "off"
                                            ? "\uEC17"   // mode_fan_off
                                            : "\uF168");  // mode_fan
      lv_obj_clear_flag(this->fan_icon_, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_clear_flag(this->fan_card_, LV_OBJ_FLAG_HIDDEN);
    // Symmetric pair: mode at the "−" position, fan at the "+" position.
    lv_obj_align(this->mode_card_, LV_ALIGN_CENTER, -MODE_CARD_X_OFFSET, CARD_Y_OFFSET);
  } else {
    lv_obj_add_flag(this->fan_card_, LV_OBJ_FLAG_HIDDEN);
    // Center the mode card alone while the fan card is hidden.
    lv_obj_align(this->mode_card_, LV_ALIGN_CENTER, 0, CARD_Y_OFFSET);
  }

  // The current temperature: the integer part in the large font, the decimal
  // (point + digit, per the reference) in the smaller font (hidden while no
  // current temperature is known).
  if (vm.current_valid()) {
    this->format_(vm.current_temperature(), buf, sizeof(buf));
    char *dot = strchr(buf, '.');
    if (dot != nullptr)
      *dot = '\0';
    lv_label_set_text(this->temp_int_label_, buf);
    if (dot != nullptr) {
      char dec[TEXT_BUFFER_SIZE];
      snprintf(dec, sizeof(dec), ".%s", dot + 1);
      lv_label_set_text(this->temp_dec_label_, dec);
      lv_obj_clear_flag(this->temp_dec_label_, LV_OBJ_FLAG_HIDDEN);
    }
  } else {
    lv_label_set_text(this->temp_int_label_, "--");
    lv_obj_add_flag(this->temp_dec_label_, LV_OBJ_FLAG_HIDDEN);
  }
  this->layout_temp_();
  // The HVAC action, first letter capitalized (the reference shows "Idle").
  lv_label_set_text(this->action_label_,
                    vm.hvac_action().empty() ? "--" : capitalize_(vm.hvac_action()).c_str());

  this->render_focus_(vm);
}

void DialView::render_focus_(const ClimateViewModel &vm) const {
  lv_obj_t *objects[] = {
      this->mode_card_, this->fan_card_, this->handle_target_, this->handle_low_, this->handle_high_};
  for (lv_obj_t *obj : objects) {
    lv_obj_set_style_outline_width(obj, 0, 0);
    lv_obj_set_style_transform_width(obj, 0, 0);
    lv_obj_set_style_transform_height(obj, 0, 0);
  }
  // Cards rest at their resting surface/label tone; the selected card gets a
  // brighter fill and label below.
  lv_obj_set_style_bg_color(this->mode_card_, CARD_BG_COLOR, 0);
  lv_obj_set_style_bg_color(this->fan_card_, CARD_BG_COLOR, 0);
  // The mode card's icon is always tinted by the mode (heat red, cool blue,
  // heat_cool the red-flame + blue-snowflake pair); its text label rests at
  // the dim tone.
  const bool mode_icon_shown =
      this->font_mode_icon_ != nullptr && mode_icon_(vm.displayed_mode()).first != nullptr;
  const auto icon_colors = mode_icon_colors_(vm.displayed_mode());
  lv_obj_set_style_text_color(this->mode_card_label_, TEXT_DIM_COLOR, 0);
  lv_obj_set_style_text_color(this->mode_card_icon_, icon_colors.first, 0);
  lv_obj_set_style_text_color(this->mode_card_icon2_, icon_colors.second, 0);
  lv_obj_set_style_text_color(this->fan_card_label_, TEXT_DIM_COLOR, 0);
  lv_obj_set_style_text_color(this->fan_icon_, TEXT_DIM_COLOR, 0);

  lv_obj_t *focus_obj = nullptr;
  if (vm.control_active(vm.focus())) {
    switch (vm.focus()) {
      case Control::MODE:
        focus_obj = this->mode_card_;
        break;
      case Control::FAN:
        focus_obj = this->fan_card_;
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
    // A clear, distinct look versus the HIGHLIGHT outline: a white outline
    // plus a brighter card fill (cards) or a size pop (handles).
    lv_obj_set_style_outline_width(focus_obj, 3, 0);
    lv_obj_set_style_outline_opa(focus_obj, LV_OPA_COVER, 0);
    lv_obj_set_style_outline_pad(focus_obj, 3, 0);
    if (focus_obj == this->mode_card_ || focus_obj == this->fan_card_) {
      lv_obj_set_style_bg_color(focus_obj, CARD_BG_ACTIVE_COLOR, 0);
      // Selection feedback on the label tone only for text (the icon's zone
      // color is already bright; fill + outline carry it there).
      if (focus_obj == this->fan_card_) {
        lv_obj_set_style_text_color(this->fan_card_label_, TEXT_COLOR, 0);
        lv_obj_set_style_text_color(this->fan_icon_, TEXT_COLOR, 0);
      } else if (!mode_icon_shown)
        lv_obj_set_style_text_color(this->mode_card_label_, TEXT_COLOR, 0);
    } else {
      lv_obj_set_style_transform_width(focus_obj, HANDLE_SELECTED_GROW, 0);
      lv_obj_set_style_transform_height(focus_obj, HANDLE_SELECTED_GROW, 0);
    }
  } else if (vm.ui_state() == UiState::HIGHLIGHT) {
    if (focus_obj == this->mode_card_ || focus_obj == this->fan_card_) {
      lv_obj_set_style_outline_width(focus_obj, 2, 0);
      lv_obj_set_style_outline_opa(focus_obj, 160, 0);
      lv_obj_set_style_outline_pad(focus_obj, 2, 0);
    } else {
      // Handles read as small marks on the dark ring: a 2 px 63% outline is
      // nearly invisible there, so highlight them with a full-opacity ring
      // plus a first step of the size pop.
      lv_obj_set_style_outline_width(focus_obj, 3, 0);
      lv_obj_set_style_outline_opa(focus_obj, LV_OPA_COVER, 0);
      lv_obj_set_style_outline_pad(focus_obj, 2, 0);
      lv_obj_set_style_transform_width(focus_obj, HANDLE_HIGHLIGHT_GROW, 0);
      lv_obj_set_style_transform_height(focus_obj, HANDLE_HIGHLIGHT_GROW, 0);
    }
  }
}

// --- geometry ------------------------------------------------------------------------

lv_obj_t *DialView::create_card_(lv_obj_t *parent, lv_obj_t **label) {
  lv_obj_t *card = lv_button_create(parent);
  lv_obj_set_size(card, CARD_WIDTH, CARD_HEIGHT);
  lv_obj_set_style_radius(card, CARD_RADIUS, 0);
  // Filled card surface (a lighter tone than the panel background), no border,
  // and no theme shadow (the default gray shadow reads as a smudge on dark).
  lv_obj_set_style_bg_color(card, CARD_BG_COLOR, 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(card, 0, 0);
  lv_obj_set_style_shadow_width(card, 0, 0);
  lv_obj_set_style_outline_color(card, lv_color_white(), 0);
  *label = lv_label_create(card);
  lv_obj_center(*label);
  // Labels are centered in the card.
  lv_obj_set_style_text_align(*label, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_text(*label, "--");
  lv_obj_set_style_text_color(*label, TEXT_DIM_COLOR, 0);
  return card;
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

lv_obj_t *DialView::create_pip_(lv_obj_t *parent) {
  lv_obj_t *pip = lv_obj_create(parent);
  lv_obj_remove_style_all(pip);
  lv_obj_set_size(pip, PIP_SIZE, PIP_SIZE);
  lv_obj_set_style_radius(pip, LV_RADIUS_CIRCLE, 0);
  // Soft-edged dot: a radial gradient from an opaque core to fully
  // transparent at the pip's edge (percent coordinates: end circle centered
  // in the object, its edge at 50% - i.e. the pip's edge; the area outside
  // the end circle pads transparent, inside the core radius stays opaque).
  // lv_grad_radial_init's end radius is the distance from the end center
  // (center_x, center_y) to (to_x, to_y) - passing the center twice gives a
  // zero radius and trips LVGL's assert (crash-loop on the render pass).
  static lv_grad_dsc_t grad;
  lv_grad_radial_init(&grad, LV_GRAD_CENTER, LV_GRAD_CENTER, lv_pct(100), LV_GRAD_CENTER, LV_GRAD_EXTEND_PAD);
  lv_grad_radial_set_focal(&grad, LV_GRAD_CENTER, LV_GRAD_CENTER, PIP_CORE_RADIUS);
  lv_grad_init_stops(&grad, PIP_STOP_COLORS, PIP_STOP_OPAS, PIP_STOP_FRACS, 2);
  lv_obj_set_style_bg_grad(pip, &grad, 0);
  lv_obj_set_style_bg_opa(pip, LV_OPA_COVER, 0);
  lv_obj_clear_flag(pip, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(pip, LV_OBJ_FLAG_HIDDEN);
  return pip;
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

void DialView::place_ring_dot_(lv_obj_t *dot, bool visible, float temp) const {
  if (!visible) {
    lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  lv_obj_clear_flag(dot, LV_OBJ_FLAG_HIDDEN);
  const float rad = this->angle_for_(temp) * PI / 180.0f;
  // Aligned to the widget center (the dial is centered in the widget);
  // LV_ALIGN_CENTER offsets the object's center, so no half-size correction.
  const int32_t x = static_cast<int32_t>(lroundf(RING_RADIUS * cosf(rad)));
  const int32_t y = static_cast<int32_t>(lroundf(RING_RADIUS * sinf(rad)));
  lv_obj_align(dot, LV_ALIGN_CENTER, x, y);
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
