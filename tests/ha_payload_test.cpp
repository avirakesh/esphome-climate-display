// Host tests for the HA payload parsers (ha_payload.h/.cpp) - pure
// std::string (no ESPHome / LVGL), so these compile and run directly on
// the host:
//
//   clang++ -std=c++17 -I components/climate_display tests/ha_payload_test.cpp \
//       components/climate_display/ha_payload.cpp -o /tmp/ha_payload_test && \
//   /tmp/ha_payload_test
//
// The payload shapes pinned here are the HA quirks documented in AGENTS.md
// section 4: non-scalar attributes arrive as a Python repr (not JSON), and
// float attributes arrive as Python str() - including "nan"/"inf" and the
// "unavailable" error state.

#include "ha_payload.h"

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

// --- string-list attributes (hvac_modes / fan_modes) -----------------------

static void test_python_repr_list() {
  const auto modes = ecd::parse_quoted_list("['off', 'heat', 'cool']");
  CHECK((modes == std::vector<std::string>{"off", "heat", "cool"}));
}

static void test_double_quoted_and_empty_items() {
  const auto modes = ecd::parse_quoted_list("[\"auto\", '', \"heat\"]");
  CHECK((modes == std::vector<std::string>{"auto", "heat"}));  // empty items ignored
}

static void test_numeric_fan_speeds() {
  // Variable-speed units push stringified numeric fan modes.
  const auto modes = ecd::parse_quoted_list("['off', '1', '2', 'auto']");
  CHECK((modes == std::vector<std::string>{"off", "1", "2", "auto"}));
}

static void test_garbage_yields_empty() {
  CHECK(ecd::parse_quoted_list("unavailable").empty());  // no quotes at all
  CHECK(ecd::parse_quoted_list("").empty());
  CHECK(ecd::parse_quoted_list("[]").empty());
  CHECK(ecd::parse_quoted_list("[off, heat]").empty());  // unquoted items never collected
}

static void test_unterminated_quote_yields_empty() {
  CHECK(ecd::parse_quoted_list("['heat").empty());
}

// --- float attributes -------------------------------------------------------

static void test_float_parses() {
  CHECK(nearly(ecd::parse_float_or_nan("23.5"), 23.5f));
  CHECK(nearly(ecd::parse_float_or_nan("-4"), -4.0f));
}

static void test_float_rejects_garbage_and_nan_inf() {
  CHECK(std::isnan(ecd::parse_float_or_nan("")));             // empty payload
  CHECK(std::isnan(ecd::parse_float_or_nan("unavailable")));  // HA's error state
  CHECK(std::isnan(ecd::parse_float_or_nan("None")));
  CHECK(std::isnan(ecd::parse_float_or_nan("nan")));          // strtof parses str(nan)!
  CHECK(std::isnan(ecd::parse_float_or_nan("inf")));          // ... and str(inf)
}

int main() {
  test_python_repr_list();
  test_double_quoted_and_empty_items();
  test_numeric_fan_speeds();
  test_garbage_yields_empty();
  test_unterminated_quote_yields_empty();
  test_float_parses();
  test_float_rejects_garbage_and_nan_inf();
  if (failures == 0) {
    std::printf("all ha payload tests passed\n");
    return 0;
  }
  std::printf("%d failure(s)\n", failures);
  return 1;
}
