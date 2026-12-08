#pragma once

#include <cstddef>

#include "esphome/components/font/font.h"
#include "esphome/components/lvgl/lvgl_esphome.h"

#include "baked_background.h"
#include "center_stack.h"
#include "dial_geometry.h"
#include "view_model.h"

namespace esphome::climate_display {

/// The LVGL view of the thermostat: owns the dial geometry and the dial
/// objects (the zone arcs, the current-temperature pip, the setpoint
/// handles, the mode/fan cards), and renders the view model state. The
/// center stack (action/temperature/target texts and the offline pill) and
/// the pre-baked background live in their collaborators (center_stack.h,
/// baked_background.h).
class DialView {
 public:
  /// Build all LVGL objects inside ``parent``.
  void attach(lv_obj_t *parent);
  /// Pre-rotate the whole widget (background bake and live objects alike)
  /// by signed degrees, clockwise positive, to cancel a glass seated a few
  /// degrees off in its bezel. Only called for a non-zero rotation.
  void set_rotation(float degrees);
  /// Nudge the whole widget by (dx, dy) px — the burn-in pixel shift (see
  /// ClimateViewModel::pixel_shift). Style translation (same transform-style
  /// machinery as the rotation tilt compensation, no pivot involved), gated
  /// against the last applied offset because style setters always refresh.
  void set_pixel_shift(int16_t dx, int16_t dy);
  /// Turn on the burn-in wiggle's box correction (mirrors the view model's
  /// pixel-shift interval being non-zero): a settled widget box that lacks
  /// edge clearance is inset before the dial builds on it, because a shift
  /// phase against a panel-flush edge leaves stale un-repainted bands
  /// (troubleshooting/pixel-shift-shows-thin-edge-lines.md).
  void set_wiggle_enabled(bool on) { this->wiggle_enabled_ = on; }
  /// Apply a center-stack font (may arrive after attach); the stack re-lays
  /// out the temperature group. The view re-renders (a font can move text).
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
  /// Compute the zone-arc and delta-highlight spans from the (glide-adjusted)
  /// drawn setpoint temperatures and write them through the gating caches.
  /// Called by render_zones_ and by every glide frame.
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
  /// LV_EVENT_SIZE_CHANGED handler for the parent: records the resolved box
  /// when it differs from the build-time seed. The rebuild itself is
  /// deferred - see poll_pending_box and the pending_*_ fields.
  static void on_size_changed_(lv_event_t *event);
  void apply_box_(int32_t w, int32_t h);
  /// Burn-in wiggle box correction: on the first settled box, inset the
  /// widget on any edge the shift square can move toward when its clearance
  /// is below WIGGLE_EDGE_MARGIN (see poll_pending_box). Returns true when
  /// it resized the widget - the rebuild then waits for the corrected box.
  bool autoinset_wiggle_box_();
  /// Re-render after a font application (no-op before the first render -
  /// codegen emits the font setters after ``set_obj`` may already have
  /// rendered once).
  void re_render_() {
    if (this->vm_ != nullptr)
      this->render(*this->vm_);
  }
  // --- render sections (called by render(), in this order; each owns the
  /// gating caches of the objects it writes — see the cache block below).
  /// The center-stack sections (target row, temperature, action) are
  /// CenterStack's, called from render() directly.
  /// Pip, setpoint handles, target-handle ring color, zone arc spans.
  void render_zones_(const ClimateViewModel &vm, const std::string &mode);
  /// Mode card (icon or label), mode/fan pair layout, fan card text/glyph.
  void render_cards_(const ClimateViewModel &vm, const std::string &mode);
  /// The focus gate: calls render_focus_ only when focus/state/mode moved.
  void render_focus_if_changed_(const ClimateViewModel &vm, const std::string &mode);
  /// Apply or clear the focus outline from the view model state. ``mode`` is
  /// the shared displayed_mode() value (it also tints the mode icon).
  void render_focus_(const ClimateViewModel &vm, const std::string &mode) const;

  lv_obj_t *parent_{nullptr};
  /// Last pixel-shift offsets applied to the parent (gating cache).
  int16_t shift_dx_{0};
  int16_t shift_dy_{0};
  /// Burn-in wiggle active: drives the edge-clearance correction in
  /// poll_pending_box (see set_wiggle_enabled).
  bool wiggle_enabled_{false};
  /// That correction has run once (checked on the first settled box only).
  bool wiggle_inset_done_{false};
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
  /// Pre-baked state background: panel fill, glow vignette and dial track,
  /// one RGB565 draw buf per glow tint shown through one canvas. The design,
  /// the gating (which tint is shown) and the draw-buf lifetime rule live
  /// with the type (baked_background.h).
  BakedBackground bg_;
  /// Heat-zone arc: from the dial start to the low setpoint (red).
  lv_obj_t *heat_arc_{nullptr};
  /// Cool-zone arc: from the high setpoint to the dial end (blue).
  lv_obj_t *cool_arc_{nullptr};
  /// Delta highlight arc: the bright ring segment between the displayed
  /// setpoint and the current temperature (the reference screenshot's delta
  /// segment). The rule — when it shows, to which handle, on which zone arc
  /// — is pure view-model state (ClimateViewModel::delta_highlight, host-
  /// tested); it exists only where a colored zone arc lies under the current
  /// temperature, never over the bare track. Tinted per render to the
  /// brighter ring tint of the zone it rides (heat red / cool blue), so it
  /// reads as a brighter section of that zone arc. Drawn above the zone
  /// arcs, below the pip and the setpoint handles; its endpoints follow the
  /// drawn (glide-adjusted) setpoint temperatures like the zone arcs'.
  lv_obj_t *delta_arc_{nullptr};
  /// Current-temperature pip on the ring (translucent, above the zone arcs,
  /// below the setpoint handles). Hidden until a current temperature exists.
  lv_obj_t *pip_current_{nullptr};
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
  /// current temperature, the target row below it, and the offline pill.
  /// Objects, fonts, text caches and the font-metric-derived placement are
  /// the collaborator's (center_stack.h); the design colors arrive at
  /// attach.
  CenterStack stack_;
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

  /// Card label font (optional).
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
  /// INVARIANT: each struct below is written by exactly one owner (named on
  /// it), because a second writer beside the cache desyncs it - a raw flag
  /// write the cache does not see makes the owner skip the write that would
  /// undo it (place_ring_dot_ in dial_view.cpp is a worked example).
  struct RingDotState {
    bool valid{false};  ///< unset sentinel: the first render always writes
    bool visible{false};
    float temp{0.0f}, vmin{0.0f}, vmax{0.0f};  ///< the placement inputs
  };
  /// render_zones_ (place_ring_dot_'s own cache included):
  struct ZonesCache {
    RingDotState ring_dots[RING_DOT_COUNT] = {};
    int32_t arc_lo{-8}, arc_hi{-8};      ///< zone arc span angles (-8 unreachable)
    int32_t delta_lo{-8}, delta_hi{-8};  ///< delta highlight span angles (-8 unreachable)
    int8_t delta_tint{-1};               ///< delta arc zone tint (1 heat, 0 cool; -1 unset)
    std::string ring_mode;               ///< target-handle ring color source
  };
  /// render_cards_: fan_enabled drives the mode/fan card pairing layout;
  /// mode_label/fan_label cache the RAW mode/fan value, not the formatted
  /// text (card_label_ would allocate per render otherwise, and the text is
  /// a pure function of the raw value; the fan glyph updates with the
  /// fan_label gate - no separate cache). fan_label starts at a sentinel no
  /// fan mode can equal so the first render writes the label and glyph
  /// whatever the state is.
  struct CardsCache {
    bool fan_enabled{false};
    std::string mode_label, fan_label{"\x01"};
    std::string mode_icon, mode_icon2;
  };
  /// render_focus_if_changed_ (the gate; render_focus_ itself stays uncached
  /// as a unit - it only runs when the gate fires):
  struct FocusCache {
    bool drawn{false};
    Control focus{Control::MODE};
    UiState state{UiState::IDLE};
    std::string mode;  ///< render_focus_ also tints the mode icon
  };
  ZonesCache zones_cache_;
  CardsCache cards_cache_;
  FocusCache focus_cache_;
  /// warn_fit (the last report logged; the warning re-fires only when the
  /// text/box/font combination changes again; not a render() cache):
  std::string warned_fit_;
};

}  // namespace esphome::climate_display
