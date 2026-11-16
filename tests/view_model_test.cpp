// Host tests for ClimateViewModel - the view model is pure C++ (no ESPHome /
// LVGL), so these compile and run directly on the host:
//
//   clang++ -std=c++17 -I components/climate_display tests/view_model_test.cpp \
//       components/climate_display/view_model.cpp -o /tmp/view_model_test && \
//   /tmp/view_model_test

#include "view_model.h"

#include <cmath>
#include <cstdio>
#include <string>

namespace ecd = esphome::climate_display;

static int failures = 0;

#define CHECK(cond)                                                                        \
  do {                                                                                     \
    if (!(cond)) {                                                                         \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                          \
      failures++;                                                                          \
    }                                                                                      \
  } while (false)

static bool nearly(float a, float b) { return std::fabs(a - b) < 0.01f; }

/// A heat-mode view model: 21.0 current, target 22.0, connected, no fan modes.
/// Controls in cycle order: [MODE, TARGET].
static ecd::ClimateViewModel make_heat() {
  ecd::ClimateViewModel vm;
  vm.set_config({});  // step 0.5, range [10, 30]
  vm.set_hvac_modes({"off", "heat", "cool"});
  vm.set_mode("heat");
  vm.set_current_temperature(21.0f);
  vm.set_temperature(22.0f);
  vm.set_target_low(18.0f);
  vm.set_target_high(26.0f);
  vm.set_connected(true);
  return vm;
}

/// Drive an interaction: rotate from IDLE to a control, then press to select.
static void select(ecd::ClimateViewModel &vm, ecd::Control control, uint32_t now) {
  const auto order = vm.control_order();
  size_t target_index = 0;
  for (size_t i = 0; i < order.size(); i++) {
    if (order[i] == control)
      target_index = i;
  }
  vm.encoder_tick(1, now);  // IDLE -> HIGHLIGHT on the first control
  for (size_t i = 0; i < target_index; i++)
    vm.encoder_tick(1, now + 1);  // cycle the highlight
  vm.press(now + 10);
  CHECK(vm.ui_state() == ecd::UiState::SELECTED);
  CHECK(vm.focus() == control);
}

// --- A2: a mode push remapping the focus must drop in-flight encoder ticks ---

static void test_mode_push_mid_debounce_drops_debounced_commit() {
  auto vm = make_heat();
  select(vm, ecd::Control::TARGET, 0);
  vm.encoder_tick(3, 30);  // dialed 3 ticks into TARGET, inside the debounce
  CHECK(vm.ui_state() == ecd::UiState::SELECTED);
  CHECK(vm.focus() == ecd::Control::TARGET);

  vm.set_mode("heat_cool");  // HA pushes a mode change mid-debounce
  CHECK(vm.ui_state() == ecd::UiState::SELECTED);  // interaction is untouched
  CHECK(vm.focus() == ecd::Control::HIGH);         // focus remapped
  // The preview must not leak to the new control either:
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::HIGH), 26.0f));
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::LOW), 18.0f));

  const auto intent = vm.tick(540);  // debounce expires
  CHECK(intent.empty());             // ... and nothing commits
}

static void test_mode_push_mid_debounce_drops_press_commit() {
  auto vm = make_heat();
  select(vm, ecd::Control::TARGET, 0);
  vm.encoder_tick(2, 30);
  vm.set_mode("heat_cool");  // remaps TARGET -> HIGH
  const auto intent = vm.press(40);  // unselect commits against current focus
  CHECK(intent.empty());
}

static void test_mode_push_to_setpointless_mode_drops_mode_cycle() {
  auto vm = make_heat();
  select(vm, ecd::Control::TARGET, 0);
  vm.encoder_tick(3, 30);
  vm.set_mode("off");  // no setpoint control: focus remaps to MODE
  CHECK(vm.focus() == ecd::Control::MODE);
  // Without the fix the stale setpoint ticks would commit as a *mode* change.
  CHECK(vm.displayed_mode() == "off");
  const auto intent = vm.tick(540);
  CHECK(intent.empty());
}

// --- regressions: the ordinary write paths keep working ----------------------

static void test_debounced_setpoint_commit() {
  auto vm = make_heat();
  select(vm, ecd::Control::TARGET, 0);
  vm.encoder_tick(3, 30);
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::TARGET), 23.5f));  // live preview
  const auto intent = vm.tick(540);
  CHECK(intent.type == ecd::ClimateViewModel::Intent::Type::SET_TEMPERATURE);
  CHECK(nearly(intent.value, 23.5f));
  // The model stays authoritative only from HA's echo: the displayed value
  // drops back to the pushed 22.0 until that arrives.
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::TARGET), 22.0f));
}

static void test_press_commit_keeps_dialed_value() {
  auto vm = make_heat();
  select(vm, ecd::Control::TARGET, 0);
  vm.encoder_tick(2, 30);
  const auto intent = vm.press(40);  // quick unselect must not revert the dial
  CHECK(intent.type == ecd::ClimateViewModel::Intent::Type::SET_TEMPERATURE);
  CHECK(nearly(intent.value, 23.0f));
  CHECK(vm.ui_state() == ecd::UiState::HIGHLIGHT);
}

static void test_mode_card_commit() {
  auto vm = make_heat();
  select(vm, ecd::Control::MODE, 0);
  vm.encoder_tick(1, 30);
  const auto intent = vm.tick(540);
  CHECK(intent.type == ecd::ClimateViewModel::Intent::Type::SET_HVAC_MODE);
  CHECK(intent.mode == "cool");
}

static void test_setpoint_clamped_to_range() {
  auto vm = make_heat();
  select(vm, ecd::Control::TARGET, 0);
  vm.encoder_tick(20, 30);  // +10.0 -> clamps to max 30
  const auto intent = vm.tick(540);
  CHECK(intent.type == ecd::ClimateViewModel::Intent::Type::SET_TEMPERATURE);
  CHECK(nearly(intent.value, 30.0f));
}

static void test_unconnected_still_commits_without_preview() {
  auto vm = make_heat();
  vm.set_connected(false);
  select(vm, ecd::Control::TARGET, 0);
  vm.encoder_tick(2, 30);
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::TARGET), 22.0f));  // no preview
  const auto intent = vm.tick(540);                                  // commit still goes out
  CHECK(intent.type == ecd::ClimateViewModel::Intent::Type::SET_TEMPERATURE);
  CHECK(nearly(intent.value, 23.0f));
}

static void test_idle_timeout() {
  auto vm = make_heat();
  select(vm, ecd::Control::TARGET, 0);
  vm.encoder_tick(1, 30);
  const auto intent = vm.tick(30030);  // debounce AND idle timeout both due
  CHECK(intent.type == ecd::ClimateViewModel::Intent::Type::SET_TEMPERATURE);
  CHECK(vm.ui_state() == ecd::UiState::IDLE);
}

// --- A12: NaN payloads (HA serializes a NaN float attribute as "nan",
// which strtof parses) must not poison the climate state ---

static void test_nan_pushes_are_ignored() {
  auto vm = make_heat();
  const uint32_t version = vm.version();
  vm.set_current_temperature(NAN);
  vm.set_temperature(NAN);
  vm.set_target_low(NAN);
  vm.set_target_high(NAN);
  vm.set_min_temperature(NAN);
  vm.set_max_temperature(NAN);
  CHECK(vm.version() == version);  // no state change: no re-render is triggered
  CHECK(nearly(vm.current_temperature(), 21.0f));
  CHECK(nearly(vm.temperature(), 22.0f));
  CHECK(nearly(vm.target_low(), 18.0f));
  CHECK(nearly(vm.target_high(), 26.0f));
  CHECK(nearly(vm.min_temperature(), 10.0f));
  CHECK(nearly(vm.max_temperature(), 30.0f));
  CHECK(vm.temperature_valid());
  CHECK(vm.target_low_valid());
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::TARGET), 22.0f));
}

int main() {
  test_mode_push_mid_debounce_drops_debounced_commit();
  test_mode_push_mid_debounce_drops_press_commit();
  test_mode_push_to_setpointless_mode_drops_mode_cycle();
  test_debounced_setpoint_commit();
  test_press_commit_keeps_dialed_value();
  test_mode_card_commit();
  test_setpoint_clamped_to_range();
  test_unconnected_still_commits_without_preview();
  test_idle_timeout();
  test_nan_pushes_are_ignored();
  if (failures == 0) {
    std::printf("all view model tests passed\n");
    return 0;
  }
  std::printf("%d failure(s)\n", failures);
  return 1;
}
