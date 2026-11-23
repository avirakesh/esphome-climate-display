#include "ha_payload.h"

#include <cmath>
#include <cstdlib>

namespace esphome::climate_display {

std::vector<std::string> parse_quoted_list(const std::string &text) {
  std::vector<std::string> items;
  std::string item;
  char quote = 0;
  for (const char c : text) {
    if (quote != 0) {
      if (c == quote) {
        if (!item.empty())
          items.push_back(item);
        item.clear();
        quote = 0;
      } else {
        item.push_back(c);
      }
    } else if (c == '\'' || c == '"') {
      quote = c;
    }
  }
  return items;
}

float parse_float_or_nan(const std::string &text) {
  if (text.empty())
    return NAN;
  const char *begin = text.c_str();
  char *end = nullptr;
  const float value = std::strtof(begin, &end);
  if (end == begin || !std::isfinite(value))
    return NAN;
  return value;
}

}  // namespace esphome::climate_display
