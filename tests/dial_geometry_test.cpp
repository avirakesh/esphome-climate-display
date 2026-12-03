// Host tests for DialGeometry - the geometry is pure C++ (no ESPHome /
// LVGL), so these compile and run directly on the host:
//
//   clang++ -std=c++17 -I components/climate_display tests/dial_geometry_test.cpp \
//       components/climate_display/dial_geometry.cpp -o /tmp/dial_geometry_test && \
//   /tmp/dial_geometry_test

#include "dial_geometry.h"
#include "test_helpers.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <initializer_list>

namespace ecd = esphome::climate_display;

// --- The design base reproduces the original hard-coded constants exactly ---
// These are the literal values dial_view.cpp used before the extraction; any
// change here is a pixel change at 480 (the screenshot regression gate).

static void test_design_base_exact() {
  const ecd::DialGeometry g = ecd::DialGeometry::from_base(480);
  CHECK(g.base == 480);
  CHECK(g.panel_w == 480 && g.panel_h == 480);
  CHECK(g.dial_size == 420);
  CHECK(g.ring_width == 22);
  CHECK(g.ring_radius == 199);
  CHECK(g.handle_size == 34);
  CHECK(g.handle_ring_width == 5);
  CHECK(g.handle_dot_size == 14);
  CHECK(g.pip_size == 18);
  CHECK(g.pip_core_radius == 3);
  CHECK(g.action_y == -87);
  CHECK(g.target_y == 89);
  CHECK(g.action_ink_gap == 41 && g.target_ink_gap == 45);  // center-stack rhythm
  CHECK(g.digit_letter_space == 5);
  CHECK(g.card_w == 92);
  CHECK(g.fan_card_w == 134);
  CHECK(g.card_h == 52);
  CHECK(g.card_radius == 14);
  CHECK(g.mode_card_x == 73);
  CHECK(g.fan_card_x == 52);
  CHECK(g.card_y == 165);  // ring_radius - 34
  CHECK(g.card_pad_column == 6);
  CHECK(g.outline_selected_w == 3 && g.outline_selected_pad == 3);
  CHECK(g.outline_highlight_card_w == 2 && g.outline_highlight_card_pad == 2);
  CHECK(g.outline_highlight_handle_w == 3 && g.outline_highlight_handle_pad == 2);
  CHECK(g.pill_h == 28 && g.pill_radius == 14 && g.pill_pad == 6 && g.pill_top_y == 8);
  CHECK(g.glow_reach == 140);
}

// The glow disks must match the design table: nested filled disks, largest
// first, and the largest must stop short of the track's inner edge
// (199 - 22/2 = 188 at the design base), keeping the ring's inside dark.
static void test_design_base_glow_disks() {
  const ecd::DialGeometry g = ecd::DialGeometry::from_base(480);
  const int32_t expected[ecd::DialGeometry::GLOW_DISK_COUNT] = {140, 121, 102, 83, 64, 45, 26, 7};
  for (int i = 0; i < ecd::DialGeometry::GLOW_DISK_COUNT; i++)
    CHECK(g.glow_disk_radius[i] == expected[i]);
  CHECK(g.glow_reach == g.glow_disk_radius[0]);
  CHECK(g.glow_reach < g.ring_radius - g.ring_width / 2);
}

// The header's CLIMATE_DISPLAY_BASE_SIZE is the design base: the start-up
// layout (before apply_box_ corrects to the real box) must lay out exactly
// like the old hard-coded one.
static void test_fallback_define_is_design_base() {
  CHECK(CLIMATE_DISPLAY_BASE_SIZE == 480);
  const ecd::DialGeometry g = ecd::DialGeometry::from_base(CLIMATE_DISPLAY_BASE_SIZE);
  CHECK(g.dial_size == 420 && g.ring_radius == 199 && g.card_y == 165);
}

// --- Half scale: spot-check the mapping at 240 ---

static void test_half_scale() {
  const ecd::DialGeometry g = ecd::DialGeometry::from_base(240);
  CHECK(g.base == 240);
  CHECK(g.dial_size == 210);  // 420 / 2
  CHECK(g.ring_width == 11);  // 22 / 2
  CHECK(g.ring_radius == 99);  // (210 - 11) / 2
  CHECK(g.pip_size == 9);  // ring_width 11 - scaled(4) 2
  CHECK(g.card_y == 82);  // ring_radius - 34/2
  CHECK(g.action_y == -43);  // -87 / 2 truncates toward zero
  CHECK(g.target_y == 44);
  CHECK(g.action_ink_gap == 20 && g.target_ink_gap == 22);
  CHECK(g.glow_reach == 70);  // scaled(140, 240)
  // Disks: min radius 2, step (70-2)/7 = 9.
  const int32_t expected[ecd::DialGeometry::GLOW_DISK_COUNT] = {70, 61, 52, 43, 34, 25, 16, 7};
  for (int i = 0; i < ecd::DialGeometry::GLOW_DISK_COUNT; i++)
    CHECK(g.glow_disk_radius[i] == expected[i]);
}

// --- Sub-design bases: focus-outline strokes keep the design width ---

// Linear scaling at 360 would thin the outlines to 2/1/2 px - field-reported
// as too faint on the CrowPanel 1.46". Widths keep the 480 values; the pads
// still scale.
static void test_outline_floor_at_subdesign_base() {
  const ecd::DialGeometry g = ecd::DialGeometry::from_base(360);
  CHECK(g.outline_selected_w == 3);
  CHECK(g.outline_highlight_card_w == 2);
  CHECK(g.outline_highlight_handle_w == 3);
  CHECK(g.outline_selected_pad == 2);       // 3 * 360 / 480 = 2.25 -> 2
  CHECK(g.outline_highlight_card_pad == 1);  // 2 * 360 / 480 = 1.5 -> 1
  CHECK(g.outline_highlight_handle_pad == 1);
  // Everything still never exceeds the design width below the design base.
  const ecd::DialGeometry h = ecd::DialGeometry::from_base(240);
  CHECK(h.outline_selected_w == 3 && h.outline_highlight_card_w == 2 && h.outline_highlight_handle_w == 3);
}

// --- Degenerate boxes: constructible, strokes clamped to visible, no
// negative widths reaching LVGL ---

static void test_degenerate_boxes() {
  for (const int32_t base : {0, 1, -5, 10}) {
    const ecd::DialGeometry g = ecd::DialGeometry::from_base(base);
    CHECK(g.base >= 1);
    CHECK(g.panel_w >= 1 && g.panel_h >= 1);
    CHECK(g.ring_width >= 1);
    CHECK(g.handle_ring_width >= 1);
    CHECK(g.handle_dot_size >= 1);
    // The dot must never reach the ring: it is clamped to the handle's
    // white inner disc (with the degenerate 1 px floor filling the handle).
    CHECK(g.handle_dot_size <= std::max<int32_t>(1, g.handle_size - 2 * g.handle_ring_width));
    CHECK(g.pip_size >= 1);
    CHECK(g.pip_core_radius >= 1);
    CHECK(g.outline_selected_w >= 1);
    CHECK(g.outline_highlight_card_w >= 1);
    CHECK(g.outline_highlight_handle_w >= 1);
    for (int i = 0; i < ecd::DialGeometry::GLOW_DISK_COUNT; i++)
      CHECK(g.glow_disk_radius[i] >= 1);
    CHECK(g.glow_reach >= 1);
  }
}

// Scaling is monotone: every positive dimension at 240 is <= the 480 value.
static void test_monotone() {
  const ecd::DialGeometry big = ecd::DialGeometry::from_base(480);
  const ecd::DialGeometry small = ecd::DialGeometry::from_base(240);
  CHECK(small.dial_size <= big.dial_size);
  CHECK(small.ring_width <= big.ring_width);
  CHECK(small.handle_size <= big.handle_size);
  CHECK(small.card_w <= big.card_w);
  CHECK(small.fan_card_w <= big.fan_card_w);
  CHECK(small.pill_h <= big.pill_h);
  CHECK(small.action_ink_gap <= big.action_ink_gap);
  CHECK(small.target_ink_gap <= big.target_ink_gap);
  CHECK(small.glow_reach <= big.glow_reach);
}

// --- from_box: the runtime corrective path's entry ---

// A square box is exactly the from_base result (the seed == resolved-box
// fast path in DialView::apply_box_ compares panel dims; the geometry must
// agree field-by-field when they match).
static void test_from_box_square_equals_from_base() {
  const ecd::DialGeometry a = ecd::DialGeometry::from_box(480, 480);
  const ecd::DialGeometry b = ecd::DialGeometry::from_base(480);
  CHECK(a.base == b.base && a.panel_w == b.panel_w && a.panel_h == b.panel_h);
  CHECK(a.dial_size == b.dial_size && a.ring_radius == b.ring_radius && a.card_y == b.card_y);
  bool disks_equal = true;
  for (int i = 0; i < ecd::DialGeometry::GLOW_DISK_COUNT; i++)
    disks_equal = disks_equal && a.glow_disk_radius[i] == b.glow_disk_radius[i];
  CHECK(disks_equal);
}

// A non-square box: the dial in-scribes the smaller edge, and the glow
// reach scales with that same base (it stays centered and inside).
static void test_from_box_non_square() {
  const ecd::DialGeometry g = ecd::DialGeometry::from_box(480, 400);
  CHECK(g.base == 400);
  CHECK(g.panel_w == 480 && g.panel_h == 400);
  CHECK(g.dial_size == 350);  // 420 scaled by 400
  CHECK(g.ring_width == 18);
  CHECK(g.ring_radius == 166);  // (350 - 18) / 2
  CHECK(g.glow_reach == 116);  // scaled(140, 400)
  // Disks: min radius 3, step (116-3)/7 = 16.
  const int32_t expected[ecd::DialGeometry::GLOW_DISK_COUNT] = {116, 100, 84, 68, 52, 36, 20, 4};
  for (int i = 0; i < ecd::DialGeometry::GLOW_DISK_COUNT; i++)
    CHECK(g.glow_disk_radius[i] == expected[i]);
  // Orientation does not matter: only the bake box swaps with a 90-degree turn.
  const ecd::DialGeometry r = ecd::DialGeometry::from_box(400, 480);
  CHECK(r.base == g.base && r.dial_size == g.dial_size && r.glow_reach == g.glow_reach);
  CHECK(r.panel_w == 400 && r.panel_h == 480);
}

// A degenerate box (LVGL can report one mid-layout) must clamp, not poison.
static void test_from_box_degenerate() {
  const ecd::DialGeometry g = ecd::DialGeometry::from_box(0, -3);
  CHECK(g.panel_w == 1 && g.panel_h == 1 && g.base == 1);
  CHECK(g.ring_width >= 1 && g.pip_size >= 1);
}

int main() {
  test_design_base_exact();
  test_design_base_glow_disks();
  test_fallback_define_is_design_base();
  test_half_scale();
  test_outline_floor_at_subdesign_base();
  test_degenerate_boxes();
  test_monotone();
  test_from_box_square_equals_from_base();
  test_from_box_non_square();
  test_from_box_degenerate();
  return ecdtest::suite_result("dial_geometry");
}
