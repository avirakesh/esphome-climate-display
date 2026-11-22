#include "dial_geometry.h"

#include <algorithm>

namespace esphome::climate_display {

namespace {

/// The panel size the design constants below were tuned on. Scaling is
/// integer (design * base / 480): exact at the design base, deterministic
/// everywhere else.
constexpr int32_t DESIGN_BASE = 480;

constexpr int32_t scaled(int32_t design, int32_t base) { return design * base / DESIGN_BASE; }

/// Like scaled(), but never below 1: strokes (ring, outlines) must stay
/// visible at small sizes.
constexpr int32_t scaled_min_one(int32_t design, int32_t base) {
  const int32_t v = design * base / DESIGN_BASE;
  return v < 1 ? 1 : v;
}

/// Focus-outline widths: never below the design width. Linear scaling at
/// sub-design boxes thins the outlines to 1-2 px, where the focus cue stops
/// reading (verified on the 360 px CrowPanel 1.46"). The 480 design base is
/// unchanged; larger boxes still scale up.
constexpr int32_t scaled_outline(int32_t design, int32_t base) {
  const int32_t v = design * base / DESIGN_BASE;
  return v < design ? design : v;
}

}  // namespace

DialGeometry DialGeometry::from_base(int32_t base) { return from_box(base, base); }

DialGeometry DialGeometry::from_box(int32_t w, int32_t h) {
  // Degenerate box: stay constructible (LVGL clamps visually); the geometry
  // only ever needs to be coherent, not pretty.
  w = std::max<int32_t>(1, w);
  h = std::max<int32_t>(1, h);
  const int32_t base = std::min(w, h);

  DialGeometry g{};
  g.base = base;
  g.panel_w = w;
  g.panel_h = h;

  g.dial_size = scaled(420, base);
  g.ring_width = scaled_min_one(22, base);
  g.ring_radius = (g.dial_size - g.ring_width) / 2;
  g.handle_size = scaled_min_one(34, base);
  g.handle_ring_width = scaled_min_one(5, base);
  // About 60% of the handle's white face (14 of the 24 px disc left inside
  // the ring strokes at the design base), never wider than that disc; in
  // degenerate boxes the 1 floor simply fills the (1 px) handle.
  g.handle_dot_size = std::max<int32_t>(1, std::min(scaled(14, base),
                                                    g.handle_size - 2 * g.handle_ring_width));
  // The pip tracks the ring width (slightly inside it), not its own scale.
  // NB: <int32_t> spelled explicitly: ESP-IDF maps int32_t to long, so bare
  // literals would not deduce a common type.
  g.pip_size = std::max<int32_t>(1, g.ring_width - scaled(4, base));
  g.pip_core_radius = scaled_min_one(3, base);

  g.action_y = -scaled(87, base);  // fallbacks: used only without font ink
  g.target_y = scaled(89, base);   // metrics (see action_ink_gap below)
  g.action_ink_gap = scaled(41, base);
  g.target_ink_gap = scaled(45, base);
  g.digit_letter_space = scaled(5, base);

  g.card_w = scaled(92, base);
  g.fan_card_w = scaled(134, base);
  g.card_h = scaled(52, base);
  g.card_radius = scaled(14, base);
  g.mode_card_x = scaled(73, base);
  g.fan_card_x = scaled(52, base);
  g.card_y = g.ring_radius - scaled(34, base);  // in the dial's bottom gap
  g.card_pad_column = scaled(6, base);
  g.outline_selected_w = scaled_outline(3, base);
  g.outline_selected_pad = scaled(3, base);
  g.outline_highlight_card_w = scaled_outline(2, base);
  g.outline_highlight_card_pad = scaled(2, base);
  g.outline_highlight_handle_w = scaled_outline(3, base);
  g.outline_highlight_handle_pad = scaled(2, base);

  g.pill_h = scaled(28, base);
  g.pill_radius = scaled(14, base);
  g.pill_pad = scaled(6, base);
  g.pill_top_y = scaled(8, base);

  // The glow vignette spans from the track's inner edge to just past the
  // panel's half-size; the bands keep a full outer radius and shrink inwards
  // (their opacities stack; see dial_view.cpp).
  g.glow_outer = (std::max(g.panel_w, g.panel_h) + 2) / 2;
  const int32_t track_inner = g.ring_radius - g.ring_width / 2;
  const int32_t span = std::max<int32_t>(1, g.glow_outer - track_inner);
  const int32_t step = (span - scaled_min_one(4, base)) / (GLOW_BAND_COUNT - 1);
  for (int i = 0; i < GLOW_BAND_COUNT; i++)
    g.glow_band_width[i] = std::max<int32_t>(1, span - i * step);

  return g;
}

}  // namespace esphome::climate_display
