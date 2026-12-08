#include "dial_view.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <utility>

#include "esphome/core/log.h"

#include "lvgl_compat.h"

namespace esphome::climate_display {

namespace {

constexpr const char *TAG = "climate_display.dial";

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
// Burn-in wiggle edge clearance, in px: the four-step square travels 0..2
// px toward the right/bottom edges, and one of those edges flush with the
// panel leaves up to ~4 px of stale un-repainted band at a non-zero phase
// (troubleshooting/pixel-shift-shows-thin-edge-lines.md).
constexpr int32_t WIGGLE_EDGE_MARGIN = 4;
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
/// The fan action's glow tint (a light neutral grey; the ambient LEDs
/// deliberately stay off for fan - they read heat/cool only). The green
/// channel sits ~13 below red/blue: this panel renders dark neutral pixels
/// green-lifted (the plain background itself reads (16,20,16) in a JTAG
/// screenshot), and the compensation keeps the wash neutral grey. If a fan
/// wash ever looks warm (or cool) on the panel, this is the value to re-trim.
const lv_color_t FAN_GLOW_COLOR = lv_color_make(0x9E, 0x8F, 0x9E);
/// Setpoint handle rings: bright tints of the zone colors (per the reference).
/// The delta highlight reuses them: the same bright red/blue, so the
/// highlight reads as a brighter section of the zone arc it lies on.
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
/// The current-temperature pip: a solid translucent white dot on the ring
/// (uniform fill, so the zone arc reads through it).
const lv_color_t PIP_COLOR = lv_color_white();
const lv_opa_t PIP_OPA = LV_OPA_70;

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

/// How each HVAC mode reads on the dial: the mode card's Material 3 icon
/// (UTF-8 codepoints - any full Material Symbols font carries these glyphs;
/// a mode without an icon falls back to its text label, and heat_cool's
/// two-color pair - red flame, blue snowflake - needs a label per glyph),
/// the icons' tints (the setpoint handle rings' colors, dim for off, the
/// sun's yellow for dry, neutral for the remaining non-zone modes), and the
/// target handle's ring/outline/dot tint (the zone the setpoint belongs to).
/// One row per mode, so a mode's icon, icon colors and ring color can never
/// drift apart from each other.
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
  // (troubleshooting/full-panel-radial-gradient-watchdog.md). The bake, the
  // variant gating and the draw-buf lifetime rule are BakedBackground's
  // (baked_background.h); the glow tints pair with the zone arcs' colors.
  // This bake's cost lands before the mock/screenshot timers are created,
  // and a fixed-delay capture point shifts one mock tick when attach's cost
  // changes - see troubleshooting/screenshot-capture-mock-tick-skew.md.
  this->bg_.attach(parent, this->geom_, BakedBackground::Style{
                                           BG_COLOR, TRACK_COLOR,
                                           {HEAT_COLOR, COOL_COLOR, DRY_GLOW_COLOR, FAN_GLOW_COLOR},
                                           static_cast<int32_t>(DIAL_START_ANGLE),
                                           static_cast<int32_t>(DIAL_START_ANGLE + DIAL_SWEEP)});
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

  // --- delta highlight arc (created after the zone arcs so it draws on top
  // of them, before the pip/handles so they cap its ends) -----------------------
  // The bright ring segment between the setpoint and the current temperature
  // (the reference's delta segment): same shape and width as the zone arcs,
  // span set by write_zone_arcs_, tinted per render to the brighter ring tint
  // of the zone it lies on (the initial color is only a placeholder until
  // the first render picks the side).
  this->delta_arc_ = this->create_zone_arc_(RING_HEAT_COLOR);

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

  // --- center stack (the action label, the temperature group, the target
  // row): objects, fonts and the font-metric-derived placement are
  // CenterStack's (center_stack.h); the design colors arrive at attach.
  this->stack_.attach(parent, this->geom_, CenterStack::Style{TEXT_COLOR, TEXT_DIM_COLOR});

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

  // --- offline pill (the last child: draws above everything - the reason
  // CenterStack creates it here and not in its own attach) ------------------------
  this->stack_.attach_pill(parent);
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

void DialView::set_pixel_shift(int16_t dx, int16_t dy) {
  // Burn-in pixel shift: nudge the whole widget a couple of pixels so static
  // content is never pinned to the same panel cells. Uses LVGL's translate
  // style (part of the object transform, same subtree-layer machinery as the
  // rotation above but no pivot needed), so it composes with the rotation
  // tilt compensation and partial refreshes stay area-proportional. Gated
  // against the last applied offset: a style write always invalidates the
  // object, and the shift only changes once an interval. The shift needs the
  // box clear of the panel edge (a flush edge plus a non-zero offset leaves
  // stale ~4 px bands) - autoinset_wiggle_box_ guarantees that clearance.
  // Details:
  // troubleshooting/ghost-image-after-long-static-display.md and
  // troubleshooting/pixel-shift-shows-thin-edge-lines.md.
  if (dx == this->shift_dx_ && dy == this->shift_dy_)
    return;
  this->shift_dx_ = dx;
  this->shift_dy_ = dy;
  lv_obj_set_style_translate_x(this->parent_, dx, 0);
  lv_obj_set_style_translate_y(this->parent_, dy, 0);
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
  if (this->pending_w_ == this->checked_w_ && this->pending_h_ == this->checked_h_) {
    if (this->autoinset_wiggle_box_()) {
      // The correction resized the widget; its SIZE_CHANGED arrives like any
      // other box change, so re-debounce and build on the corrected box.
      this->checked_w_ = this->checked_h_ = 0;
      return;
    }
    this->apply_box_(this->pending_w_, this->pending_h_);
  }
  this->checked_w_ = this->pending_w_;
  this->checked_h_ = this->pending_h_;
}

bool DialView::autoinset_wiggle_box_() {
  // The wiggle's four-step square moves toward the right/bottom edges only
  // (its offsets are 0..2 px), and a box flush with one of them plus a
  // non-zero phase leaves ~4 px of stale un-repainted columns/rows there
  // (LVGL repaint gap - troubleshooting/pixel-shift-shows-thin-edge-lines.md).
  // Inset each short edge to the margin, symmetrically on that axis: the
  // shrink grows the far-side clearance too, so the dial stays centered.
  // An align style recenters the shrunk box on its own; a plain-positioned
  // box is nudged by hand - with an align style lv_obj_set_x is an offset
  // on top of the aligned position and would double-count the inset.
  // Checked once, when the first settled box arrives: later measurements
  // can chase scroll/layout wobble (the rotated content box can overflow
  // the page and shift child coordinates) instead of geometry.
  if (!this->wiggle_enabled_ || this->wiggle_inset_done_)
    return false;
  this->wiggle_inset_done_ = true;
  lv_obj_t *page = lv_obj_get_parent(this->parent_);
  if (page == nullptr)
    return false;
  const int32_t x = lv_obj_get_x(this->parent_), y = lv_obj_get_y(this->parent_);
  const int32_t clr_x = lv_obj_get_content_width(page) - (x + this->pending_w_);
  const int32_t clr_y = lv_obj_get_content_height(page) - (y + this->pending_h_);
  const int32_t inset_x =
      std::min(std::max<int32_t>(0, WIGGLE_EDGE_MARGIN - clr_x), this->pending_w_ / 2);
  const int32_t inset_y =
      std::min(std::max<int32_t>(0, WIGGLE_EDGE_MARGIN - clr_y), this->pending_h_ / 2);
  if (inset_x == 0 && inset_y == 0)
    return false;
  const int32_t w = this->pending_w_ - 2 * inset_x, h = this->pending_h_ - 2 * inset_y;
  ESP_LOGI(TAG, "burn-in wiggle: inset the widget box %dx%d to %dx%d to keep the shift clear of the panel edge",
           static_cast<int>(this->pending_w_), static_cast<int>(this->pending_h_), static_cast<int>(w),
           static_cast<int>(h));
  const bool aligned = lv_obj_get_style_align(this->parent_, LV_PART_MAIN) != LV_ALIGN_DEFAULT;
  lv_obj_set_size(this->parent_, w, h);
  if (!aligned) {
    lv_obj_set_x(this->parent_, x + inset_x);
    lv_obj_set_y(this->parent_, y + inset_y);
  }
  return true;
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

  this->geom_ = DialGeometry::from_box(w, h);

  // Geometry-dependent object sizes and styles. LVGL re-aligns aligned
  // children on its own, but the offsets themselves are geometry-derived
  // and must be re-applied.
  for (lv_obj_t *arc : {this->heat_arc_, this->cool_arc_, this->delta_arc_}) {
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

  this->stack_.relayout();  // letter space + the font-metric/geometry-derived placement
  // The first corrective rebuild needs that pass twice - see stack_placed_.
  const bool first_box = !this->stack_placed_;

  lv_obj_set_size(this->mode_card_, this->geom_.card_w, this->geom_.card_h);
  lv_obj_set_style_radius(this->mode_card_, this->geom_.card_radius, 0);
  lv_obj_set_size(this->fan_card_, this->geom_.fan_card_w, this->geom_.card_h);
  lv_obj_set_style_radius(this->fan_card_, this->geom_.card_radius, 0);
  lv_obj_set_style_pad_column(this->mode_icon_row_, this->geom_.card_pad_column, 0);
  lv_obj_set_style_pad_column(this->fan_row_, this->geom_.card_pad_column, 0);
  const int32_t mode_x = this->cards_cache_.fan_enabled ? -this->geom_.mode_card_x : 0;
  lv_obj_align(this->mode_card_, LV_ALIGN_CENTER, mode_x, this->geom_.card_y);
  lv_obj_align(this->fan_card_, LV_ALIGN_CENTER, this->geom_.fan_card_x, this->geom_.card_y);

  // Re-bake the background for the new box: the plain variant plus the
  // shown glow tint, with the old bufs freed only once the canvas points
  // at fresh ones (BakedBackground's lifetime rule - see
  // baked_background.h and troubleshooting/canvas-drawbuf-freed-before-
  // repoint.md). A failed re-bake of the displayed variant leaves the
  // canvas on its kept-alive old buf and re-arms the bake for the next
  // render.
  this->bg_.resize();

  // The gating caches gate values that geometry feeds (ring radii, outline
  // widths/pads, arc spans on the resized arcs): reset them so the render
  // below rewrites those objects.
  for (RingDotState &cache : this->zones_cache_.ring_dots)
    cache = RingDotState{};
  this->zones_cache_.arc_lo = this->zones_cache_.arc_hi = -8;
  this->zones_cache_.delta_lo = this->zones_cache_.delta_hi = -8;
  this->focus_cache_.drawn = false;

  // The center-stack placement above ran against measurements taken before
  // this rebuild's size writes went through a layout pass, so on the very
  // first corrective rebuild the numbers land off - place the stack once more
  // now that the box holds. A later rescale places from an already-settled
  // box, so it needs only the single pass above.
  if (first_box) {
    this->stack_placed_ = true;
    this->stack_.relayout();
  }
  this->re_render_();
}

// --- card/icon fonts (the center-stack fonts go to CenterStack; its
// apply_font_ carries the USE_LVGL_FONT note) ---------------------------------------

void DialView::apply_font_(const font::Font *font, const font::Font **slot, lv_obj_t *label) {
  *slot = font;
  if (font != nullptr && label != nullptr)
    lv_obj_set_style_text_font(label, font->get_lv_font(), 0);
}

void DialView::apply_font(const font::Font *font) {
  this->stack_.apply_font(font);  // re-lays out the stack: the digits' ink metrics feed the offsets
  this->re_render_();
}

void DialView::apply_decimal_font(const font::Font *font) {
  this->stack_.apply_decimal_font(font);
  this->re_render_();
}

void DialView::apply_unit_font(const font::Font *font) {
  this->stack_.apply_unit_font(font);
  this->re_render_();
}

void DialView::apply_text_font(const font::Font *font) {
  this->stack_.apply_text_font(font);  // re-lays out: the cap/digit ink metrics feed the offsets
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

void DialView::set_offline(bool offline) { this->stack_.set_offline(offline); }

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
  // The pre-baked state background: show() swaps the glow variant when the
  // action's tint changes (variant gating and lazy bakes inside the type).
  // The glow comes from the shared action->cue table (view_model.h), same
  // as the ambient LED cue.
  this->bg_.show(static_cast<int>(cue_for_action(vm.hvac_action()).glow));
  this->render_zones_(vm, mode);
  this->stack_.render_target_row(vm);
  this->render_cards_(vm, mode);
  this->stack_.render_temperature(vm);
  this->stack_.render_action(vm);
  this->render_focus_if_changed_(vm, mode);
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
    if (mode != this->zones_cache_.ring_mode) {
      this->zones_cache_.ring_mode = mode;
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
  // endpoint sweep together. The same section drives the delta highlight
  // (below): the bright span between the setpoint and the current pip.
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
  if (heat_end_i != this->zones_cache_.arc_lo) {
    lv_arc_set_angles(this->heat_arc_, static_cast<int32_t>(DIAL_START_ANGLE), heat_end_i);
    this->zones_cache_.arc_lo = heat_end_i;
  }
  if (cool_start_i != this->zones_cache_.arc_hi) {
    lv_arc_set_angles(this->cool_arc_, cool_start_i, static_cast<int32_t>(DIAL_START_ANGLE + DIAL_SWEEP));
    this->zones_cache_.arc_hi = cool_start_i;
  }
  // The delta highlight (the reference's delta segment): the bright ring
  // span between the current pip and the setpoint it sits off from. The
  // rule - whether it shows, to which handle, on which zone arc - is pure
  // view-model state (ClimateViewModel::delta_highlight, host-tested in
  // tests/view_model_test.cpp; it exists only where a colored zone arc lies
  // under the current, never over the bare track). What is left here is the
  // drawing: the same drawn-temperature endpoint rule as the zone arcs, so a
  // gliding handle drags the highlight along with it, and gating like every
  // other write (this arc spans the whole dial box, so an unchanged write
  // would turn into a screen-sized refresh).
  bool delta_on = false;
  int32_t delta_lo = static_cast<int32_t>(DIAL_START_ANGLE), delta_hi = delta_lo;
  const std::optional<DeltaHighlight> hl = vm.delta_highlight();
  if (hl.has_value()) {
    RingDot dot = RING_DOT_TARGET;  // MODE/FAN unreachable: the rule names only setpoints
    switch (hl->control) {
      case Control::LOW:
        dot = RING_DOT_LOW;
        break;
      case Control::HIGH:
        dot = RING_DOT_HIGH;
        break;
      case Control::TARGET:
      case Control::MODE:
      case Control::FAN:
        break;
    }
    const float other = this->ring_draw_temp_(dot, vm.displayed_setpoint(hl->control));
    const float a_cur = this->angle_for_(vm.current_temperature());
    const float a_set = this->angle_for_(other);
    delta_lo = static_cast<int32_t>(std::min(a_cur, a_set));
    delta_hi = static_cast<int32_t>(std::max(a_cur, a_set));
    delta_on = true;
    // Tint: the brighter ring tint of the zone arc it rides (gated like every
    // style write - the setter refreshes regardless of equality).
    const int8_t tint = hl->heat_side ? 1 : 0;
    if (tint != this->zones_cache_.delta_tint) {
      this->zones_cache_.delta_tint = tint;
      lv_obj_set_style_arc_color(this->delta_arc_, hl->heat_side ? RING_HEAT_COLOR : RING_COOL_COLOR,
                                 LV_PART_INDICATOR);
    }
  }
  if (delta_lo != this->zones_cache_.delta_lo || delta_hi != this->zones_cache_.delta_hi) {
    lv_arc_set_angles(this->delta_arc_, delta_lo, delta_hi);
    this->zones_cache_.delta_lo = delta_lo;
    this->zones_cache_.delta_hi = delta_hi;
  }
  // Flag writes are internally change-guarded - no gating cache needed.
  set_hidden(this->delta_arc_, !delta_on);
}

void DialView::render_cards_(const ClimateViewModel &vm, const std::string &mode) {
  // The mode card: colored Material 3 icon(s) when the icon font is set and
  // the mode has one in the style table, the text label otherwise.
  const ModeStyle &style = mode_style_(mode);
  if (this->font_mode_icon_ != nullptr && style.icon1 != nullptr) {
    set_text_if_changed_(this->mode_card_icon_, this->cards_cache_.mode_icon, style.icon1);
    if (style.icon2 != nullptr) {
      set_text_if_changed_(this->mode_card_icon2_, this->cards_cache_.mode_icon2, style.icon2);
      set_hidden(this->mode_card_icon2_, false);
    } else {
      set_hidden(this->mode_card_icon2_, true);
    }
    set_hidden(this->mode_icon_row_, false);
    set_hidden(this->mode_card_label_, true);
  } else {
    // Cache holds the RAW mode: the label text is a pure function of it, so
    // an unchanged raw value means card_label_ would produce the same text.
    if (mode != this->cards_cache_.mode_label) {
      this->cards_cache_.mode_label = mode;
      lv_label_set_text(this->mode_card_label_, card_label_(mode).c_str());
    }
    set_hidden(this->mode_icon_row_, true);
    set_hidden(this->mode_card_label_, false);
  }
  // The card pair layout (mode/fan side by side, or the mode card centered
  // alone): re-align only when the fan control's presence changes.
  const bool fan_enabled = vm.fan_mode_enabled();
  if (fan_enabled != this->cards_cache_.fan_enabled) {
    this->cards_cache_.fan_enabled = fan_enabled;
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
    // (off vs. not) updates on the same gate.
    const std::string fan = vm.displayed_fan_mode();
    if (fan != this->cards_cache_.fan_label) {
      this->cards_cache_.fan_label = fan;
      lv_label_set_text(this->fan_card_label_, card_label_(fan).c_str());
      if (this->font_mode_icon_ != nullptr)
        lv_label_set_text(this->fan_icon_, fan_glyph_(fan));
    }
    if (this->font_mode_icon_ != nullptr)
      set_hidden(this->fan_icon_, false);
  }
}

void DialView::render_focus_if_changed_(const ClimateViewModel &vm, const std::string &mode) {
  // Focus/selection styling: rewrite only when the focus, UI state or mode
  // (icon tint) moved.
  const Control focus = vm.focus();
  const UiState state = vm.ui_state();
  if (!this->focus_cache_.drawn || focus != this->focus_cache_.focus || state != this->focus_cache_.state ||
      mode != this->focus_cache_.mode) {
    this->focus_cache_.drawn = true;
    this->focus_cache_.focus = focus;
    this->focus_cache_.state = state;
    this->focus_cache_.mode = mode;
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
  // and no theme shadow (the default gray shadow looks like a smudge on the
  // dark background).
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
  // A solid translucent white dot: one flat fill at one opacity, so the
  // ring arc stays visible through it and the pip reads as a mark ON the ring.
  lv_obj_set_style_bg_color(pip, PIP_COLOR, 0);
  lv_obj_set_style_bg_opa(pip, PIP_OPA, 0);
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
  // feeds on it. This is the dot's only writer (the sole-writer rule in
  // dial_view.h): the cache holds the COMMANDED temperature even while a
  // glide is in flight, and every hide/cancel/snap path cancels the anim
  // and realigns the dot to the commanded value first - a gliding dot's
  // position only ever lags the cache, never leads it.
  RingDotState &cache = this->zones_cache_.ring_dots[which];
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
  if (outside_ring(lv_obj_get_width(this->stack_.action_label()), lv_obj_get_height(this->stack_.action_label()),
                   this->stack_.action_y()))
    report += "action text overflows the dial ring; ";
  const CenterStack::GlyphInk digits = this->stack_.digits_ink();
  if (digits.height > 0) {
    const int32_t w_col = std::max(lv_obj_get_width(this->stack_.temp_unit_label()),
                                   lv_obj_is_visible(this->stack_.temp_dec_label())
                                       ? lv_obj_get_width(this->stack_.temp_dec_label())
                                       : 0);
    // The unit/decimal column is ink-aligned inside the digits' span, so the
    // group's box is (digits + column) wide, one digit-height tall, centered.
    if (outside_ring(lv_obj_get_width(this->stack_.temp_int_label()) + w_col, digits.height, 0))
      report += "temperature group overflows the dial ring; ";
  }
  if (outside_ring(lv_obj_get_width(this->stack_.target_row()), lv_obj_get_height(this->stack_.target_row()),
                   this->stack_.target_y()))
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

}  // namespace esphome::climate_display
