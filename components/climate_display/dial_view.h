#pragma once

#include <cstddef>

#include "esphome/components/font/font.h"
#include "esphome/components/lvgl/lvgl_esphome.h"

#include "dial_geometry.h"
#include "view_model.h"

namespace esphome::climate_display {

/// The LVGL view of the thermostat: owns all LVGL objects (the dial arc, the
/// current-temperature pip, the setpoint handles, the labels, the mode/fan
/// cards and the offline pill) and the dial geometry. It renders the view
/// model state.
class DialView {
 public:
  /// Build all LVGL objects inside ``parent``.
  void attach(lv_obj_t *parent);
  /// Pre-rotate the whole widget (background bake and live objects alike)
  /// by signed degrees, clockwise positive, to cancel a glass seated a few
  /// degrees off in its bezel. Only called for a non-zero rotation.
  void set_rotation(float degrees);
  /// Apply a center-stack font (may arrive after attach); the view re-lays
  /// out the temperature group.
  void apply_font(const font::Font *font);
  void apply_decimal_font(const font::Font *font);
  void apply_unit_font(const font::Font *font);
  void apply_text_font(const font::Font *font);
  void apply_chip_font(const font::Font *font);
  /// Apply the mode card's Material 3 icon font (optional; without it the
  /// mode card shows its text label).
  void apply_mode_icon_font(const font::Font *font);
  /// Render the view model state (call when ``vm.version()`` moves).
  void render(const ClimateViewModel &vm);
  /// Show or hide the "HA offline" pill.
  void set_offline(bool offline);
  /// Apply a deferred geometry correction once the reported box is stable
  /// across one call. Driven from the housekeeping timer (never from the
  /// LVGL event itself - see the pending_*_ fields).
  void poll_pending_box();
  /// Periodic text-fit check (driven from the housekeeping timer): warns
  /// once per distinct overflow about fonts that do not scale with the box.
  void warn_fit();

 private:
  /// The ink (glyph box) metrics of one letter, used to align label text by
  /// its ink instead of its line box.
  struct GlyphInk {
    int32_t height{0};  ///< ink box height in px
    int32_t offset{0};  ///< line box center minus ink center in px
  };
  /// Create a colored zone arc (no track, no knob) for the heat/cool spans.
  lv_obj_t *create_zone_arc_(const lv_color_t &color);
  /// Create a setpoint handle on the dial ring (white fill, colored ring,
  /// plus a hidden colored center dot shown while the control is SELECTED;
  /// the dot object is reported through ``dot``).
  lv_obj_t *create_handle_(const lv_color_t &ring, lv_obj_t **dot);
  /// Create the current-temperature pip (a small translucent dot) in
  /// ``parent``.
  lv_obj_t *create_pip_(lv_obj_t *parent);
  /// Create a mode/fan card (a filled rounded rectangle, no border) with a
  /// centered label in ``parent``; the label is reported through ``label``.
  lv_obj_t *create_card_(lv_obj_t *parent, lv_obj_t **label);
  /// Create a content-sized centered flex row with no box of its own (the
  /// target row and the two card content rows share this shape).
  lv_obj_t *create_flex_row_(lv_obj_t *parent);
  /// Map a temperature to a dial angle in degrees (135..405; 0 deg is right,
  /// angles increase clockwise, so 135 is bottom-left and 405 bottom-right).
  float angle_for_(float temp) const;
  /// Position a ring dot (a setpoint handle or the current-temperature pip)
  /// at the angle of ``temp`` (or hide it). ``which`` indexes the gating
  /// cache: an unchanged placement is skipped (every LVGL write refreshes
  /// its object regardless of equality).
  enum RingDot {
    RING_DOT_PIP,
    RING_DOT_TARGET,
    RING_DOT_LOW,
    RING_DOT_HIGH,
    RING_DOT_COUNT,
  };
  void place_ring_dot_(RingDot which, lv_obj_t *dot, bool visible, float temp);
  /// The setpoint control a ring dot renders. The pip maps to MODE, whose
  /// setpoint source is always NONE - the pip never glides.
  static Control control_for_dot_(RingDot which);
  /// Align a ring dot at the angle of ``temp`` (the gated write of
  /// place_ring_dot_, repeated per frame by a running glide).
  void align_ring_dot_(lv_obj_t *dot, float temp) const;
  /// A setpoint dot's glide: an lv_anim easing a fixed-point temperature
  /// from the dot's current angle to the commanded one, driving the handle
  /// and its zone-arc endpoint together (start_glide_). Only push-driven
  /// moves glide; see place_ring_dot_ and SetpointSource.
  struct SetpointGlide {
    DialView *view{nullptr};  ///< back-pointer for the static lv_anim callbacks
    lv_obj_t *dot{nullptr};
    float current{0.0f};  ///< the temperature currently drawn (the anim state)
    bool active{false};   ///< a glide is running: ``current`` beats commanded
  };
  /// Indexed by RingDot; only the three setpoint entries ever glide.
  /// The anim's ``var`` is the slot address: stable for the object's
  /// lifetime (the widget lives until reboot - the Lifetime invariant).
  SetpointGlide glides_[RING_DOT_COUNT] = {};
  /// Start or retarget a glide: eases from the dot's currently drawn
  /// temperature (``glides_[which].current``) to ``temp``.
  void start_glide_(RingDot which, lv_obj_t *dot, float temp);
  /// Stop a running glide, leaving the dot where it is; the caller's snap
  /// path then realigns it to the commanded temperature.
  void cancel_glide_(RingDot which);
  /// The temperature the ring visuals (a setpoint dot and its zone-arc
  /// endpoint) draw: the glide's live value while one runs, else commanded.
  float ring_draw_temp_(RingDot which, float commanded) const;
  /// Compute the zone-arc spans from the (glide-adjusted) drawn setpoint
  /// temperatures and write them through the gating caches. Called by
  /// render_zones_ and by every glide frame.
  void write_zone_arcs_(const ClimateViewModel &vm, const std::string &mode);
  /// The lv_anim callbacks: ``var`` is the glide slot. The exec cb (LVGL's
  /// animation timer, i.e. inside LvglComponent::loop() - same task)
  /// realigns the dot and rewrites the zone arcs at the tweened value;
  /// completion always applies the end value, so the cache (which holds
  /// the commanded temperature) is exactly where the dot ends up.
  static void glide_exec_(void *var, int32_t temp_fixed);
  static void glide_done_(lv_anim_t *a);
  void glide_tick_(SetpointGlide *glide, int32_t temp_fixed);
  /// Set a label's text only when it differs from ``cache`` (and update the
  /// cache); returns true when the label was written.
  static bool set_text_if_changed_(lv_obj_t *label, std::string &cache, const char *text);
  /// Store a font in ``slot`` and set it on ``label`` when both are present.
  /// The ``apply_*_font`` entry points call this once per label, then
  /// re-render once.
  static void apply_font_(const font::Font *font, const font::Font **slot, lv_obj_t *label);
  /// Bake one background variant into an RGB565 draw buffer: the dark panel
  /// fill, the state-glow bands (skipped for variant 0, the plain variant),
  /// and the dial track ring. Variant index = glow tint index + 1.
  void bake_background_(int variant);
  /// LV_EVENT_SIZE_CHANGED handler for the parent: records the resolved box
  /// when it differs from the build-time seed. The rebuild itself is
  /// deferred - see poll_pending_box and the pending_*_ fields.
  static void on_size_changed_(lv_event_t *event);
  void apply_box_(int32_t w, int32_t h);
  /// The ink metrics of ``letter`` in ``font`` (all zeros when either is
  /// unavailable).
  GlyphInk ink_for_(const lv_font_t *font, uint32_t letter) const;
  /// The action label's y offset, derived from the fonts' ink metrics plus
  /// geom_.action_ink_gap, so the vertical rhythm holds when font sizes do
  /// not scale exactly with the dial. Falls back to geom_.action_y without
  /// usable metrics.
  int32_t action_y_() const;
  /// The target row's y offset, the same derivation below the digits.
  int32_t target_y_() const;
  /// The offline pill's height: geom_.pill_h, but never below its
  /// (unscaled, LVGL-default) label font's line height plus a gap.
  int32_t pill_h_() const;
  /// Re-align the objects whose placement is font-metric-derived (after
  /// attach, a font change, or a box rebuild).
  void relayout_stack_();
  /// Re-render after a font application (no-op before the first render -
  /// codegen emits the font setters after ``set_obj`` may already have
  /// rendered once).
  void re_render_() {
    if (this->vm_ != nullptr)
      this->render(*this->vm_);
  }
  /// Center the temperature group (digits + unit/decimal column) on the
  /// dial, ink-aligned.
  void layout_temp_();
  // --- render sections (called by render(), in this order; each owns the
  /// gating caches of the objects it writes — see the cache block below) -----
  /// Pre-baked background canvas: swaps the glow variant on action changes.
  void render_background_(const ClimateViewModel &vm);
  /// Pip, setpoint handles, target-handle ring color, zone arc spans.
  void render_zones_(const ClimateViewModel &vm, const std::string &mode);
  /// The target row ("--"/single/low·high), hidden in setpoint-less modes.
  void render_target_row_(const ClimateViewModel &vm);
  /// Mode card (icon or label), mode/fan pair layout, fan card text/glyph.
  void render_cards_(const ClimateViewModel &vm, const std::string &mode);
  /// The temperature group text, then re-layouts it when it changed.
  void render_temperature_(const ClimateViewModel &vm);
  /// The HVAC action label.
  void render_action_(const ClimateViewModel &vm);
  /// The focus gate: calls render_focus_ only when focus/state/mode moved.
  void render_focus_if_changed_(const ClimateViewModel &vm, const std::string &mode);
  /// Apply or clear the focus outline from the view model state. ``mode`` is
  /// the shared displayed_mode() value (it also tints the mode icon).
  void render_focus_(const ClimateViewModel &vm, const std::string &mode) const;
  /// Format a temperature with one decimal into ``buf``.
  static void format_(float value, char *buf, size_t size);

  lv_obj_t *parent_{nullptr};
  /// The latest box from LV_EVENT_SIZE_CHANGED (0: none pending) and the
  /// previous poll's: the rebuild fires only on a value stable across a
  /// poll, because boot-time layout passes report transient sizes and
  /// resizing inside the layout pass re-enters layout (troubleshooting/
  /// resize-rebuild-inside-layout-crash.md).
  int32_t pending_w_{0};
  int32_t pending_h_{0};
  int32_t checked_w_{0};
  int32_t checked_h_{0};
  /// The center stack has been placed against a settled box. The first
  /// corrective rebuild (apply_box_) places it twice because its first pass
  /// measures before the new sizes went through a layout pass; after that the
  /// single pass is enough (see the note in apply_box_).
  bool stack_placed_{false};
  /// All pixel dimensions: seeded from CLIMATE_DISPLAY_BASE_SIZE (the 480 px
  /// design base) and corrected to the widget's resolved box by apply_box_
  /// when they differ.
  DialGeometry geom_{DialGeometry::from_base(CLIMATE_DISPLAY_BASE_SIZE)};
  /// Pre-baked background: the dark panel fill, the state-glow edge vignette
  /// (concentric solid-fill annuli — a true full-panel radial gradient blows
  /// the task watchdog) and the dial track, baked into one RGB565 draw buf
  /// per glow tint (PSRAM) and shown through one canvas. Variant 0 (plain)
  /// bakes at attach, glow variants lazily on first use. Live bands would be
  /// re-drawn by every partial refresh; a canvas swap is a pointer
  /// assignment. The canvas is never hidden — the dial track lives in the
  /// bake too.
  static constexpr int GLOW_TINT_COUNT = 3;  // heat, cool, dry
  static constexpr int BG_VARIANT_COUNT = GLOW_TINT_COUNT + 1;
  /// drawn_glow_ sentinel: no tint has been shown, or the shown variant's
  /// last bake failed (PSRAM) - unreachable by any GlowTint value, so the
  /// next render_background_ re-tests the tint and retries the bake.
  static constexpr int GLOW_BAKE_FAILED = -2;
  lv_obj_t *bg_canvas_{nullptr};
  lv_draw_buf_t *bg_bufs_[BG_VARIANT_COUNT] = {};
  /// A stale-geometry draw buf the canvas still points at because the last
  /// re-bake of its variant failed (PSRAM): like every draw buf, it must
  /// outlive the canvas's pointer to it, so apply_box_ keeps it alive here
  /// instead of freeing it; bake_background_ frees it once a successful
  /// bake has re-pointed the canvas. Only the canvas's current variant can
  /// dangle, so one slot suffices.
  lv_draw_buf_t *bg_canvas_stale_buf_{nullptr};
  /// Heat-zone arc: from the dial start to the low setpoint (red).
  lv_obj_t *heat_arc_{nullptr};
  /// Cool-zone arc: from the high setpoint to the dial end (blue).
  lv_obj_t *cool_arc_{nullptr};
  /// Current-temperature pip on the ring (translucent, above the zone arcs,
  /// below the setpoint handles). Hidden until a current temperature exists.
  lv_obj_t *pip_current_{nullptr};
  /// The pip's radial-gradient descriptor. The style stores the pointer, so
  /// it must outlive create_pip_: a member (a function-local static would be
  /// shared by every DialView instance).
  lv_grad_dsc_t pip_grad_{};
  lv_obj_t *handle_target_{nullptr};
  lv_obj_t *handle_low_{nullptr};
  lv_obj_t *handle_high_{nullptr};
  /// The handles' colored center dots (children of the handles, riding their
  /// position and hidden state): shown while a handle's control is SELECTED.
  /// Handles never change size — the outline/dot cues carry focus alone.
  /// Their color follows the handle's ring; visibility is driven by
  /// render_focus_ (flag writes are internally change-guarded).
  lv_obj_t *handle_dot_target_{nullptr};
  lv_obj_t *handle_dot_low_{nullptr};
  lv_obj_t *handle_dot_high_{nullptr};
  /// Center stack (per the reference screenshot): the HVAC action above the
  /// current temperature (large digits, with the °C unit and the smaller
  /// decimal digit stacked in a right-hand column), and the target row
  /// (low·high range) below it.
  lv_obj_t *action_label_{nullptr};
  lv_obj_t *temp_int_label_{nullptr};
  /// Hidden while no current temperature is available.
  lv_obj_t *temp_dec_label_{nullptr};
  lv_obj_t *temp_unit_label_{nullptr};
  /// Horizontal row holding the target label.
  lv_obj_t *target_row_{nullptr};
  lv_obj_t *target_label_{nullptr};
  /// Mode/fan cards in the dial's bottom gap (at the reference's bottom
  /// "−"/"+" positions).
  lv_obj_t *mode_card_{nullptr};
  lv_obj_t *mode_card_label_{nullptr};
  /// The mode card's Material 3 icon(s): a centered flex row of one or two
  /// icon labels (shown when the icon font is set and the mode has a
  /// mapping). heat_cool fills both labels so the flame and the snowflake
  /// can carry different colors.
  lv_obj_t *mode_icon_row_{nullptr};
  lv_obj_t *mode_card_icon_{nullptr};
  lv_obj_t *mode_card_icon2_{nullptr};
  /// Hidden while the entity exposes no fan modes.
  lv_obj_t *fan_card_{nullptr};
  /// Fan card contents in a flex row: a Material 3 fan glyph next to the
  /// fan mode text (the fan_off variant while the fan mode is off).
  lv_obj_t *fan_row_{nullptr};
  lv_obj_t *fan_icon_{nullptr};
  lv_obj_t *fan_card_label_{nullptr};
  lv_obj_t *offline_pill_{nullptr};

  /// Center-stack fonts (optional; the LVGL default font applies when null).
  const font::Font *font_large_{nullptr};
  const font::Font *font_decimal_{nullptr};
  const font::Font *font_unit_{nullptr};
  const font::Font *font_text_{nullptr};
  /// Mode/fan card label font (optional).
  const font::Font *font_chip_{nullptr};
  /// Mode card icon font (optional; Material Symbols codepoints).
  const font::Font *font_mode_icon_{nullptr};

  /// The view model the geometry helpers read the dial range from; set on
  /// every render.
  const ClimateViewModel *vm_{nullptr};
  /// The mode of the last render (a glide frame rewrites the zone arcs
  /// with it; a mode change itself re-renders, so it is never stale while
  /// a glide is in flight).
  std::string cur_mode_{};

  /// Gating caches for render(): LVGL's style/label setters always refresh
  /// their object (even for an identical value), and any invalidation makes
  /// a partial refresh re-draw every object whose box intersects the dirty
  /// area — the zone arcs span the whole dial, so unchanged writes are the
  /// difference between a label-sized and a screen-sized refresh. These hold
  /// the last values pushed to LVGL; render() only writes on a real change.
  /// INVARIANT: each field is written by exactly one owner (below), because
  /// a second writer beside the cache desyncs it - a raw flag write the
  /// cache does not see makes the owner skip the write that would undo it
  /// (see the place_ring_dot_ note in dial_view.cpp).
  struct RingDotState {
    bool valid{false};  ///< unset sentinel: the first render always writes
    bool visible{false};
    float temp{0.0f}, vmin{0.0f}, vmax{0.0f};  ///< the placement inputs
  };
  /// render_background_:
  int drawn_glow_{GLOW_BAKE_FAILED};  ///< shown glow tint (a GlowTint value; GLOW_BAKE_FAILED: none shown)
  /// render_zones_ (place_ring_dot_'s own cache included):
  RingDotState ring_dots_[RING_DOT_COUNT] = {};
  int32_t drawn_arc_lo_{-8}, drawn_arc_hi_{-8};  ///< zone arc span angles (-8 unreachable)
  std::string drawn_ring_mode_;                  ///< target-handle ring color source
  /// render_target_row_:
  std::string drawn_target_;
  /// render_cards_:
  bool drawn_fan_enabled_{false};  ///< mode/fan card pairing layout
  /// drawn_mode_label_/drawn_fan_label_ cache the RAW mode/fan value, not
  /// the formatted text: card_label_ would allocate per render otherwise,
  /// and the text is a pure function of the raw value. (The fan glyph is
  /// derived from the fan mode in the same gate — no separate cache.)
  /// drawn_fan_label_ starts at a sentinel no fan mode can equal so the
  /// first render writes the label and glyph whatever the state is.
  std::string drawn_mode_label_, drawn_fan_label_{"\x01"};
  std::string drawn_mode_icon_, drawn_mode_icon2_;
  /// render_temperature_:
  std::string drawn_temp_int_, drawn_temp_dec_;
  /// render_action_ (caches the RAW pushed action; capitalize_ runs only
  /// when it changed, and "--" for the empty initial state is the label's
  /// creation text):
  std::string drawn_action_;
  /// warn_fit (the last report logged; the warning re-fires only when the
  /// text/box/font combination changes again):
  std::string warned_fit_;
  /// render_focus_if_changed_ (the gate; render_focus_ itself stays uncached
  /// as a unit — it only runs when the gate fires):
  bool focus_drawn_{false};
  Control drawn_focus_{Control::MODE};
  UiState drawn_state_{UiState::IDLE};
  std::string drawn_focus_mode_;  ///< render_focus_ also tints the mode icon
};

}  // namespace esphome::climate_display
