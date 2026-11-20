#pragma once

#include <cstdint>

namespace esphome::climate_display {

/// The base size (px) the widget starts out laid out for: the codegen
/// emits this define with the panel's actual base (the smaller LVGL
/// display dimension) when it can resolve it statically; the fallback
/// keeps the design size, which is also what the host tests build
/// against. The runtime corrective (DialView::apply_box_) covers any box
/// the seed cannot predict.
#ifndef CLIMATE_DISPLAY_BASE_SIZE
#define CLIMATE_DISPLAY_BASE_SIZE 480
#endif

/// Every pixel dimension the dial view needs, derived from a base size by
/// scaling the constants of the 480 px reference design (at that base every
/// value reproduces the original hard-coded constant exactly). Pure C++ (no
/// LVGL/ESPHome headers), so it is host-testable (see tests/).
struct DialGeometry {
  /// The 8 stacked solid bands of the baked state-glow vignette (see
  /// dial_view.cpp: the opacities are not a geometry property).
  static constexpr int GLOW_BAND_COUNT = 8;

  int32_t base;     ///< the reference dimension: min(panel width, height)
  int32_t panel_w;  ///< the background bake size (the widget's box)
  int32_t panel_h;

  /// The 270-degree dial ring. The arc is drawn inwards from the object's
  /// outer size (the ring spans half_size - width .. half_size), so the ring
  /// path - and the setpoint handles / temperature pip - sit at
  /// ring_radius = half_size - width / 2.
  int32_t dial_size;
  int32_t ring_width;
  int32_t ring_radius;
  int32_t handle_size;
  int32_t handle_ring_width;
  /// The colored dot at a setpoint handle's center (shown while its control
  /// is HIGHLIGHTED or SELECTED; the handle's ring color). Clamped to the
  /// handle's white inner disc so it never reaches the ring.
  int32_t handle_dot_size;
  /// The current-temperature pip: a soft-edged dot slightly smaller than
  /// the track width; pip_core_radius is its gradient's fully opaque core.
  int32_t pip_size;
  int32_t pip_core_radius;

  /// Center-stack positions, relative to the widget center (LV_ALIGN_CENTER):
  /// the HVAC action above the current temperature, the target row below it
  /// (the temperature group is centered on the dial).
  int32_t action_y;   ///< fallback for DialView::action_y_ (no font metrics)
  int32_t target_y;   ///< fallback for DialView::target_y_ (no font metrics)
  /// Center-stack ink gaps (design constants, measured from the reference):
  /// action ink bottom -> digits ink top, and digits ink bottom -> target ink
  /// top. The label positions derive from these plus the fonts' actual ink
  /// metrics (DialView::action_y_ / target_y_), so the vertical rhythm holds
  /// when the user's font sizes do not scale exactly with the dial (fonts'
  /// line-height-to-size ratios are not equal across sizes and families).
  int32_t action_ink_gap;
  int32_t target_ink_gap;
  /// The inter-digit gap of the large temperature digits (the reference's
  /// digits sit looser than the font's natural tracking).
  int32_t digit_letter_space;

  /// Mode/fan cards in the dial's bottom gap (rounded rectangles). The fan
  /// card is wider than the mode card (it holds the fan glyph plus the mode
  /// word), and the x offsets center the unequal pair as a block; card_y
  /// keeps the cards in the dial's bottom gap, clear of the ring's end caps.
  int32_t card_w;
  int32_t fan_card_w;
  int32_t card_h;
  int32_t card_radius;
  int32_t mode_card_x;  ///< mode at -X (the reference's "-" position)
  int32_t fan_card_x;   ///< fan at +X (the reference's "+" position)
  int32_t card_y;
  /// The glyph/text column gap inside the cards.
  int32_t card_pad_column;
  /// Size pop (px added to width and height) for a setpoint handle while its
  /// control is focused (HIGHLIGHTED, kept while SELECTED - selection adds
  /// the colored center dot, not more size).
  int32_t handle_grow_highlight;
  /// Focus outlines: widths and pads per focus state and object kind
  /// (cards vs handles - handles sit on the dark ring, where a faint outline
  /// reads as nothing, so they get a heavier ring plus the size pop).
  int32_t outline_selected_w;
  int32_t outline_selected_pad;
  int32_t outline_highlight_card_w;
  int32_t outline_highlight_card_pad;
  int32_t outline_highlight_handle_w;
  int32_t outline_highlight_handle_pad;

  /// The "HA offline" pill (a rounded rectangle at the panel top).
  int32_t pill_h;
  int32_t pill_radius;
  int32_t pill_pad;
  int32_t pill_top_y;

  /// The state glow: GLOW_BAND_COUNT concentric bands, all ending at
  /// glow_outer (just past the panel's half-size) and stacked from the
  /// track's inner edge outwards - the band widths run from the full span
  /// down to a narrow outer band.
  int32_t glow_outer;
  int32_t glow_band_width[GLOW_BAND_COUNT];

  /// Build the geometry for a square panel of ``base`` px (the build-time
  /// seed from CLIMATE_DISPLAY_BASE_SIZE).
  static DialGeometry from_base(int32_t base);
  /// Build the geometry for a ``w`` x ``h`` widget box: the dial in-scribes
  /// the smaller dimension and centers on the box, while the background
  /// bake covers the whole box (rect corners simply carry no glow tint).
  static DialGeometry from_box(int32_t w, int32_t h);
};

}  // namespace esphome::climate_display
