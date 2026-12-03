#include "dial_view.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numbers>
#include <utility>

#include "esphome/core/log.h"

#include "lvgl_compat.h"

namespace esphome::climate_display {

namespace {

constexpr const char *TAG = "climate_display.dial";

/// Size of the scratch buffers used to format label text.
constexpr size_t TEXT_BUFFER_SIZE = 24;

// Dial angles; all pixel dimensions live in the geometry (dial_geometry.h).
// The dial is a 270-degree arc with the gap at the bottom: 135 deg is
// bottom-left, 270 deg is the top, 405 deg (=45) bottom-right. LVGL angles
// are 0 deg at 3 o'clock, increasing clockwise.
constexpr float DIAL_START_ANGLE = 135.0f;
constexpr float DIAL_SWEEP = 270.0f;

// Push-driven setpoint moves glide the handle and its zone-arc endpoint
// along the ring; encoder-driven moves stay instant snaps (the knob tracks
// its handle 1:1). Short enough that the next HA push (round trips are
// ~1 s apart) retargets cleanly, long enough to read as motion. The glide
// tweens a fixed-point temperature (one decimal - the display precision),
// so handle and arc cannot drift out of sync with each other. The lv_anim
// API used here is identical on the supported LVGL line (9.5/9.6) and the
// anim system is core (always compiled), so no lvgl_compat.h branch.
constexpr uint32_t SETPOINT_GLIDE_MS = 250;
constexpr float TEMP_FIXED_SCALE = 10.0f;

// Colors from the reference screenshot (fixed, not theme-derived): a dark
// background and a darker track, a red heat-zone arc (dial start .. low
// setpoint), a blue cool-zone arc (high setpoint .. dial end), light text.
const lv_color_t BG_COLOR = lv_color_make(0x16, 0x16, 0x16);
const lv_color_t TRACK_COLOR = lv_color_make(0x0F, 0x0F, 0x0F);
const lv_color_t HEAT_COLOR = lv_color_make(0x88, 0x3F, 0x35);
const lv_color_t COOL_COLOR = lv_color_make(0x09, 0x56, 0x77);
/// The dry-mode glow tint (a muted amber; DRY_COLOR is for the sun icon).
const lv_color_t DRY_GLOW_COLOR = lv_color_make(0x7A, 0x58, 0x1E);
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

/// The glow's stacked band opacities: the widths are geometry
/// (geom_.glow_band_width), the opacities are not a pixel dimension so they
/// live here. Each stays >= ~16 because the RGB565 blend rounds smaller steps
/// away (troubleshooting/glow-bands-invisible-low-opa.md), and stacked bands
/// beat a true full-panel radial gradient because that trips the task
/// watchdog (troubleshooting/full-panel-radial-gradient-watchdog.md).
const lv_opa_t GLOW_BAND_OPAS[DialGeometry::GLOW_BAND_COUNT] = {18, 24, 30, 36, 42, 48, 54, 60};

/// First letter capitalized for display (the reference shows "Idle"); the
/// view model keeps the raw value HA pushed.
std::string capitalize_(const std::string &text) {
  if (text.empty() || !islower(static_cast<unsigned char>(text[0])))
    return text;
  std::string out = text;
  out[0] = static_cast<char>(toupper(static_cast<unsigned char>(text[0])));
  return out;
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

/// The glow tints, indexed by GlowTint (NONE excluded; the cue table's
/// glow field is a GlowTint, view_model.h).
const lv_color_t GLOW_TINTS[] = {HEAT_COLOR, COOL_COLOR, DRY_GLOW_COLOR};

/// How each HVAC mode reads on the dial: the mode card's Material 3 icon
/// (UTF-8 codepoints - any full Material Symbols font carries these glyphs;
/// a mode without an icon falls back to its text label, and heat_cool's
/// two-color pair - red flame, blue snowflake - needs a label per glyph),
/// the icons' tints (the setpoint handle rings' colors, dim for off, the
/// sun's yellow for dry, neutral for the remaining non-zone modes), and the
/// target handle's ring/outline/dot tint (the zone the setpoint belongs to).
/// One row per mode: the icon, icon-color and ring mappings used to be
/// three parallel per-mode switch-chains that could drift apart exactly
/// like the action->cue table did (AGENTS.md section 4).
struct ModeStyle {
  const char *icon1;       ///< nullptr: the card shows its text label
  const char *icon2;       ///< second glyph, only for heat_cool's pair
  lv_color_t icon1_color;
  lv_color_t icon2_color;
  lv_color_t ring;         ///< target handle ring color (single-setpoint modes)
};

const ModeStyle &mode_style_(const std::string &mode) {
  static const ModeStyle FALLBACK{nullptr, nullptr, TEXT_COLOR, TEXT_COLOR, lv_color_white()};
  static const struct {
    const char *mode;
    ModeStyle style;
  } STYLES[] = {
      {"off", {"\uF8C7", nullptr, TEXT_DIM_COLOR, TEXT_DIM_COLOR, lv_color_white()}},  // power_settings_new
      {"heat", {"\uEF55", nullptr, RING_HEAT_COLOR, RING_HEAT_COLOR, RING_HEAT_COLOR}},  // local_fire_department
      {"cool", {"\uEB3B", nullptr, RING_COOL_COLOR, RING_COOL_COLOR, RING_COOL_COLOR}},  // ac_unit
      {"heat_cool", {"\uEF55", "\uEB3B", RING_HEAT_COLOR, RING_COOL_COLOR, lv_color_white()}},
      {"auto", {"\uEC20", nullptr, TEXT_COLOR, TEXT_COLOR, lv_color_white()}},  // auto_mode (M3 sparkle-circle)
      {"fan_only", {"\uEFD8", nullptr, TEXT_COLOR, TEXT_COLOR, lv_color_white()}},  // air
      {"dry", {"\uE430", nullptr, DRY_COLOR, DRY_COLOR, lv_color_white()}},         // wb_sunny
  };
  for (const auto &entry : STYLES)
    if (mode == entry.mode)
      return entry.style;
  return FALLBACK;
}

/// The fan card's Material 3 icon by fan mode: the fan-off glyph while the
/// fan mode is off, a neutral fan glyph for any other mode. Same
/// one-table-per-presentation rule as the mode styles above.
const char *fan_glyph_(const std::string &mode) {
  static const struct {
    const char *mode;
    const char *glyph;
  } GLYPHS[] = {
      {"off", "\uEC17"},  // mode_fan_off
  };
  for (const auto &entry : GLYPHS)
    if (mode == entry.mode)
      return entry.glyph;
  return "\uF168";  // mode_fan
}

}  // namespace

void DialView::attach(lv_obj_t *parent) {
  this->parent_ = parent;
  // The widget builds and paints its own look: drop the LVGL default-theme
  // styles (light bg, 1 px border, padding) so no light border or gap shows
  // along its edges.
  lv_obj_remove_style_all(parent);
  set_scrollable(parent, false);

  // Fixed dark background (the reference look; the widget fills its page).
  lv_obj_set_style_bg_color(parent, BG_COLOR, 0);
  lv_obj_set_style_bg_opa(parent, LV_OPA_COVER, 0);

  // --- state background (first child: draws behind everything) ------------------
  // Panel fill, glow vignette and dial track are baked per action tint and
  // shown through one canvas: live bands would be re-drawn by every partial
  // refresh (their boxes intersect any dirty rect) and 480 px circle masks
  // are the SW renderer's most expensive primitive on this board
  // (troubleshooting/full-panel-radial-gradient-watchdog.md). Only the plain
  // variant bakes here - it is the base every session shows, so it is
  // guaranteed before any PSRAM-tight glow bake can fail; the glow variants
  // bake lazily in render_background_.
  // NB: this bake's cost lands before the mock/screenshot timers are created,
  // and a fixed-delay capture point shifts one mock tick when attach's cost
  // changes - see troubleshooting/screenshot-capture-mock-tick-skew.md.
  this->bg_canvas_ = lv_canvas_create(parent);
  set_clickable(this->bg_canvas_, false);
  set_scrollable(this->bg_canvas_, false);
  // Eagerly baking all four variants would cost 4 x 460,800 B of PSRAM;
  // a typical session needs ~2 live.
  this->bake_background_(0);

  // The width/height styles are applied by codegen after set_obj(), so the
  // box only resolves at the first layout. Size changes are recorded and
  // rebuilt from the housekeeping poll once settled - a rebuild run
  // synchronously in the event re-enters layout and crash-looped the boot
  // (troubleshooting/resize-rebuild-inside-layout-crash.md).
  lv_obj_add_event_cb(parent, &DialView::on_size_changed_, LV_EVENT_SIZE_CHANGED, this);

  // --- heat-zone arc + cool-zone arc (on top of the baked track) ---------------
  // The colored zone arcs are drawn over the baked track (render() sets their
  // spans). The comfort band between the setpoints shows the dark track.
  this->heat_arc_ = this->create_zone_arc_(HEAT_COLOR);
  this->cool_arc_ = this->create_zone_arc_(COOL_COLOR);

  // --- current-temperature pip (created after the zone arcs so it draws on
  // top of them, before the setpoint handles so they draw on top of it) -----
  this->pip_current_ = this->create_pip_(parent);

  // --- setpoint handles (children of the widget, after the zone arcs so they
  // draw on top of the arcs; positioned on the ring) ------------------------------
  // White fill with a colored ring: heat-side handles red, the cool-side
  // handle blue. The target handle's ring follows the mode (render()). Each
  // handle carries a hidden colored center dot (render_focus_ shows it while
  // its control is focused).
  this->handle_target_ = this->create_handle_(RING_HEAT_COLOR, &this->handle_dot_target_);
  this->handle_low_ = this->create_handle_(RING_HEAT_COLOR, &this->handle_dot_low_);
  this->handle_high_ = this->create_handle_(RING_COOL_COLOR, &this->handle_dot_high_);

  // --- center stack ---------------------------------------------------------------
  // The HVAC action, above the current temperature:
  this->action_label_ = lv_label_create(parent);
  lv_label_set_text(this->action_label_, "--");
  lv_obj_set_style_text_color(this->action_label_, TEXT_COLOR, 0);
  lv_obj_align(this->action_label_, LV_ALIGN_CENTER, 0, this->action_y_());

  // The current temperature: large digits, with the °C unit (ink top at the
  // digits' ink top) and the smaller decimal digit (ink bottom at the digits'
  // ink bottom) stacked in a right-hand column. layout_temp_() centers the
  // group (its widths follow the text).
  this->temp_int_label_ = lv_label_create(parent);
  lv_label_set_text(this->temp_int_label_, "--");
  lv_obj_set_style_text_color(this->temp_int_label_, TEXT_COLOR, 0);
  // The reference's digits sit looser than Montserrat's natural tracking;
  // widen the inter-digit gap to match.
  lv_obj_set_style_text_letter_space(this->temp_int_label_, this->geom_.digit_letter_space, 0);

  this->temp_dec_label_ = lv_label_create(parent);
  lv_label_set_text(this->temp_dec_label_, "");
  lv_obj_set_style_text_color(this->temp_dec_label_, TEXT_COLOR, 0);
  set_hidden(this->temp_dec_label_, true);

  this->temp_unit_label_ = lv_label_create(parent);
  lv_label_set_text(this->temp_unit_label_, "°C");
  lv_obj_set_style_text_color(this->temp_unit_label_, TEXT_COLOR, 0);

  // The target row: the "low · high" range label (a flex row keeps it
  // centered).
  this->target_row_ = this->create_flex_row_(parent);
  lv_obj_align(this->target_row_, LV_ALIGN_CENTER, 0, this->target_y_());

  this->target_label_ = lv_label_create(this->target_row_);
  lv_label_set_text(this->target_label_, "--");
  lv_obj_set_style_text_color(this->target_label_, TEXT_DIM_COLOR, 0);

  // --- mode + fan cards: filled rounded rectangles in the dial's bottom gap.
  // The mode card sits at the "−" position (left), the fan card at the "+"
  // position (right); render() re-centers the mode card while the fan card
  // is hidden.
  this->mode_card_ = this->create_card_(parent, &this->mode_card_label_);
  lv_obj_align(this->mode_card_, LV_ALIGN_CENTER, -this->geom_.mode_card_x, this->geom_.card_y);
  // The mode card's icon(s): a centered flex row of one or two icon labels
  // (heat_cool needs a label per glyph for the two-color pair; the 6 px
  // column gap separates them — visible only with two labels). render()
  // shows the row or the text label.
  this->mode_icon_row_ = this->create_flex_row_(this->mode_card_);
  lv_obj_set_style_pad_column(this->mode_icon_row_, this->geom_.card_pad_column, 0);
  lv_obj_center(this->mode_icon_row_);
  set_hidden(this->mode_icon_row_, true);
  this->mode_card_icon_ = lv_label_create(this->mode_icon_row_);
  this->mode_card_icon2_ = lv_label_create(this->mode_icon_row_);
  lv_label_set_text(this->mode_card_icon_, "");
  lv_label_set_text(this->mode_card_icon2_, "");
  this->fan_card_ = this->create_card_(parent, &this->fan_card_label_);
  lv_obj_set_size(this->fan_card_, this->geom_.fan_card_w, this->geom_.card_h);
  lv_obj_align(this->fan_card_, LV_ALIGN_CENTER, this->geom_.fan_card_x, this->geom_.card_y);
  // Fan card contents in a centered flex row: fan glyph + mode text (the
  // icon shows when the icon font is set; render() picks the glyph).
  this->fan_row_ = this->create_flex_row_(this->fan_card_);
  lv_obj_set_style_pad_column(this->fan_row_, this->geom_.card_pad_column, 0);
  lv_obj_center(this->fan_row_);
  this->fan_icon_ = lv_label_create(this->fan_row_);
  lv_label_set_text(this->fan_icon_, "");
  set_hidden(this->fan_icon_, true);
  lv_obj_set_parent(this->fan_card_label_, this->fan_row_);
  // Hidden until the entity exposes fan modes (render() toggles this).
  set_hidden(this->fan_card_, true);

  // --- offline pill ----------------------------------------------------------------
  this->offline_pill_ = lv_obj_create(parent);
  lv_obj_set_size(this->offline_pill_, LV_SIZE_CONTENT, this->pill_h_());
  lv_obj_align(this->offline_pill_, LV_ALIGN_TOP_MID, 0, this->geom_.pill_top_y);
  lv_obj_set_style_radius(this->offline_pill_, this->pill_h_() / 2, 0);
  lv_obj_set_style_bg_color(this->offline_pill_, lv_palette_main(LV_PALETTE_RED), 0);
  lv_obj_set_style_pad_all(this->offline_pill_, this->geom_.pill_pad, 0);
  set_scrollable(this->offline_pill_, false);
  set_clickable(this->offline_pill_, false);
  lv_obj_t *offline_text = lv_label_create(this->offline_pill_);
  lv_obj_center(offline_text);
  lv_label_set_text(offline_text, "HA offline");
  lv_obj_set_style_text_color(offline_text, lv_color_white(), 0);
  set_hidden(this->offline_pill_, true);

  // Initial placement of the temperature group ("--" state).
  this->layout_temp_();
}

void DialView::set_rotation(float degrees) {
  // Pre-rotates the widget in the framebuffer to cancel a glass seated a
  // few degrees off in its bezel (troubleshooting/display-appears-rotated.md).
  // LVGL's rotation style takes signed 0.1-degree units (3600 = a full turn),
  // clockwise positive - the same convention as the dial placement math -
  // and applies to the object's whole subtree: LVGL stages the subtree in a
  // layer clipped to the refresh area and composites it rotated, so partial
  // refreshes stay area-proportional. The pivot style defaults to the
  // object's top-left corner, so it is pinned to the center; as percents,
  // apply_box_'s re-seeds keep it centered.
  const int32_t tenths = static_cast<int32_t>(std::lround(degrees * 10.0f));
  lv_obj_set_style_transform_rotation(this->parent_, tenths, 0);
  lv_obj_set_style_transform_pivot_x(this->parent_, lv_pct(50), 0);
  lv_obj_set_style_transform_pivot_y(this->parent_, lv_pct(50), 0);
}

// --- background baking -----------------------------------------------------------------

void DialView::bake_background_(int variant) {
  // Variant index = glow tint index + 1; variant 0 is the plain (unglowed)
  // panel. Draw bufs come from PSRAM on large panels; on allocation failure
  // log and leave the slot null - the canvas is only repointed after a
  // successful bake, so a failed bake can never leave the panel on a
  // half-baked or unintended variant.
  lv_draw_buf_t *buf =
      lv_draw_buf_create(this->geom_.panel_w, this->geom_.panel_h, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
  if (buf == nullptr) {
    ESP_LOGE(TAG, "background bake failed: no PSRAM for variant %d (%d bytes needed)", variant,
             static_cast<int>(this->geom_.panel_w * this->geom_.panel_h * 2));
    return;
  }
  this->bg_bufs_[variant] = buf;

  // Draw the panel into it through a layer bound to the canvas:
  // fill -> glow bands -> dark dial track (the zone arcs/handles/labels stay
  // live objects drawn on top of the canvas).
  lv_canvas_set_draw_buf(this->bg_canvas_, buf);
  lv_layer_t layer;
  lv_canvas_init_layer(this->bg_canvas_, &layer);

  lv_area_t whole = {0, 0, this->geom_.panel_w - 1, this->geom_.panel_h - 1};
  lv_draw_rect_dsc_t bg;
  lv_draw_rect_dsc_init(&bg);
  bg.bg_color = BG_COLOR;
  bg.bg_opa = LV_OPA_COVER;
  lv_draw_rect(&layer, &bg, &whole);

  lv_draw_arc_dsc_t arc;
  lv_draw_arc_dsc_init(&arc);
  arc.center.x = this->geom_.panel_w / 2;
  arc.center.y = this->geom_.panel_h / 2;
  arc.start_angle = 0;
  arc.end_angle = 360;  // full circle
  arc.rounded = false;
  if (variant > 0) {  // variant 0: plain, no glow bands
    arc.color = GLOW_TINTS[variant - 1];
    for (int i = 0; i < DialGeometry::GLOW_BAND_COUNT; i++) {
      arc.radius = this->geom_.glow_outer;
      arc.width = this->geom_.glow_band_width[i];
      arc.opa = GLOW_BAND_OPAS[i];
      lv_draw_arc(&layer, &arc);
    }
  }
  // The dark track (baked: it never changes).
  arc.color = TRACK_COLOR;
  arc.opa = LV_OPA_COVER;
  arc.radius = this->geom_.dial_size / 2;
  arc.width = this->geom_.ring_width;
  arc.start_angle = DIAL_START_ANGLE;
  arc.end_angle = DIAL_START_ANGLE + DIAL_SWEEP;
  arc.rounded = true;
  lv_draw_arc(&layer, &arc);

  lv_canvas_finish_layer(this->bg_canvas_, &layer);

  if (this->bg_canvas_stale_buf_ != nullptr) {
    // The canvas now points at the fresh buf: a buf kept alive by
    // apply_box_ because a re-bake failed while the canvas displayed it
    // (troubleshooting/canvas-drawbuf-freed-before-repoint.md) is now
    // unreachable — free it, after the re-point, never before.
    lv_draw_buf_destroy(this->bg_canvas_stale_buf_);
    this->bg_canvas_stale_buf_ = nullptr;
  }
}

// --- geometry correction on a resolved box ----------------------------------------

void DialView::on_size_changed_(lv_event_t *event) {
  // Record only: this event fires inside a still-running layout pass, and
  // boot passes report transient sizes. The rebuild waits for
  // poll_pending_box.
  auto *self = static_cast<DialView *>(lv_event_get_user_data(event));
  auto *parent = static_cast<lv_obj_t *>(lv_event_get_target(event));
  const int32_t w = lv_obj_get_width(parent), h = lv_obj_get_height(parent);
  if (w > 0 && h > 0) {
    self->pending_w_ = w;
    self->pending_h_ = h;
  }
}

void DialView::poll_pending_box() {
  if (this->pending_w_ <= 0 || this->pending_h_ <= 0) {
    this->checked_w_ = this->checked_h_ = 0;
    return;
  }
  // Require one stable poll (housekeeping ticks at 100 ms, while boot layout
  // transients change within microseconds): act on the settled box only.
  if (this->pending_w_ == this->checked_w_ && this->pending_h_ == this->checked_h_)
    this->apply_box_(this->pending_w_, this->pending_h_);
  this->checked_w_ = this->pending_w_;
  this->checked_h_ = this->pending_h_;
}

void DialView::apply_box_(int32_t w, int32_t h) {
  // LVGL reports 0 until the box resolves; and when the resolved box equals
  // the build-time seed (the full-page case) this is a no-op - no re-bake,
  // no re-render.
  if (w <= 0 || h <= 0)
    return;
  if (w == this->geom_.panel_w && h == this->geom_.panel_h)
    return;
  ESP_LOGI(TAG, "dial rescaled to the widget box %dx%d (seeded for %d px)", static_cast<int>(w),
           static_cast<int>(h), static_cast<int>(this->geom_.base));

  const int shown_glow = this->drawn_glow_;
  this->geom_ = DialGeometry::from_box(w, h);

  // Geometry-dependent object sizes and styles. LVGL re-aligns aligned
  // children on its own, but the offsets themselves are geometry-derived
  // and must be re-applied.
  for (lv_obj_t *arc : {this->heat_arc_, this->cool_arc_}) {
    lv_obj_set_size(arc, this->geom_.dial_size, this->geom_.dial_size);
    lv_obj_set_style_arc_width(arc, this->geom_.ring_width, LV_PART_INDICATOR);
  }
  for (lv_obj_t *handle : {this->handle_target_, this->handle_low_, this->handle_high_}) {
    lv_obj_set_size(handle, this->geom_.handle_size, this->geom_.handle_size);
    lv_obj_set_style_border_width(handle, this->geom_.handle_ring_width, 0);
  }
  for (lv_obj_t *dot : {this->handle_dot_target_, this->handle_dot_low_, this->handle_dot_high_})
    lv_obj_set_size(dot, this->geom_.handle_dot_size, this->geom_.handle_dot_size);
  lv_obj_set_size(this->pip_current_, this->geom_.pip_size, this->geom_.pip_size);
  // The pip gradient is a member descriptor the style points at: refit the
  // focal radius in place and re-set the style (cheap, cache-safe).
  lv_grad_radial_set_focal(&this->pip_grad_, LV_GRAD_CENTER, LV_GRAD_CENTER, this->geom_.pip_core_radius);
  lv_obj_set_style_bg_grad(this->pip_current_, &this->pip_grad_, 0);

  lv_obj_set_style_text_letter_space(this->temp_int_label_, this->geom_.digit_letter_space, 0);
  this->relayout_stack_();  // action/target/pill placement is font-metric-derived
  // The first corrective rebuild needs that pass twice - see stack_placed_.
  const bool first_box = !this->stack_placed_;

  lv_obj_set_size(this->mode_card_, this->geom_.card_w, this->geom_.card_h);
  lv_obj_set_style_radius(this->mode_card_, this->geom_.card_radius, 0);
  lv_obj_set_size(this->fan_card_, this->geom_.fan_card_w, this->geom_.card_h);
  lv_obj_set_style_radius(this->fan_card_, this->geom_.card_radius, 0);
  lv_obj_set_style_pad_column(this->mode_icon_row_, this->geom_.card_pad_column, 0);
  lv_obj_set_style_pad_column(this->fan_row_, this->geom_.card_pad_column, 0);
  const int32_t mode_x = this->drawn_fan_enabled_ ? -this->geom_.mode_card_x : 0;
  lv_obj_align(this->mode_card_, LV_ALIGN_CENTER, mode_x, this->geom_.card_y);
  lv_obj_align(this->fan_card_, LV_ALIGN_CENTER, this->geom_.fan_card_x, this->geom_.card_y);

  lv_obj_set_style_pad_all(this->offline_pill_, this->geom_.pill_pad, 0);
  lv_obj_align(this->offline_pill_, LV_ALIGN_TOP_MID, 0, this->geom_.pill_top_y);

  // Re-bake the background for the new box. The old draw bufs may only be
  // freed once the canvas points at a new one: lv_canvas_set_draw_buf
  // drops the image-cache entry of the src it replaces by resolving that
  // src's type, so freeing the buffer the canvas still points at first is
  // a use-after-free read (troubleshooting/canvas-drawbuf-freed-before-
  // repoint.md). Stash the old, bake the new (each set_draw_buf then drops
  // a still-live src), then free the stash — except when no re-bake of
  // the displayed variant succeeded (PSRAM): the canvas is still on that
  // old buf then, and every refresh would read freed pixels, so it stays
  // alive in bg_canvas_stale_buf_ (the documented degradation to the
  // previous background) until a later bake re-points the canvas and frees
  // it.
  lv_draw_buf_t *old_bufs[BG_VARIANT_COUNT];
  for (int i = 0; i < BG_VARIANT_COUNT; i++) {
    old_bufs[i] = this->bg_bufs_[i];
    this->bg_bufs_[i] = nullptr;
  }
  this->bake_background_(0);
  if (shown_glow >= 0)
    this->bake_background_(shown_glow + 1);
  // The variant the canvas points at before this re-bake (plain, unless a
  // glow tint is shown; -2 has never shown anything, but attach's plain
  // bake may well have pointed the canvas).
  const int shown_variant = shown_glow >= 0 ? shown_glow + 1 : 0;
  // Each successful bake re-points the canvas to a fresh buf; only when
  // neither did can an old buf still be the canvas's src.
  const bool repointed = this->bg_bufs_[0] != nullptr || this->bg_bufs_[shown_variant] != nullptr;
  for (int i = 0; i < BG_VARIANT_COUNT; i++) {
    if (old_bufs[i] == nullptr)
      continue;
    if (!repointed && i == shown_variant) {
      this->bg_canvas_stale_buf_ = old_bufs[i];
      continue;
    }
    lv_draw_buf_destroy(old_bufs[i]);
  }
  if (this->bg_bufs_[shown_variant] == nullptr) {
    // The displayed variant has no fresh buf (the bake failed - PSRAM):
    // the canvas is on the plain variant or on the kept-alive stale one;
    // GLOW_BAKE_FAILED is unreachable by any GlowTint value, so
    // render_background_ treats the next render as a tint change and
    // retries the bake.
    this->drawn_glow_ = GLOW_BAKE_FAILED;
  }

  // The gating caches gate values that geometry feeds (ring radii, outline
  // widths/pads, arc spans on the resized arcs): reset them so the render
  // below rewrites those objects.
  for (RingDotState &cache : this->ring_dots_)
    cache = RingDotState{};
  this->drawn_arc_lo_ = this->drawn_arc_hi_ = -8;
  this->focus_drawn_ = false;

  // The center-stack placement above ran against measurements taken before
  // this rebuild's size writes went through a layout pass, so on the very
  // first corrective rebuild the numbers land off - place the stack once more
  // now that the box holds. A later rescale places from an already-settled
  // box, so it needs only the single pass above.
  if (first_box) {
    this->stack_placed_ = true;
    this->relayout_stack_();
  }
  this->re_render_();
}

// --- center-stack fonts -------------------------------------------------------------

// get_lv_font() exists under USE_LVGL_FONT, which the widget registers
// through its LVGL "font" use. (The font::Font* convenience overload in
// lvgl_esphome.h lives in namespace esphome::lvgl and is not visible here.)
void DialView::apply_font_(const font::Font *font, const font::Font **slot, lv_obj_t *label) {
  *slot = font;
  if (font != nullptr && label != nullptr)
    lv_obj_set_style_text_font(label, font->get_lv_font(), 0);
}

void DialView::apply_font(const font::Font *font) {
  this->apply_font_(font, &this->font_large_, this->temp_int_label_);
  this->relayout_stack_();  // the digits' ink metrics feed the derived offsets
  this->re_render_();
}

void DialView::apply_decimal_font(const font::Font *font) {
  this->apply_font_(font, &this->font_decimal_, this->temp_dec_label_);
  this->re_render_();
}

void DialView::apply_unit_font(const font::Font *font) {
  this->apply_font_(font, &this->font_unit_, this->temp_unit_label_);
  this->re_render_();
}

void DialView::apply_text_font(const font::Font *font) {
  this->apply_font_(font, &this->font_text_, this->action_label_);
  this->apply_font_(font, &this->font_text_, this->target_label_);
  this->relayout_stack_();  // the cap/digit ink metrics feed the derived offsets
  this->re_render_();
}

void DialView::apply_chip_font(const font::Font *font) {
  this->apply_font_(font, &this->font_chip_, this->mode_card_label_);
  this->apply_font_(font, &this->font_chip_, this->fan_card_label_);
  this->re_render_();
}

void DialView::apply_mode_icon_font(const font::Font *font) {
  this->apply_font_(font, &this->font_mode_icon_, this->mode_card_icon_);
  this->apply_font_(font, &this->font_mode_icon_, this->mode_card_icon2_);
  this->apply_font_(font, &this->font_mode_icon_, this->fan_icon_);
  this->re_render_();
}

void DialView::set_offline(bool offline) {
  if (this->offline_pill_ == nullptr)
    return;
  set_hidden(this->offline_pill_, !offline);
}

// --- rendering --------------------------------------------------------------------
// render() dispatches to one section per object group. Each section owns the
// gating caches for the objects it writes (the sole-writer invariant that
// keeps a cached object from desyncing - see the place_ring_dot_ note
// below), so the cache fields in the header are grouped by section.

void DialView::render(const ClimateViewModel &vm) {
  this->vm_ = &vm;
  // displayed_mode() returns by value and several sections need it: compute
  // once, pass down.
  const std::string mode = vm.displayed_mode();
  // Glide frames rewrite the zone arcs outside render(): they re-apply the
  // last rendered mode (any mode change goes through a render itself).
  this->cur_mode_ = mode;
  this->render_background_(vm);
  this->render_zones_(vm, mode);
  this->render_target_row_(vm);
  this->render_cards_(vm, mode);
  this->render_temperature_(vm);
  this->render_action_(vm);
  this->render_focus_if_changed_(vm, mode);
}

void DialView::render_background_(const ClimateViewModel &vm) {
  // The state background: swap the pre-baked panel when the action's tint
  // changes. The canvas is never hidden: the dial track lives in the bake,
  // so idle/off use the plain variant. The glow comes from the shared
  // action->cue table (view_model.h), same as the ambient LED cue; the
  // GlowTint value is the variant index minus one (NONE -> the plain
  // variant 0).
  const int glow = static_cast<int>(cue_for_action(vm.hvac_action()).glow);
  if (glow == this->drawn_glow_)
    return;
  const int variant = glow + 1;
  // Glow variants bake on first use; the bake repoints the canvas and fills
  // it in one synchronous pass, so no refresh can see a half-drawn variant.
  if (this->bg_bufs_[variant] == nullptr)
    this->bake_background_(variant);
  // Accept the new tint only when a buffer exists: a failed bake keeps
  // drawn_glow_, so the next render retries.
  if (this->bg_bufs_[variant] == nullptr)
    return;
  this->drawn_glow_ = glow;
  lv_canvas_set_draw_buf(this->bg_canvas_, this->bg_bufs_[variant]);
}

void DialView::render_zones_(const ClimateViewModel &vm, const std::string &mode) {
  // The current-temperature pip sits on the ring wherever the current
  // temperature falls (hidden until the entity pushes one).
  this->place_ring_dot_(RING_DOT_PIP, this->pip_current_, vm.current_valid(), vm.current_temperature());
  // The setpoint handles follow the mode: heat/cool carry the single target
  // handle, heat_cool the low/high pair, and the setpoint-less modes show no
  // handle at all (the handles' zone arcs follow in write_zone_arcs_).
  const bool heat_cool = vm.heat_cool();
  if (heat_cool) {
    const bool low_valid = vm.target_low_valid();
    const bool high_valid = vm.target_high_valid();
    this->place_ring_dot_(RING_DOT_LOW, this->handle_low_, low_valid, vm.displayed_setpoint(Control::LOW));
    this->place_ring_dot_(RING_DOT_HIGH, this->handle_high_, high_valid, vm.displayed_setpoint(Control::HIGH));
    this->place_ring_dot_(RING_DOT_TARGET, this->handle_target_, false, 0.0f);
  } else {
    // Only heat/cool carry a single setpoint (HA: auto/dry/fan_only/off have
    // no target temperature), so the handle and its zone arc stay hidden in
    // the other modes.
    const bool valid = vm.temperature_valid() && vm.single_setpoint_mode();
    this->place_ring_dot_(RING_DOT_TARGET, this->handle_target_, valid,
                          vm.displayed_setpoint(Control::TARGET));
    this->place_ring_dot_(RING_DOT_LOW, this->handle_low_, false, 0.0f);
    this->place_ring_dot_(RING_DOT_HIGH, this->handle_high_, false, 0.0f);
    // The target handle's ring follows the zone the target belongs to (the
    // outline color too, so highlight/selection match the handle's zone);
    // the tint comes from the per-mode style table.
    if (mode != this->drawn_ring_mode_) {
      this->drawn_ring_mode_ = mode;
      const lv_color_t ring = mode_style_(mode).ring;
      lv_obj_set_style_border_color(this->handle_target_, ring, 0);
      lv_obj_set_style_outline_color(this->handle_target_, ring, 0);
      // The center dot carries the same zone tint as the ring.
      lv_obj_set_style_bg_color(this->handle_dot_target_, ring, 0);
    }
  }
  this->write_zone_arcs_(vm, mode);
}

void DialView::write_zone_arcs_(const ClimateViewModel &vm, const std::string &mode) {
  // The colored zone arcs follow the mode: in heat only the heat zone
  // (dial start .. setpoint), in cool only the cool zone (setpoint .. dial
  // end), in heat_cool both (the dark track between the setpoints is the
  // comfort band). Other modes show the plain dark track. Endpoints read
  // the ring's *drawn* temperatures, so a gliding handle and its arc
  // endpoint sweep together.
  const bool heat_cool = vm.heat_cool();
  float heat_end = DIAL_START_ANGLE;
  float cool_start = DIAL_START_ANGLE + DIAL_SWEEP;
  if (heat_cool) {
    if (vm.target_low_valid())
      heat_end = this->angle_for_(
          this->ring_draw_temp_(RING_DOT_LOW, vm.displayed_setpoint(Control::LOW)));
    if (vm.target_high_valid())
      cool_start = this->angle_for_(
          this->ring_draw_temp_(RING_DOT_HIGH, vm.displayed_setpoint(Control::HIGH)));
  } else if (vm.temperature_valid() && vm.single_setpoint_mode()) {
    const float target = this->ring_draw_temp_(RING_DOT_TARGET, vm.displayed_setpoint(Control::TARGET));
    if (mode == "heat")
      heat_end = this->angle_for_(target);
    else if (mode == "cool")
      cool_start = this->angle_for_(target);
    // other modes (off, auto, ...): plain track, no zone arc
  }
  // Zone arcs: only re-set the spans when they actually moved (each
  // lv_arc_set_angles invalidates the full 420px arc box otherwise).
  const int32_t heat_end_i = static_cast<int32_t>(heat_end);
  const int32_t cool_start_i = static_cast<int32_t>(cool_start);
  if (heat_end_i != this->drawn_arc_lo_) {
    lv_arc_set_angles(this->heat_arc_, static_cast<int32_t>(DIAL_START_ANGLE), heat_end_i);
    this->drawn_arc_lo_ = heat_end_i;
  }
  if (cool_start_i != this->drawn_arc_hi_) {
    lv_arc_set_angles(this->cool_arc_, cool_start_i, static_cast<int32_t>(DIAL_START_ANGLE + DIAL_SWEEP));
    this->drawn_arc_hi_ = cool_start_i;
  }
}

void DialView::render_target_row_(const ClimateViewModel &vm) {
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
    set_text_if_changed_(this->target_label_, this->drawn_target_, buf);
  }
}

void DialView::render_cards_(const ClimateViewModel &vm, const std::string &mode) {
  // The mode card: colored Material 3 icon(s) when the icon font is set and
  // the mode has one in the style table, the text label otherwise.
  const ModeStyle &style = mode_style_(mode);
  if (this->font_mode_icon_ != nullptr && style.icon1 != nullptr) {
    set_text_if_changed_(this->mode_card_icon_, this->drawn_mode_icon_, style.icon1);
    if (style.icon2 != nullptr) {
      set_text_if_changed_(this->mode_card_icon2_, this->drawn_mode_icon2_, style.icon2);
      set_hidden(this->mode_card_icon2_, false);
    } else {
      set_hidden(this->mode_card_icon2_, true);
    }
    set_hidden(this->mode_icon_row_, false);
    set_hidden(this->mode_card_label_, true);
  } else {
    // Cache holds the RAW mode: the label text is a pure function of it, so
    // an unchanged raw value means card_label_ would produce the same text.
    if (mode != this->drawn_mode_label_) {
      this->drawn_mode_label_ = mode;
      lv_label_set_text(this->mode_card_label_, card_label_(mode).c_str());
    }
    set_hidden(this->mode_icon_row_, true);
    set_hidden(this->mode_card_label_, false);
  }
  // The card pair layout (mode/fan side by side, or the mode card centered
  // alone): re-align only when the fan control's presence changes.
  const bool fan_enabled = vm.fan_mode_enabled();
  if (fan_enabled != this->drawn_fan_enabled_) {
    this->drawn_fan_enabled_ = fan_enabled;
    if (fan_enabled) {
      // Symmetric pair: mode at the "−" position, fan at the "+" position.
      lv_obj_align(this->mode_card_, LV_ALIGN_CENTER, -this->geom_.mode_card_x, this->geom_.card_y);
      set_hidden(this->fan_card_, false);
    } else {
      // Center the mode card alone while the fan card is hidden.
      lv_obj_align(this->mode_card_, LV_ALIGN_CENTER, 0, this->geom_.card_y);
      set_hidden(this->fan_card_, true);
    }
  }
  if (fan_enabled) {
    // displayed_fan_mode() returns by value (it may be a preview): take it
    // once. Same raw-value label cache as the mode card; the fan glyph
    // (off vs. not) rides the same gate.
    const std::string fan = vm.displayed_fan_mode();
    if (fan != this->drawn_fan_label_) {
      this->drawn_fan_label_ = fan;
      lv_label_set_text(this->fan_card_label_, card_label_(fan).c_str());
      if (this->font_mode_icon_ != nullptr)
        lv_label_set_text(this->fan_icon_, fan_glyph_(fan));
    }
    if (this->font_mode_icon_ != nullptr)
      set_hidden(this->fan_icon_, false);
  }
}

void DialView::render_temperature_(const ClimateViewModel &vm) {
  char buf[TEXT_BUFFER_SIZE];
  // The current temperature: the integer part in the large font, the decimal
  // (point + digit, per the reference) in the smaller font (hidden while no
  // current temperature is known).
  bool temp_changed = false;
  if (vm.current_valid()) {
    snprintf(buf, sizeof(buf), "%.1f", vm.current_temperature());
    char *dot = strchr(buf, '.');
    if (dot != nullptr)
      *dot = '\0';
    temp_changed = set_text_if_changed_(this->temp_int_label_, this->drawn_temp_int_, buf);
    if (dot != nullptr) {
      char dec[TEXT_BUFFER_SIZE];
      snprintf(dec, sizeof(dec), ".%s", dot + 1);
      temp_changed |= set_text_if_changed_(this->temp_dec_label_, this->drawn_temp_dec_, dec);
      set_hidden(this->temp_dec_label_, false);
    }
  } else {
    temp_changed = set_text_if_changed_(this->temp_int_label_, this->drawn_temp_int_, "--");
    set_hidden(this->temp_dec_label_, true);
  }
  if (temp_changed)
    this->layout_temp_();
}

void DialView::render_action_(const ClimateViewModel &vm) {
  // The HVAC action, first letter capitalized. The cache holds the raw
  // pushed value (capitalize_ would allocate on every render); the empty
  // action's "--" is the label's creation text, so the initial state needs
  // no write.
  const std::string &action = vm.hvac_action();
  if (action == this->drawn_action_)
    return;
  this->drawn_action_ = action;
  if (action.empty())
    lv_label_set_text(this->action_label_, "--");
  else
    lv_label_set_text(this->action_label_, capitalize_(action).c_str());
}

void DialView::render_focus_if_changed_(const ClimateViewModel &vm, const std::string &mode) {
  // Focus/selection styling: rewrite only when the focus, UI state or mode
  // (icon tint) moved.
  const Control focus = vm.focus();
  const UiState state = vm.ui_state();
  if (!this->focus_drawn_ || focus != this->drawn_focus_ || state != this->drawn_state_ ||
      mode != this->drawn_focus_mode_) {
    this->focus_drawn_ = true;
    this->drawn_focus_ = focus;
    this->drawn_state_ = state;
    this->drawn_focus_mode_ = mode;
    this->render_focus_(vm, mode);
  }
}

void DialView::render_focus_(const ClimateViewModel &vm, const std::string &mode) const {
  lv_obj_t *objects[] = {
      this->mode_card_, this->fan_card_, this->handle_target_, this->handle_low_, this->handle_high_};
  for (lv_obj_t *obj : objects) {
    lv_obj_set_style_outline_width(obj, 0, 0);
  }
  // Center dots rest hidden; a focused handle shows its dot below (flag
  // writes are internally change-guarded - no gating cache needed).
  for (lv_obj_t *dot : {this->handle_dot_target_, this->handle_dot_low_, this->handle_dot_high_})
    set_hidden(dot, true);
  // Cards rest at their resting surface/label tone; the selected card gets
  // a brighter fill and label below.
  lv_obj_set_style_bg_color(this->mode_card_, CARD_BG_COLOR, 0);
  lv_obj_set_style_bg_color(this->fan_card_, CARD_BG_COLOR, 0);
  // The mode card's icon is always tinted by the mode (heat red, cool blue,
  // heat_cool the red-flame + blue-snowflake pair); its text label rests at
  // the dim tone.
  const ModeStyle &style = mode_style_(mode);
  const bool mode_icon_shown = this->font_mode_icon_ != nullptr && style.icon1 != nullptr;
  lv_obj_set_style_text_color(this->mode_card_label_, TEXT_DIM_COLOR, 0);
  lv_obj_set_style_text_color(this->mode_card_icon_, style.icon1_color, 0);
  lv_obj_set_style_text_color(this->mode_card_icon2_, style.icon2_color, 0);
  lv_obj_set_style_text_color(this->fan_card_label_, TEXT_DIM_COLOR, 0);
  lv_obj_set_style_text_color(this->fan_icon_, TEXT_DIM_COLOR, 0);

  lv_obj_t *focus_obj = nullptr;
  lv_obj_t *focus_dot = nullptr;  // the handle dot when the focus is a handle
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
        focus_dot = this->handle_dot_target_;
        break;
      case Control::LOW:
        focus_obj = this->handle_low_;
        focus_dot = this->handle_dot_low_;
        break;
      case Control::HIGH:
        focus_obj = this->handle_high_;
        focus_dot = this->handle_dot_high_;
        break;
    }
  }
  if (focus_obj == nullptr)
    return;
  if (vm.ui_state() == UiState::SELECTED) {
    // A clear, distinct look versus the HIGHLIGHT outline: a white outline
    // plus a brighter card fill (cards) or the colored center dot (handles,
    // which never change size).
    lv_obj_set_style_outline_width(focus_obj, this->geom_.outline_selected_w, 0);
    lv_obj_set_style_outline_opa(focus_obj, LV_OPA_COVER, 0);
    lv_obj_set_style_outline_pad(focus_obj, this->geom_.outline_selected_pad, 0);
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
      // The dot plus the white outline is the whole selection cue.
      set_hidden(focus_dot, false);
    }
  } else if (vm.ui_state() == UiState::HIGHLIGHT) {
    if (focus_obj == this->mode_card_ || focus_obj == this->fan_card_) {
      lv_obj_set_style_outline_width(focus_obj, this->geom_.outline_highlight_card_w, 0);
      lv_obj_set_style_outline_opa(focus_obj, 160, 0);
      lv_obj_set_style_outline_pad(focus_obj, this->geom_.outline_highlight_card_pad, 0);
    } else {
      // Handles are small marks on the dark ring: a dim outline is nearly
      // invisible there, so highlight with a full-opacity ring.
      lv_obj_set_style_outline_width(focus_obj, this->geom_.outline_highlight_handle_w, 0);
      lv_obj_set_style_outline_opa(focus_obj, LV_OPA_COVER, 0);
      lv_obj_set_style_outline_pad(focus_obj, this->geom_.outline_highlight_handle_pad, 0);
    }
  }
}

// --- geometry ------------------------------------------------------------------------

lv_obj_t *DialView::create_flex_row_(lv_obj_t *parent) {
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

lv_obj_t *DialView::create_card_(lv_obj_t *parent, lv_obj_t **label) {
  lv_obj_t *card = lv_button_create(parent);
  lv_obj_set_size(card, this->geom_.card_w, this->geom_.card_h);
  lv_obj_set_style_radius(card, this->geom_.card_radius, 0);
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
  lv_obj_set_size(arc, this->geom_.dial_size, this->geom_.dial_size);
  lv_obj_center(arc);
  set_clickable(arc, false);
  set_scrollable(arc, false);
  // No track, no knob of its own; render() sets the visible span. The bg
  // span is kept empty: with a non-empty span, LVGL's draw-dsc init quirk
  // would still draw a black ring from the (transparent) MAIN part.
  lv_arc_set_angles(arc, DIAL_START_ANGLE, DIAL_START_ANGLE);
  lv_arc_set_bg_angles(arc, DIAL_START_ANGLE, DIAL_START_ANGLE);
  // The visible span is the INDICATOR part, and in this LVGL build the arc
  // styles are not inherited from MAIN — set them explicitly there.
  lv_obj_set_style_arc_width(arc, this->geom_.ring_width, LV_PART_INDICATOR);
  lv_obj_set_style_arc_color(arc, color, LV_PART_INDICATOR);
  lv_obj_set_style_arc_opa(arc, LV_OPA_COVER, LV_PART_INDICATOR);
  lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
  return arc;
}

lv_obj_t *DialView::create_handle_(const lv_color_t &ring, lv_obj_t **dot) {
  lv_obj_t *handle = lv_obj_create(this->parent_);
  lv_obj_remove_style_all(handle);
  lv_obj_set_size(handle, this->geom_.handle_size, this->geom_.handle_size);
  lv_obj_set_style_radius(handle, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(handle, lv_color_white(), 0);
  lv_obj_set_style_bg_opa(handle, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(handle, this->geom_.handle_ring_width, 0);
  lv_obj_set_style_border_color(handle, ring, 0);
  lv_obj_set_style_outline_color(handle, ring, 0);
  set_scrollable(handle, false);
  set_hidden(handle, true);
  // The center dot: a child of the handle, so it rides the handle's position
  // and hidden state (its size follows the box via apply_box_). Hidden
  // until the handle's control is selected.
  *dot = lv_obj_create(handle);
  lv_obj_remove_style_all(*dot);
  lv_obj_set_size(*dot, this->geom_.handle_dot_size, this->geom_.handle_dot_size);
  lv_obj_set_style_radius(*dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(*dot, ring, 0);
  lv_obj_set_style_bg_opa(*dot, LV_OPA_COVER, 0);
  lv_obj_center(*dot);
  set_hidden(*dot, true);
  return handle;
}

lv_obj_t *DialView::create_pip_(lv_obj_t *parent) {
  lv_obj_t *pip = lv_obj_create(parent);
  lv_obj_remove_style_all(pip);
  lv_obj_set_size(pip, this->geom_.pip_size, this->geom_.pip_size);
  lv_obj_set_style_radius(pip, LV_RADIUS_CIRCLE, 0);
  // Soft-edged dot: a radial gradient, opaque core to fully transparent at
  // the pip's edge. Note lv_grad_radial_init's end radius is the distance
  // from the end center to (to_x, to_y) - passing the center twice gives a
  // zero radius and trips LVGL's assert (troubleshooting/
  // radial-gradient-zero-end-radius.md). The descriptor lives in pip_grad_:
  // the style stores the pointer, so it must outlive this function.
  lv_grad_radial_init(&this->pip_grad_, LV_GRAD_CENTER, LV_GRAD_CENTER, lv_pct(100), LV_GRAD_CENTER,
                      LV_GRAD_EXTEND_PAD);
  lv_grad_radial_set_focal(&this->pip_grad_, LV_GRAD_CENTER, LV_GRAD_CENTER, this->geom_.pip_core_radius);
  lv_grad_init_stops(&this->pip_grad_, PIP_STOP_COLORS, PIP_STOP_OPAS, PIP_STOP_FRACS, 2);
  lv_obj_set_style_bg_grad(pip, &this->pip_grad_, 0);
  lv_obj_set_style_bg_opa(pip, LV_OPA_COVER, 0);
  set_scrollable(pip, false);
  set_hidden(pip, true);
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

void DialView::place_ring_dot_(RingDot which, lv_obj_t *dot, bool visible, float temp) {
  // Skip unchanged placements: lv_obj_align invalidates the dot's box even
  // for the same position, and any invalidation drags a re-draw of every
  // intersecting object. The dial range participates because angle_for_
  // feeds on it. This is the only writer of the dot's hidden flag - a raw
  // hide elsewhere would desync the cache and make a later re-show be
  // skipped. The cache holds the COMMANDED temperature even while a glide
  // is in flight; the in-flight state lives in glides_[which], and every
  // hide/cancel/snap path cancels the anim and realigns the dot to the
  // commanded value first - a gliding dot's position only ever lags the
  // cache, never leads it (the sole-writer invariant, extended to the
  // glide's exec callback which is this owner's anim).
  RingDotState &cache = this->ring_dots_[which];
  const float vmin = this->vm_ != nullptr ? this->vm_->min_temperature() : 0.0f;
  const float vmax = this->vm_ != nullptr ? this->vm_->max_temperature() : 0.0f;
  if (cache.valid && cache.visible == visible &&
      (!visible || (cache.temp == temp && cache.vmin == vmin && cache.vmax == vmax)))
    return;
  // A setpoint dot that moved because an HA push landed glides to its new
  // angle (its zone-arc endpoint sweeps along - write_zone_arcs_ reads the
  // glide's live value). Everything else snaps: local (encoder) moves,
  // first placements, (re)shows, and range re-maps (the temperature held
  // while vmin/vmax moved its angle).
  const bool glide = visible && cache.valid && cache.visible && temp != cache.temp && vmin == cache.vmin &&
                     vmax == cache.vmax && this->vm_ != nullptr &&
                     this->vm_->setpoint_source(control_for_dot_(which)) == SetpointSource::PUSH;
  cache = RingDotState{true, visible, temp, vmin, vmax};
  if (!visible) {
    this->cancel_glide_(which);
    set_hidden(dot, true);
    return;
  }
  set_hidden(dot, false);
  if (glide) {
    this->start_glide_(which, dot, temp);
    return;
  }
  this->cancel_glide_(which);
  this->glides_[which].current = temp;  // keeps the arc feed in sync with the snap
  this->align_ring_dot_(dot, temp);
}

Control DialView::control_for_dot_(RingDot which) {
  switch (which) {
    case RING_DOT_TARGET:
      return Control::TARGET;
    case RING_DOT_LOW:
      return Control::LOW;
    case RING_DOT_HIGH:
      return Control::HIGH;
    case RING_DOT_PIP:
    case RING_DOT_COUNT:
      break;
  }
  return Control::MODE;  // the pip: no setpoint source, so it never glides
}

void DialView::align_ring_dot_(lv_obj_t *dot, float temp) const {
  const float rad = this->angle_for_(temp) * std::numbers::pi_v<float> / 180.0f;
  // Aligned to the widget center (the dial is centered in the widget);
  // LV_ALIGN_CENTER offsets the object's center, so no half-size correction.
  const int32_t x = static_cast<int32_t>(lroundf(this->geom_.ring_radius * cosf(rad)));
  const int32_t y = static_cast<int32_t>(lroundf(this->geom_.ring_radius * sinf(rad)));
  lv_obj_align(dot, LV_ALIGN_CENTER, x, y);
}

void DialView::start_glide_(RingDot which, lv_obj_t *dot, float temp) {
  SetpointGlide &g = this->glides_[which];
  // A new push while one is running re-glides from the dot's current angle
  // (LVGL would also replace a same-var/-exec anim on start; the explicit
  // cancel keeps the invariant local to this function).
  this->cancel_glide_(which);
  g.view = this;
  g.dot = dot;
  g.active = true;
  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, &g);
  lv_anim_set_exec_cb(&a, &DialView::glide_exec_);
  lv_anim_set_values(&a, static_cast<int32_t>(lroundf(g.current * TEMP_FIXED_SCALE)),
                     static_cast<int32_t>(lroundf(temp * TEMP_FIXED_SCALE)));
  lv_anim_set_duration(&a, SETPOINT_GLIDE_MS);
  lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
  lv_anim_set_completed_cb(&a, &DialView::glide_done_);
  lv_anim_start(&a);
}

void DialView::cancel_glide_(RingDot which) {
  SetpointGlide &g = this->glides_[which];
  if (!g.active)
    return;
  lv_anim_delete(&g, &DialView::glide_exec_);
  g.active = false;
}

float DialView::ring_draw_temp_(RingDot which, float commanded) const {
  const SetpointGlide &g = this->glides_[which];
  return g.active ? g.current : commanded;
}

void DialView::glide_exec_(void *var, int32_t temp_fixed) {
  static_cast<SetpointGlide *>(var)->view->glide_tick_(static_cast<SetpointGlide *>(var), temp_fixed);
}

void DialView::glide_done_(lv_anim_t *a) {
  static_cast<SetpointGlide *>(a->var)->active = false;
}

void DialView::glide_tick_(SetpointGlide *g, int32_t temp_fixed) {
  // Runs from LVGL's animation timer, inside LvglComponent::loop() - the
  // single-task invariant holds, and only this owner's anim touches the
  // dot between renders. LVGL always applies the end value on completion,
  // so the final frame lands exactly on the cached commanded temperature.
  g->current = static_cast<float>(temp_fixed) / TEMP_FIXED_SCALE;
  this->align_ring_dot_(g->dot, g->current);
  if (this->vm_ != nullptr)
    this->write_zone_arcs_(*this->vm_, this->cur_mode_);
}

bool DialView::set_text_if_changed_(lv_obj_t *label, std::string &cache, const char *text) {
  if (text != nullptr && cache == text)
    return false;
  cache = text != nullptr ? text : "";
  lv_label_set_text(label, text);
  return true;
}

DialView::GlyphInk DialView::ink_for_(const lv_font_t *font, uint32_t letter) const {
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

// --- font-metric-derived center-stack placement -----------------------------------
//
// The action label and target row use the fixed geometry offsets only as a
// fallback: the real placement derives from the fonts' ink metrics, so the
// vertical rhythm (ink gaps) holds when the user scales fonts without a
// proportional line height (those ratios differ across font families, and
// the geometry constants encode one family's metrics at 480). At the design
// pairing the derivation reproduces the design constants exactly.

int32_t DialView::action_y_() const {
  const lv_font_t *large = this->font_large_ == nullptr ? nullptr : this->font_large_->get_lv_font();
  const lv_font_t *text = this->font_text_ == nullptr ? nullptr : this->font_text_->get_lv_font();
  const GlyphInk digits = this->ink_for_(large, '2');
  const GlyphInk cap = this->ink_for_(text, 'H');  // cap height: the action's stable top
  if (digits.height == 0 || cap.height == 0)
    return this->geom_.action_y;
  // The digits are ink-centered on the dial center, their ink top at
  // -(h/2); lift the action by the ink gap and center its cap box there.
  const int32_t digits_ink_top = -(digits.height / 2);
  const int32_t cap_center =
      digits_ink_top - this->geom_.action_ink_gap - (cap.height + 1) / 2;  // ceil half-height
  return cap_center + cap.offset;  // label box center from the ink center (ink_for_ sign)
}

int32_t DialView::target_y_() const {
  const lv_font_t *large = this->font_large_ == nullptr ? nullptr : this->font_large_->get_lv_font();
  const lv_font_t *text = this->font_text_ == nullptr ? nullptr : this->font_text_->get_lv_font();
  const GlyphInk digits = this->ink_for_(large, '2');
  const GlyphInk digit = this->ink_for_(text, '2');  // the row shows digits ("22.0 · 26.0")
  if (digits.height == 0 || digit.height == 0)
    return this->geom_.target_y;
  const int32_t digits_ink_bottom = -(digits.height / 2) + digits.height;
  const int32_t target_ink_top = digits_ink_bottom + this->geom_.target_ink_gap;
  const int32_t digit_center = target_ink_top + digit.height / 2;
  return digit_center + digit.offset;
}

int32_t DialView::pill_h_() const {
  // The pill's label carries the fixed-size LVGL default font, so a shrunk
  // pill must never clip it; the design height wins whenever it clears the
  // text.
  const lv_font_t *lf = lv_obj_get_style_text_font(this->offline_pill_, LV_PART_MAIN);
  const int32_t min_h = (lf == nullptr ? 0 : lf->line_height) + 4;
  return std::max(this->geom_.pill_h, min_h);
}

void DialView::relayout_stack_() {
  lv_obj_align(this->action_label_, LV_ALIGN_CENTER, 0, this->action_y_());
  lv_obj_align(this->target_row_, LV_ALIGN_CENTER, 0, this->target_y_());
  const int32_t ph = this->pill_h_();
  lv_obj_set_size(this->offline_pill_, LV_SIZE_CONTENT, ph);
  lv_obj_set_style_radius(this->offline_pill_, ph / 2, 0);
  this->layout_temp_();
}

// --- fit warnings -------------------------------------------------------------------
//
// The dial geometry scales with the box, the fonts are user-supplied
// compile-time sizes: resize the widget without scaling the fonts and the
// text no longer fits. Geometry can't fix that, so say so once - the fix is
// the font sizes (roughly x0.75 for a 360 box on a 480 panel).

void DialView::warn_fit() {
  // A text box is inside the ring when its worst corner clears the circle of
  // inner_r around the dial center (the center stack is centered at x=0).
  const int32_t inner_r = this->geom_.dial_size / 2 - this->geom_.ring_width;
  auto outside_ring = [inner_r](int32_t w, int32_t h, int32_t cy) {
    const int32_t hw = w / 2;
    const int32_t top = std::abs(cy - h / 2), bottom = std::abs(cy + h / 2);
    const int32_t vy = top > bottom ? top : bottom;
    return hw * hw + vy * vy > inner_r * inner_r;
  };
  std::string report;
  if (outside_ring(lv_obj_get_width(this->action_label_), lv_obj_get_height(this->action_label_),
                   this->action_y_()))
    report += "action text overflows the dial ring; ";
  const GlyphInk digits =
      this->ink_for_(this->font_large_ == nullptr ? nullptr : this->font_large_->get_lv_font(), '2');
  if (digits.height > 0) {
    const int32_t w_col = std::max(lv_obj_get_width(this->temp_unit_label_),
                                   lv_obj_is_visible(this->temp_dec_label_)
                                       ? lv_obj_get_width(this->temp_dec_label_)
                                       : 0);
    // The unit/decimal column is ink-aligned inside the digits' span, so the
    // group's box is (digits + column) wide, one digit-height tall, centered.
    if (outside_ring(lv_obj_get_width(this->temp_int_label_) + w_col, digits.height, 0))
      report += "temperature group overflows the dial ring; ";
  }
  if (outside_ring(lv_obj_get_width(this->target_row_), lv_obj_get_height(this->target_row_), this->target_y_()))
    report += "target row overflows the dial ring; ";
  // Cards have fixed sizes: their content overflows past a card's edge when
  // wider or taller than it. Fan text is entity-driven (any length), and
  // icon fonts are fixed px sizes like the text fonts. Checked only while
  // actually shown.
  lv_obj_t *mode_content = nullptr;
  if (lv_obj_is_visible(this->mode_icon_row_))
    mode_content = this->mode_icon_row_;
  else if (lv_obj_is_visible(this->mode_card_label_))
    mode_content = this->mode_card_label_;
  if (mode_content != nullptr && (lv_obj_get_width(mode_content) > this->geom_.card_w ||
                                  lv_obj_get_height(mode_content) > this->geom_.card_h))
    report += "mode card content exceeds the card; ";
  if (lv_obj_is_visible(this->fan_card_) && (lv_obj_get_width(this->fan_row_) > this->geom_.fan_card_w ||
                                             lv_obj_get_height(this->fan_row_) > this->geom_.card_h))
    report += "fan card content exceeds the card; ";
  if (report == this->warned_fit_)
    return;
  this->warned_fit_ = std::move(report);
  if (!this->warned_fit_.empty())
    ESP_LOGW(TAG, "text does not fit: %s(scale the fonts - icon font included - with the widget size)",
             this->warned_fit_.c_str());
}

void DialView::layout_temp_() {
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

}  // namespace esphome::climate_display
