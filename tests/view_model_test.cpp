// Host tests for ClimateViewModel - the view model is pure C++ (no ESPHome /
// LVGL), so these compile and run directly on the host:
//
//   clang++ -std=c++17 -I components/climate_display tests/view_model_test.cpp \
//       components/climate_display/view_model.cpp -o /tmp/view_model_test && \
//   /tmp/view_model_test

#include "test_helpers.h"
#include "view_model.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace ecd = esphome::climate_display;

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

// --- a HA mode push remapping the focus must drop an in-flight adjust ------

static void test_mode_push_mid_adjust_drops_optimistic() {
  auto vm = make_heat();
  select(vm, ecd::Control::TARGET, 0);
  const auto intent = vm.encoder_tick(3, 30);  // one detent, one commit
  CHECK(intent.type == ecd::ClimateViewModel::Intent::Type::SET_TEMPERATURE);
  CHECK(nearly(intent.value, 23.5f));
  CHECK(vm.ui_state() == ecd::UiState::SELECTED);
  CHECK(vm.focus() == ecd::Control::TARGET);
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::TARGET), 23.5f));  // optimistic

  vm.set_mode("heat_cool");  // HA pushes a mode change before confirming
  CHECK(vm.ui_state() == ecd::UiState::SELECTED);  // interaction is untouched
  CHECK(vm.focus() == ecd::Control::HIGH);         // focus remapped
  // The optimistic override must not leak to the new control either:
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::HIGH), 26.0f));
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::LOW), 18.0f));
}

static void test_mode_push_to_setpointless_mode_drops_adjust() {
  auto vm = make_heat();
  select(vm, ecd::Control::TARGET, 0);
  const auto setpoint = vm.encoder_tick(3, 30);  // commits immediately
  CHECK(setpoint.type == ecd::ClimateViewModel::Intent::Type::SET_TEMPERATURE);
  vm.set_mode("off");  // no setpoint control: focus remaps to MODE
  CHECK(vm.focus() == ecd::Control::MODE);
  CHECK(vm.displayed_mode() == "off");  // no stale mode preview
}

// --- the write path: immediate per-detent commits + optimistic display ------

static void test_immediate_setpoint_commit_and_optimistic_display() {
  auto vm = make_heat();
  select(vm, ecd::Control::TARGET, 0);
  const auto intent = vm.encoder_tick(3, 30);
  CHECK(intent.type == ecd::ClimateViewModel::Intent::Type::SET_TEMPERATURE);
  CHECK(nearly(intent.value, 23.5f));
  // Optimistic: the dialed value stays displayed until HA's echo arrives -
  // no drop back to the stale pushed 22.0 (the round trip is ~1 s).
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::TARGET), 23.5f));
  // The echo (or any HA override of the attribute) ends the optimistic
  // display: the pushed value takes over.
  vm.set_temperature(23.0f);
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::TARGET), 23.0f));
}

static void test_consecutive_detents_build_on_the_optimistic_value() {
  auto vm = make_heat();
  select(vm, ecd::Control::TARGET, 0);
  const auto first = vm.encoder_tick(1, 30);
  CHECK(nearly(first.value, 22.5f));
  // HA hasn't confirmed yet (temperature is still 22.0); the next detent
  // must advance from the displayed 22.5, not the stale 22.0.
  const auto second = vm.encoder_tick(1, 80);
  CHECK(nearly(second.value, 23.0f));
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::TARGET), 23.0f));
}

static void test_press_unselect_keeps_in_flight_value_displayed() {
  auto vm = make_heat();
  select(vm, ecd::Control::TARGET, 0);
  vm.encoder_tick(2, 30);  // commits: 23.0, optimistic
  vm.press(40);            // unselect: HA hasn't confirmed yet
  CHECK(vm.ui_state() == ecd::UiState::HIGHLIGHT);
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::TARGET), 23.0f));
}

static void test_optimistic_dropped_on_focus_change() {
  auto vm = make_heat();
  select(vm, ecd::Control::TARGET, 0);
  vm.encoder_tick(2, 30);  // optimistic 23.0 on TARGET
  vm.press(40);            // unselect (same focus: the override survives)
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::TARGET), 23.0f));
  vm.encoder_tick(1, 50);  // cycle the focus to MODE
  CHECK(vm.focus() == ecd::Control::MODE);
  // The other control's adjust must not keep showing its override.
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::TARGET), 22.0f));
}

static void test_optimistic_dropped_on_disconnect() {
  auto vm = make_heat();
  select(vm, ecd::Control::TARGET, 0);
  vm.encoder_tick(2, 30);  // optimistic 23.0
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::TARGET), 23.0f));
  vm.set_connected(false);  // HA gone: nothing can confirm the write
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::TARGET), 22.0f));
}

static void test_mode_card_commit() {
  auto vm = make_heat();
  select(vm, ecd::Control::MODE, 0);
  const auto intent = vm.encoder_tick(1, 30);
  CHECK(intent.type == ecd::ClimateViewModel::Intent::Type::SET_HVAC_MODE);
  CHECK(intent.mode == "cool");
  CHECK(vm.displayed_mode() == "cool");  // optimistic until HA echoes
  vm.set_mode("cool");                   // the echo replaces it
  CHECK(vm.displayed_mode() == "cool");
}

static void test_setpoint_clamped_to_range() {
  auto vm = make_heat();
  select(vm, ecd::Control::TARGET, 0);
  const auto intent = vm.encoder_tick(20, 30);  // +10.0 -> clamps to max 30
  CHECK(intent.type == ecd::ClimateViewModel::Intent::Type::SET_TEMPERATURE);
  CHECK(nearly(intent.value, 30.0f));
}

static void test_unconnected_commits_without_optimism() {
  auto vm = make_heat();
  vm.set_connected(false);
  select(vm, ecd::Control::TARGET, 0);
  const auto intent = vm.encoder_tick(2, 30);  // commit still goes out
  CHECK(intent.type == ecd::ClimateViewModel::Intent::Type::SET_TEMPERATURE);
  CHECK(nearly(intent.value, 23.0f));
  // ... but the wiring drops it, so the panel must not show it.
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::TARGET), 22.0f));
}

static void test_idle_timeout() {
  auto vm = make_heat();
  select(vm, ecd::Control::TARGET, 0);
  vm.encoder_tick(1, 30);
  vm.tick(30030);  // idle timeout due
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
  vm.press(300500);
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
  const auto intent = vm.encoder_tick(20, 30);  // +10.0 from 18.0: range max is 30, pair max is high - step
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::LOW), 25.5f));
  CHECK(intent.type == ecd::ClimateViewModel::Intent::Type::SET_TARGET_LOW);
  CHECK(nearly(intent.value, 25.5f));
}

static void test_heat_cool_pair_clamps_above_low() {
  auto vm = make_heat_cool();
  select(vm, ecd::Control::HIGH, 0);
  const auto intent = vm.encoder_tick(-20, 30);  // -10.0 from 26.0: pair min is low + step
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

static void test_fan_card_commit_cycles_and_shows_fan_modes() {
  auto cycle_vm = make_with_fan();
  const auto cycle = cycled_controls(cycle_vm, 0);
  CHECK(cycle.size() == 3 && cycle[2] == ecd::Control::FAN);  // the fan card joins the cycle (last)
  auto vm = make_with_fan();
  select(vm, ecd::Control::FAN, 0);
  const auto intent = vm.encoder_tick(1, 30);
  CHECK(intent.type == ecd::ClimateViewModel::Intent::Type::SET_FAN_MODE);
  CHECK(intent.mode == "low");
  CHECK(vm.displayed_fan_mode() == "low");  // optimistic until HA echoes
}

static void test_fan_mode_cycle_wraps_both_ways() {
  {
    auto vm = make_with_fan();
    vm.set_fan_mode("high");
    select(vm, ecd::Control::FAN, 0);
    const auto intent = vm.encoder_tick(1, 30);
    CHECK(vm.displayed_fan_mode() == "off");  // forward wrap
    CHECK(intent.mode == "off");
  }
  {
    auto vm = make_with_fan();  // fan_mode "off"
    select(vm, ecd::Control::FAN, 0);
    const auto intent = vm.encoder_tick(-1, 30);
    CHECK(vm.displayed_fan_mode() == "high");  // backward wrap
    CHECK(intent.mode == "high");
  }
}

static void test_fan_mode_successive_detents_build_on_each_other() {
  auto vm = make_with_fan();  // fan_mode "off": [off, low, high]
  select(vm, ecd::Control::FAN, 0);
  const auto first = vm.encoder_tick(1, 30);
  CHECK(first.mode == "low");
  // No echo in between: the next detent cycles from "low", not "off".
  const auto second = vm.encoder_tick(1, 80);
  CHECK(second.mode == "high");
  CHECK(vm.displayed_fan_mode() == "high");
}

static void test_mode_cycle_wraps_and_shows() {
  {
    auto vm = make_heat();  // modes {off, heat, cool}, current heat
    select(vm, ecd::Control::MODE, 0);
    const auto intent = vm.encoder_tick(2, 30);  // heat -> cool -> off
    CHECK(vm.displayed_mode() == "off");         // the committed mode shows at once
    CHECK(intent.type == ecd::ClimateViewModel::Intent::Type::SET_HVAC_MODE);
    CHECK(intent.mode == "off");
  }
  {
    auto vm = make_heat();
    vm.set_mode("off");
    select(vm, ecd::Control::MODE, 0);
    const auto intent = vm.encoder_tick(-1, 30);  // off -> cool (backward wrap)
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
  vm.press(0);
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

// --- the delta ring highlight: the full case matrix -------------------------
// The rule (ClimateViewModel::delta_highlight) decides WHEN the highlight
// shows, to which handle, and on which zone arc - the view only draws it, so
// the whole matrix is host-testable. The reference rule: the bright segment
// lies between the current temperature and the setpoint it sits off from,
// and only where a colored zone arc lies under the current (never over the
// bare track). make_heat: heat mode, current 21.0, target 22.0, low 18.0,
// high 26.0, connected.

static void test_delta_highlight_heat_below_target() {
  const auto vm = make_heat();
  const auto hl = vm.delta_highlight();
  CHECK(hl && hl->control == ecd::Control::TARGET && hl->heat_side);
}

static void test_delta_highlight_heat_above_target_is_bare_track() {
  auto vm = make_heat();
  vm.set_current_temperature(24.0f);  // above the 22.0 target: heat shows no cool arc
  CHECK(!vm.delta_highlight());       // nothing to light: that span is bare track
  vm.set_current_temperature(22.0f);  // exactly on target: zero gap
  CHECK(!vm.delta_highlight());
}

static void test_delta_highlight_cool_mirrors_heat() {
  auto vm = make_heat();
  vm.set_mode("cool");                // current 21.0 below the cool target: bare track
  CHECK(!vm.delta_highlight());
  vm.set_current_temperature(24.0f);  // above the target: on the cool arc
  const auto hl = vm.delta_highlight();
  CHECK(hl && hl->control == ecd::Control::TARGET && !hl->heat_side);
}

static void test_delta_highlight_heat_cool_band() {
  auto vm = make_heat();
  vm.set_mode("heat_cool");  // band 18.0..26.0, current 21.0
  CHECK(!vm.delta_highlight());  // inside the comfort band
  vm.set_current_temperature(17.0f);
  auto hl = vm.delta_highlight();
  CHECK(hl && hl->control == ecd::Control::LOW && hl->heat_side);
  vm.set_current_temperature(27.0f);
  hl = vm.delta_highlight();
  CHECK(hl && hl->control == ecd::Control::HIGH && !hl->heat_side);
  // One bound never pushed: that side has no arc or handle in the view, so
  // no highlight there either - the pushed bound still owns its side.
  ecd::ClimateViewModel half;
  half.set_mode("heat_cool");
  half.set_current_temperature(27.0f);
  half.set_target_low(18.0f);  // no high push
  CHECK(!half.delta_highlight());
  half.set_current_temperature(17.0f);
  const auto half_hl = half.delta_highlight();
  CHECK(half_hl && half_hl->control == ecd::Control::LOW && half_hl->heat_side);
}

static void test_delta_highlight_no_current_or_no_setpoint() {
  ecd::ClimateViewModel vm;
  vm.set_mode("heat");
  vm.set_temperature(22.0f);
  CHECK(!vm.delta_highlight());  // no current temperature yet
  vm.set_current_temperature(21.0f);
  CHECK(vm.delta_highlight());
  ecd::ClimateViewModel bare;  // current but no setpoint push
  bare.set_mode("heat");
  bare.set_current_temperature(12.0f);
  CHECK(!bare.delta_highlight());
}

static void test_delta_highlight_setpointless_modes() {
  for (const char *mode : {"off", "auto", "dry", "fan_only"}) {
    auto vm = make_heat();  // current 21.0 below a 22.0 target: would show in heat
    vm.set_mode(mode);
    CHECK(!vm.delta_highlight());
  }
}

static void test_delta_highlight_follows_optimistic_edits() {
  auto vm = make_heat();
  CHECK(vm.delta_highlight());
  select(vm, ecd::Control::TARGET, 0);
  const auto down = vm.encoder_tick(-3, 30);  // dial the target down to 20.5
  CHECK(!down.empty());
  CHECK(nearly(vm.displayed_setpoint(ecd::Control::TARGET), 20.5f));
  CHECK(!vm.delta_highlight());  // current 21.0 now sits ABOVE the dialed target: hidden
  vm.set_temperature(20.5f);     // HA confirms - no revival either
  CHECK(!vm.delta_highlight());
  vm.encoder_tick(2, 40);  // back up to 21.5: below the current again
  const auto hl = vm.delta_highlight();
  CHECK(hl && hl->control == ecd::Control::TARGET && hl->heat_side);
}

static void test_delta_highlight_mode_preview() {
  auto vm = make_heat();  // hvac_modes [off, heat, cool]
  CHECK(vm.delta_highlight());
  select(vm, ecd::Control::MODE, 0);
  vm.encoder_tick(-1, 30);  // previews "off" while the commit is in flight
  CHECK(vm.displayed_mode() == "off");
  CHECK(!vm.delta_highlight());  // the previewed mode draws no zone arc to ride
  vm.encoder_tick(1, 40);        // preview back to heat
  CHECK(vm.delta_highlight());
  // The reverse preview: the RAW mode is setpoint-less (HA keeps pushing the
  // temperature attribute in off), and the user dials toward heat. The view
  // draws no arc and no handle under the raw mode, so the model must not
  // name a highlight for the preview either.
  auto off_vm = make_heat();
  off_vm.set_mode("off");
  CHECK(!off_vm.delta_highlight());
  select(off_vm, ecd::Control::MODE, 0);
  off_vm.encoder_tick(1, 30);  // previews "heat" while the commit is in flight
  CHECK(off_vm.displayed_mode() == "heat");
  CHECK(!off_vm.delta_highlight());
}

static void test_delta_highlight_mock_sessions() {
  // Walk the mock simulation exactly as the panel test configs run it, at
  // every tick checking the highlight against the arc the current is on.
  ecd::ClimateViewModel vm;
  vm.set_hvac_modes({"off", "heat", "cool", "heat_cool"});
  vm.start_mock();  // heat, current 21.5, target 24.0
  bool arrived = false;
  for (int i = 0; i < 200; i++) {
    vm.mock_tick();
    const auto hl = vm.delta_highlight();
    if (vm.current_temperature() < vm.displayed_setpoint(ecd::Control::TARGET)) {
      CHECK(hl && hl->control == ecd::Control::TARGET && hl->heat_side);
    } else {
      // arrival hides it (the mock's 0.05 step deadband can land the last
      // tick slightly past the target; either way the gap is not on the arc)
      CHECK(!hl);
      arrived = true;
    }
  }
  CHECK(arrived);  // the heat session reaches the target within the walk
  // Cool session (same mock, HA-style cool + target push above the current).
  vm.set_mode("cool");
  vm.set_temperature(18.0f);
  arrived = false;
  for (int i = 0; i < 200; i++) {
    vm.mock_tick();
    const auto hl = vm.delta_highlight();
    if (vm.current_temperature() > vm.displayed_setpoint(ecd::Control::TARGET)) {
      CHECK(hl && hl->control == ecd::Control::TARGET && !hl->heat_side);
    } else {
      CHECK(!hl);  // cool never drops below: at/below the target the gap sits on bare track
      arrived = true;
    }
  }
  CHECK(arrived);
  // heat_cool session: the current sits between the bounds the whole time.
  vm.set_mode("heat_cool");  // bounds 18.0/26.0; the cool session ended at 18.0
  for (int i = 0; i < 200; i++) {
    vm.mock_tick();
    const auto hl = vm.delta_highlight();
    const float cur = vm.current_temperature();
    if (cur < vm.displayed_setpoint(ecd::Control::LOW))
      CHECK(hl && hl->control == ecd::Control::LOW && hl->heat_side);
    else if (cur > vm.displayed_setpoint(ecd::Control::HIGH))
      CHECK(hl && hl->control == ecd::Control::HIGH && !hl->heat_side);
    else
      CHECK(!hl);  // inside the band: hidden
  }
}

// --- the shared action->cue table (the dial glow and the ambient LEDs) ----

static void test_action_cue_table() {
  {
    const auto cue = ecd::cue_for_action("heating");
    CHECK(cue.glow == ecd::GlowTint::HEAT);
    CHECK(cue.ambient == ecd::AmbientCue::HEAT);
  }
  {
    // The drift fix pinned: preheating drives BOTH cues (the glow table
    // had it; the hand-copied LED mapping did not).
    const auto cue = ecd::cue_for_action("preheating");
    CHECK(cue.glow == ecd::GlowTint::HEAT);
    CHECK(cue.ambient == ecd::AmbientCue::HEAT);
  }
  {
    const auto cue = ecd::cue_for_action("cooling");
    CHECK(cue.glow == ecd::GlowTint::COOL);
    CHECK(cue.ambient == ecd::AmbientCue::COOL);
  }
  {
    // Drying: amber panel glow, deliberately no ring cue.
    const auto cue = ecd::cue_for_action("drying");
    CHECK(cue.glow == ecd::GlowTint::DRY);
    CHECK(cue.ambient == ecd::AmbientCue::OFF);
  }
  {
    // Fan: grey panel glow, also deliberately no ring cue (the LEDs read
    // heat/cool only).
    const auto cue = ecd::cue_for_action("fan");
    CHECK(cue.glow == ecd::GlowTint::FAN);
    CHECK(cue.ambient == ecd::AmbientCue::OFF);
  }
  {
    // idle/off/unknown, and the empty action before the first push.
    for (const char *action : {"idle", "off", "unknown", ""}) {
      const auto cue = ecd::cue_for_action(action);
      CHECK(cue.glow == ecd::GlowTint::NONE);
      CHECK(cue.ambient == ecd::AmbientCue::OFF);
    }
  }
  // The view's tint/variant tables index directly off these values
  // (GLOW_TINTS[glow], variant = glow + 1): pin the numeric contract.
  CHECK(static_cast<int>(ecd::GlowTint::NONE) == -1);
  CHECK(static_cast<int>(ecd::GlowTint::HEAT) == 0);
  CHECK(static_cast<int>(ecd::GlowTint::COOL) == 1);
  CHECK(static_cast<int>(ecd::GlowTint::DRY) == 2);
  CHECK(static_cast<int>(ecd::GlowTint::FAN) == 3);
}

// --- NaN payloads (HA serializes a NaN float attribute as "nan", which
// strtof parses) must not poison the climate state ---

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

// --- setpoint provenance: push moves animate, local commits snap ----------

static void test_setpoint_source_push_vs_local() {
  auto vm = make_heat();  // make_heat pushed the setpoint: PUSH
  CHECK(vm.setpoint_source(ecd::Control::TARGET) == ecd::SetpointSource::PUSH);
  select(vm, ecd::Control::TARGET, 0);
  vm.encoder_tick(1, 30);  // optimistic commit
  CHECK(vm.setpoint_source(ecd::Control::TARGET) == ecd::SetpointSource::LOCAL);
  vm.set_temperature(23.0f);  // the HA echo (or a remote change) takes over
  CHECK(vm.setpoint_source(ecd::Control::TARGET) == ecd::SetpointSource::PUSH);
  // The non-setpoint controls never carry provenance; the range bounds hold
  // their own (make_heat pushed them - untouched by the TARGET traffic above).
  CHECK(vm.setpoint_source(ecd::Control::MODE) == ecd::SetpointSource::NONE);
  CHECK(vm.setpoint_source(ecd::Control::FAN) == ecd::SetpointSource::NONE);
  CHECK(vm.setpoint_source(ecd::Control::LOW) == ecd::SetpointSource::PUSH);
}

static void test_setpoint_source_range_bounds_tracked_apart() {
  auto vm = make_heat();
  vm.set_mode("heat_cool");
  // make_heat pushed both bounds:
  CHECK(vm.setpoint_source(ecd::Control::LOW) == ecd::SetpointSource::PUSH);
  CHECK(vm.setpoint_source(ecd::Control::HIGH) == ecd::SetpointSource::PUSH);
  // The TARGET source is still heat's push (the bounds never touch it):
  CHECK(vm.setpoint_source(ecd::Control::TARGET) == ecd::SetpointSource::PUSH);
  vm.set_target_low(19.0f);
  CHECK(vm.setpoint_source(ecd::Control::LOW) == ecd::SetpointSource::PUSH);
  CHECK(vm.setpoint_source(ecd::Control::HIGH) == ecd::SetpointSource::PUSH);
  // A local commit of one bound leaves the other's provenance alone.
  select(vm, ecd::Control::HIGH, 100);
  vm.encoder_tick(1, 130);
  CHECK(vm.setpoint_source(ecd::Control::HIGH) == ecd::SetpointSource::LOCAL);
  CHECK(vm.setpoint_source(ecd::Control::LOW) == ecd::SetpointSource::PUSH);
}

static void test_setpoint_source_initial_and_nan() {
  ecd::ClimateViewModel vm;  // no pushes yet: nothing to animate from
  CHECK(vm.setpoint_source(ecd::Control::TARGET) == ecd::SetpointSource::NONE);
  CHECK(vm.setpoint_source(ecd::Control::LOW) == ecd::SetpointSource::NONE);
  CHECK(vm.setpoint_source(ecd::Control::HIGH) == ecd::SetpointSource::NONE);
  vm.set_temperature(std::nanf(""));  // an ignored push claims no move
  CHECK(vm.setpoint_source(ecd::Control::TARGET) == ecd::SetpointSource::NONE);
}

// --- pixel shift (burn-in protection): a 2 px four-step square per -------
// --- interval, pure in ``now``, disabled at interval 0 --------------------

static void test_pixel_shift_square_and_disable() {
  // (packed as dx*100+dy to keep the CHECK macro's comma-free habit)
  auto shift = [](const ecd::ClimateViewModel &vm, uint32_t now) {
    const auto p = vm.pixel_shift(now);
    return static_cast<int>(p.first) * 100 + p.second;
  };
  ecd::ClimateViewModel vm;
  // Unset (the model default; codegen always sets the config value): off.
  CHECK(shift(vm, 1000000) == 0);
  vm.set_pixel_shift_interval(60000);
  // The phase is (now / interval) % 4 walking (0,0) -> (2,0) -> (2,2) -> (0,2).
  CHECK(shift(vm, 0) == 0);
  CHECK(shift(vm, 59999) == 0);
  CHECK(shift(vm, 60000) == 200);
  CHECK(shift(vm, 120000) == 202);
  CHECK(shift(vm, 180000) == 2);
  CHECK(shift(vm, 240000) == 0);  // cycle
  // A long-running device keeps cycling (no state to drift).
  CHECK(shift(vm, 4020000) == 2);
  vm.set_pixel_shift_interval(0);  // 0s disables
  CHECK(shift(vm, 4020000) == 0);
}

int main() {
  test_mode_push_mid_adjust_drops_optimistic();
  test_mode_push_to_setpointless_mode_drops_adjust();
  test_immediate_setpoint_commit_and_optimistic_display();
  test_consecutive_detents_build_on_the_optimistic_value();
  test_press_unselect_keeps_in_flight_value_displayed();
  test_optimistic_dropped_on_focus_change();
  test_optimistic_dropped_on_disconnect();
  test_mode_card_commit();
  test_setpoint_clamped_to_range();
  test_unconnected_commits_without_optimism();
  test_idle_timeout();
  test_standby_timeout_and_encoder_wake();
  test_standby_press_wake_reanchors();
  test_standby_wake_forces_idle_mid_interaction();
  test_standby_disabled_and_state_pushes_no_reset();
  test_pixel_shift_square_and_disable();
  test_brightness_levels();
  test_standby_brightness_never_exceeds_active();
  test_heat_cool_pair_clamps_below_high();
  test_heat_cool_pair_clamps_above_low();
  test_fan_card_commit_cycles_and_shows_fan_modes();
  test_fan_mode_cycle_wraps_both_ways();
  test_fan_mode_successive_detents_build_on_each_other();
  test_mode_cycle_wraps_and_shows();
  test_reverse_rotation_highlights_last_control();
  test_press_in_idle_does_nothing();
  test_mock_seeds_a_heating_state_and_drifts_toward_target();
  test_mock_cool_mode_chills_and_reports_cooling();
  test_mock_heat_cool_inside_band_is_idle();
  test_delta_highlight_heat_below_target();
  test_delta_highlight_heat_above_target_is_bare_track();
  test_delta_highlight_cool_mirrors_heat();
  test_delta_highlight_heat_cool_band();
  test_delta_highlight_no_current_or_no_setpoint();
  test_delta_highlight_setpointless_modes();
  test_delta_highlight_follows_optimistic_edits();
  test_delta_highlight_mode_preview();
  test_delta_highlight_mock_sessions();
  test_action_cue_table();
  test_nan_pushes_are_ignored();
  test_setpoint_source_push_vs_local();
  test_setpoint_source_range_bounds_tracked_apart();
  test_setpoint_source_initial_and_nan();
  return ecdtest::suite_result("view model");
}
