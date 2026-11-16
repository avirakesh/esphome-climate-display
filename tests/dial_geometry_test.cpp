// Host tests for DialGeometry - the geometry is pure C++ (no ESPHome /
// LVGL), so these compile and run directly on the host:
//
//   clang++ -std=c++17 -I components/climate_display tests/dial_geometry_test.cpp \
//       components/climate_display/dial_geometry.cpp -o /tmp/dial_geometry_test && \
//   /tmp/dial_geometry_test

#include "dial_geometry.h"

#include <cstdint>
#include <cstdio>
#include <initializer_list>

namespace ecd = esphome::climate_display;

static int failures = 0;

#define CHECK(cond)                                                                        \
  do {                                                                                     \
    if (!(cond)) {                                                                         \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                          \
      failures++;                                                                          \
    }                                                                                      \
  } while (false)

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
  CHECK(g.pip_size == 18);
  CHECK(g.pip_core_radius == 3);
  CHECK(g.action_y == -87);
  CHECK(g.target_y == 89);
  CHECK(g.digit_letter_space == 5);
  CHECK(g.card_w == 92);
  CHECK(g.fan_card_w == 134);
  CHECK(g.card_h == 52);
  CHECK(g.card_radius == 14);
  CHECK(g.mode_card_x == 73);
  CHECK(g.fan_card_x == 52);
  CHECK(g.card_y == 165);  // ring_radius - 34
  CHECK(g.card_pad_column == 6);
  CHECK(g.handle_grow_highlight == 4);
  CHECK(g.handle_grow_selected == 8);
  CHECK(g.outline_selected_w == 3 && g.outline_selected_pad == 3);
  CHECK(g.outline_highlight_card_w == 2 && g.outline_highlight_card_pad == 2);
  CHECK(g.outline_highlight_handle_w == 3 && g.outline_highlight_handle_pad == 2);
  CHECK(g.pill_h == 28 && g.pill_radius == 14 && g.pill_pad == 6 && g.pill_top_y == 8);
  CHECK(g.glow_outer == 241);
}

// The glow bands must match the original hand-tuned table.
static void test_design_base_glow_bands() {
  const ecd::DialGeometry g = ecd::DialGeometry::from_base(480);
  const int32_t expected[ecd::DialGeometry::GLOW_BAND_COUNT] = {53, 46, 39, 32, 25, 18, 11, 4};
  for (int i = 0; i < ecd::DialGeometry::GLOW_BAND_COUNT; i++)
    CHECK(g.glow_band_width[i] == expected[i]);
  // The innermost band must start at the track's inner edge (199 - 22/2 = 188).
  CHECK(g.glow_outer - g.glow_band_width[0] == g.ring_radius - g.ring_width / 2);
}

// The header's CLIMATE_DISPLAY_BASE_SIZE fallback is the design base: a build
// without the codegen define must lay out exactly like the old hard-coded one.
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
  CHECK(g.glow_outer == 121);  // (240 + 2) / 2
  // Bands: track inner edge 94, span 27, min width 2, step (27-2)/7 = 3.
  const int32_t expected[ecd::DialGeometry::GLOW_BAND_COUNT] = {27, 24, 21, 18, 15, 12, 9, 6};
  for (int i = 0; i < ecd::DialGeometry::GLOW_BAND_COUNT; i++)
    CHECK(g.glow_band_width[i] == expected[i]);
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
    CHECK(g.pip_size >= 1);
    CHECK(g.pip_core_radius >= 1);
    CHECK(g.outline_selected_w >= 1);
    CHECK(g.outline_highlight_card_w >= 1);
    CHECK(g.outline_highlight_handle_w >= 1);
    for (int i = 0; i < ecd::DialGeometry::GLOW_BAND_COUNT; i++)
      CHECK(g.glow_band_width[i] >= 1);
    CHECK(g.glow_outer >= 1);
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
  CHECK(small.glow_outer <= big.glow_outer);
  CHECK(small.handle_grow_highlight <= big.handle_grow_highlight);
}

int main() {
  test_design_base_exact();
  test_design_base_glow_bands();
  test_fallback_define_is_design_base();
  test_half_scale();
  test_degenerate_boxes();
  test_monotone();
  if (failures == 0) {
    std::printf("all dial_geometry tests passed\n");
    return 0;
  }
  std::printf("%d failure(s)\n", failures);
  return 1;
}
