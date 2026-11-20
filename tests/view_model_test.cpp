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
#include <vector>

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
/// Controls in cycle order: [TARGET, MODE].
static ecd::ClimateViewModel make_heat() {
  ecd::ClimateViewModel vm;  // defaults: step 0.5, range [10, 30]
  vm.set_hvac_modes({"off", "heat", "cool"});
  vm.set_mode("heat");
  vm.set_current_temperature(21.0f);
  vm.set_temperature(22.0f);
  vm.set_target_low(18.0f);
  vm.set_target_high(26.0f);
  vm.set_connected(true);
  return vm;
}

/// The selection cycle's control order, walked through the public input
/// (control_order() is private to the model): the first rotation highlights
/// the first control, further rotations cycle until the cycle closes.
static std::vector<ecd::Control> cycled_controls(ecd::ClimateViewModel &vm, uint32_t now) {
  std::vector<ecd::Control> seen;
  vm.encoder_tick(1, now);  // IDLE -> HIGHLIGHT on the first control
  do {
    seen.push_back(vm.focus());
    vm.encoder_tick(1, ++now);
  } while (vm.focus() != seen.front() && seen.size() < 5);
  return seen;
}

/// Drive an interaction: rotate from IDLE to a control, then press to select.
static void select(ecd::ClimateViewModel &vm, ecd::Control control, uint32_t now) {
  vm.encoder_tick(1, now);  // IDLE -> HIGHLIGHT on the first control
  for (int i = 0; i < 4 && vm.focus() != control; i++)
    vm.encoder_tick(1, now + 1);  // cycle the highlight
  vm.press(now + 10);
  CHECK(vm.ui_state() == ecd::UiState::SELECTED);
  CHECK(vm.focus() == control);  // a control missing from the cycle fails here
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

// --- standby: 5 min without input dims the display; any input wakes to IDLE ---

static void test_standby_timeout_and_encoder_wake() {
  auto vm = make_heat();  // default standby timeout: 5 min, no input yet
  vm.tick(299999);
  CHECK(!vm.standby());
  vm.tick(300001);
  CHECK(vm.standby());
  CHECK(vm.ui_state() == ecd::UiState::IDLE);

  // The wake rotation is consumed: it wakes to IDLE, no highlight starts.
  vm.encoder_tick(1, 301000);
  CHECK(!vm.standby());
  CHECK(vm.ui_state() == ecd::UiState::IDLE);
  // The next rotation drives the interaction as usual.
  vm.encoder_tick(1, 301100);
  CHECK(vm.ui_state() == ecd::UiState::HIGHLIGHT);
  CHECK(vm.focus() == ecd::Control::TARGET);
}

static void test_standby_press_wake_reanchors() {
  auto vm = make_heat();
  vm.tick(300001);
  CHECK(vm.standby());
  const auto intent = vm.press(300500);
  CHECK(intent.empty());
  CHECK(!vm.standby());
  CHECK(vm.ui_state() == ecd::UiState::IDLE);
  // The wake input re-anchors the timeout: not standby again until 5 min later.
  vm.tick(600000);  // 299.5 s after the wake
  CHECK(!vm.standby());
  vm.tick(600501);  // 300.001 s after the wake
  CHECK(vm.standby());
}

static void test_standby_wake_forces_idle_mid_interaction() {
  // A standby timeout shorter than the 30 s idle timeout can arrive while a
  // control is selected; waking still lands on IDLE.
  auto vm = make_heat();
  vm.set_standby_timeout(1000);
  select(vm, ecd::Control::TARGET, 0);
  vm.tick(1100);
  CHECK(vm.standby());
  vm.encoder_tick(1, 1200);
  CHECK(!vm.standby());
  CHECK(vm.ui_state() == ecd::UiState::IDLE);
}

static void test_standby_disabled_and_state_pushes_no_reset() {
  auto vm = make_heat();
  // HA state pushes are not input: they must not re-anchor the standby timer.
  vm.set_current_temperature(21.5f);
  vm.tick(300001);
  CHECK(vm.standby());

  auto off_vm = make_heat();
  off_vm.set_standby_timeout(0);  // disabled
  off_vm.tick(10000000);
  CHECK(!off_vm.standby());
}

// --- backlight brightness: 0-255 levels, clamped, unset active = -1 ---

static void test_brightness_levels() {
  auto vm = make_heat();
  CHECK(vm.active_brightness() == -1);  // unset until config/entity feeds it
  CHECK(vm.standby_brightness() == 51);  // the schema default (20% of 255)

  vm.set_standby_brightness(999);  // entity payloads are clamped, not rejected
  CHECK(vm.standby_brightness() == 255);  // (no active level set: no cap)

  vm.set_active_brightness(200);
  CHECK(vm.active_brightness() == 200);
  vm.set_active_brightness(-40);
  CHECK(vm.active_brightness() == 0);  // (the unset sentinel is never reachable via setters)

  // A same-level push (entities report often) must not bump the version.
  const uint32_t version = vm.version();
  vm.set_active_brightness(0);
  vm.set_standby_brightness(255);
  CHECK(vm.version() == version);
  vm.set_standby_brightness(254);
  CHECK(vm.version() == version + 1);
}

static void test_standby_brightness_never_exceeds_active() {
  auto vm = make_heat();
  vm.set_active_brightness(100);
  vm.set_standby_brightness(150);  // an entity push inverting the pair
  CHECK(vm.standby_brightness() == 100);  // effective level capped at active
  vm.set_active_brightness(200);
  CHECK(vm.standby_brightness() == 150);  // raw value kept: raising active uncaps
  vm.set_standby_brightness(50);
  CHECK(vm.standby_brightness() == 50);  // below the cap: untouched
  vm.set_standby_brightness(200);
  CHECK(vm.standby_brightness() == 200);  // equal to active: allowed

  // Cap holds whatever order the values arrive in and whichever is entity-fed.
  auto other = make_heat();
  other.set_standby_brightness(180);
  CHECK(other.standby_brightness() == 180);  // active still unset: no cap
  other.set_active_brightness(90);
  CHECK(other.standby_brightness() == 90);
}

// --- heat_cool: the LOW/HIGH pair clamps to one step apart (the other half
// of the clamp matrix; make_heat seeds low 18 / high 26, step 0.5) ---

static ecd::ClimateViewModel make_heat_cool() {
  auto vm = make_heat();
  vm.set_mode("heat_cool");
  return vm;
}

static void test_heat_cool_pair_clamps_below_high() {
  auto cycle_vm = make_heat_cool();
  const auto cycle = cycled_controls(cycle_vm, 0);  // the heat_cool control set
  CHECK((cycle == std::vector<ecd::Control>{ecd::Control::LOW, ecd::Control::HIGH, ecd::Control::MODE}));
  auto vm = make_heat_cool();
  select(vm, ecd::Control::LOW, 0);
  vm.encoder_tick(20, 30);  // +10.0 from 18.0: range max is 30, pair max is high - step
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::LOW), 25.5f));
  const auto intent = vm.tick(540);
  CHECK(intent.type == ecd::ClimateViewModel::Intent::Type::SET_TARGET_LOW);
  CHECK(nearly(intent.value, 25.5f));
}

static void test_heat_cool_pair_clamps_above_low() {
  auto vm = make_heat_cool();
  select(vm, ecd::Control::HIGH, 0);
  vm.encoder_tick(-20, 30);  // -10.0 from 26.0: pair min is low + step
  const auto intent = vm.tick(540);
  CHECK(intent.type == ecd::ClimateViewModel::Intent::Type::SET_TARGET_HIGH);
  CHECK(nearly(intent.value, 18.5f));
}

// --- the fan control: exists only with fan modes, cycles fan_modes, wraps ---

static ecd::ClimateViewModel make_with_fan() {
  auto vm = make_heat();
  vm.set_fan_modes({"off", "low", "high"});
  vm.set_fan_mode("off");
  return vm;
}

static void test_fan_card_commit_cycles_and_previews_fan_modes() {
  auto cycle_vm = make_with_fan();
  const auto cycle = cycled_controls(cycle_vm, 0);
  CHECK(cycle.size() == 3 && cycle[2] == ecd::Control::FAN);  // the fan card joins the cycle (last)
  auto vm = make_with_fan();
  select(vm, ecd::Control::FAN, 0);
  vm.encoder_tick(1, 30);
  CHECK(vm.displayed_fan_mode() == "low");  // live preview of the mode to be sent
  const auto intent = vm.tick(540);
  CHECK(intent.type == ecd::ClimateViewModel::Intent::Type::SET_FAN_MODE);
  CHECK(intent.mode == "low");
}

static void test_fan_mode_cycle_wraps_both_ways() {
  {
    auto vm = make_with_fan();
    vm.set_fan_mode("high");
    select(vm, ecd::Control::FAN, 0);
    vm.encoder_tick(1, 30);
    CHECK(vm.displayed_fan_mode() == "off");  // forward wrap
    const auto intent = vm.tick(540);
    CHECK(intent.mode == "off");
  }
  {
    auto vm = make_with_fan();  // fan_mode "off"
    select(vm, ecd::Control::FAN, 0);
    vm.encoder_tick(-1, 30);
    CHECK(vm.displayed_fan_mode() == "high");  // backward wrap
    const auto intent = vm.tick(540);
    CHECK(intent.mode == "high");
  }
}

static void test_mode_cycle_wraps_and_previews() {
  {
    auto vm = make_heat();  // modes {off, heat, cool}, current heat
    select(vm, ecd::Control::MODE, 0);
    vm.encoder_tick(2, 30);  // heat -> cool -> off
    CHECK(vm.displayed_mode() == "off");  // preview advances by the pending ticks
    const auto intent = vm.tick(540);
    CHECK(intent.type == ecd::ClimateViewModel::Intent::Type::SET_HVAC_MODE);
    CHECK(intent.mode == "off");
  }
  {
    auto vm = make_heat();
    vm.set_mode("off");
    select(vm, ecd::Control::MODE, 0);
    vm.encoder_tick(-1, 30);  // off -> cool (backward wrap)
    const auto intent = vm.tick(540);
    CHECK(intent.mode == "cool");
  }
}

// --- rotation directions: IDLE starts on the first/last control, cycling
// wraps both ways ---

static void test_reverse_rotation_highlights_last_control() {
  auto vm = make_heat();  // order [TARGET, MODE]
  vm.encoder_tick(-1, 0);
  CHECK(vm.ui_state() == ecd::UiState::HIGHLIGHT);
  CHECK(vm.focus() == ecd::Control::MODE);     // order.back()
  vm.encoder_tick(-1, 5);
  CHECK(vm.focus() == ecd::Control::TARGET);
  vm.encoder_tick(-1, 10);
  CHECK(vm.focus() == ecd::Control::MODE);  // wrapped
}

static void test_press_in_idle_does_nothing() {
  auto vm = make_heat();
  const auto intent = vm.press(0);
  CHECK(intent.empty());
  CHECK(vm.ui_state() == ecd::UiState::IDLE);
}

// --- the mock simulation (mock: true): it is what the panel test configs and
// the screenshot regression gate run, so pin its seed and its drift/action
// derivation ---

static void test_mock_seeds_a_heating_state_and_drifts_toward_target() {
  ecd::ClimateViewModel vm;
  vm.set_hvac_modes({"off", "heat", "cool", "heat_cool"});
  vm.start_mock();
  CHECK(nearly(vm.current_temperature(), 21.5f));
  CHECK(vm.displayed_mode() == "heat");
  CHECK(nearly(vm.temperature(), 24.0f));
  CHECK(vm.hvac_action() == "heating");
  vm.mock_tick();  // below target (24.0) -> warms by MOCK_STEP
  CHECK(nearly(vm.current_temperature(), 21.6f));
  CHECK(vm.hvac_action() == "heating");
}

static void test_mock_cool_mode_chills_and_reports_cooling() {
  ecd::ClimateViewModel vm;
  vm.set_hvac_modes({"off", "heat", "cool", "heat_cool"});
  vm.start_mock();
  vm.set_mode("cool");
  vm.set_temperature(18.0f);  // above target -> chills
  vm.mock_tick();
  CHECK(nearly(vm.current_temperature(), 21.4f));
  CHECK(vm.hvac_action() == "cooling");
}

static void test_mock_heat_cool_inside_band_is_idle() {
  ecd::ClimateViewModel vm;
  vm.set_hvac_modes({"off", "heat", "cool", "heat_cool"});
  vm.start_mock();  // low 18.0, high 26.0, current 21.5: inside the band
  vm.set_mode("heat_cool");
  vm.mock_tick();
  CHECK(nearly(vm.current_temperature(), 21.5f));  // no movement inside the band
  CHECK(vm.hvac_action() == "idle");               // pins the glow-hidden variant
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
  test_standby_timeout_and_encoder_wake();
  test_standby_press_wake_reanchors();
  test_standby_wake_forces_idle_mid_interaction();
  test_standby_disabled_and_state_pushes_no_reset();
  test_brightness_levels();
  test_standby_brightness_never_exceeds_active();
  test_heat_cool_pair_clamps_below_high();
  test_heat_cool_pair_clamps_above_low();
  test_fan_card_commit_cycles_and_previews_fan_modes();
  test_fan_mode_cycle_wraps_both_ways();
  test_mode_cycle_wraps_and_previews();
  test_reverse_rotation_highlights_last_control();
  test_press_in_idle_does_nothing();
  test_mock_seeds_a_heating_state_and_drifts_toward_target();
  test_mock_cool_mode_chills_and_reports_cooling();
  test_mock_heat_cool_inside_band_is_idle();
  test_nan_pushes_are_ignored();
  if (failures == 0) {
    std::printf("all view model tests passed\n");
    return 0;
  }
  std::printf("%d failure(s)\n", failures);
  return 1;
}
