#pragma once

#include <string>
#include <vector>

namespace esphome::climate_display {

/// Parsers for Home Assistant's pushed state payloads - pure std::string
/// (no ESPHome/LVGL headers), so they are host-testable (see tests/). The
/// payload shapes are the quirks documented in AGENTS.md section 4; the
/// wiring layer wraps these with the StringRef conversion (the API
/// null-terminates only non-empty states, so payloads arrive via str()).

/// Parse a string-list attribute pushed by HA: the integration serializes
/// non-scalar attributes with Python's str(), so this is a Python repr, not
/// JSON - e.g. ``['off', 'heat', 'cool']``. Collects the quoted items
/// (single or double quotes) and ignores empty ones; an empty parse means
/// "not a list we can use" and callers keep their current list.
std::vector<std::string> parse_quoted_list(const std::string &text);

/// Parse a pushed float attribute; NaN means "no value". Empty payloads and
/// garbage (``unavailable``, ``None``) consume no characters; the isfinite
/// check is needed because strtof also parses HA's ``str(nan)`` and
/// ``str(inf)``. The view-model setters' own NaN guards are the backstop.
float parse_float_or_nan(const std::string &text);

}  // namespace esphome::climate_display
