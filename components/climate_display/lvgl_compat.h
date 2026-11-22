#pragma once

// The C++ counterpart of lvgl_compat.py: the single aggregation point for
// ESPHome's shifting LVGL internals on the firmware side. Every version
// branch lives here - gate on the *bundled LVGL* version
// (LVGL_VERSION_MAJOR/MINOR, LV_VERSION_CHECK), never on the ESPHome
// version: ESPHome's bundled LVGL moves under us (2026.9.x ships 9.5,
// 2026.11.x ships 9.6). When an upgrade moves a symbol, this is the only
// file that fails to compile and the first thing to fix; all call sites
// stay version-neutral. The supported line (ESPHome 2026.9.0-2026.11.0,
// declared in lvgl_compat.py) decides which branches are kept here.

#include <cstdint>

#include "esphome/components/lvgl/lvgl_proxy.h"

namespace esphome::climate_display {

// --- object flags -------------------------------------------------------------

// LVGL 9.6 deprecated the generic lv_obj_add_flag/lv_obj_clear_flag (and
// lv_obj_set_flag/lv_obj_has_flag*) in favor of dedicated per-flag setters
// (lv_obj_set_hidden etc.), which the supported-line floor (LVGL 9.5) does
// not have. LVGL v10 removes the old API outright: drop the 9.5 branch once
// the supported floor moves past 9.6.
//
// All three flags we touch (HIDDEN/CLICKABLE/SCROLLABLE), and only the
// directions we use are wrapped; add more when a call site needs them.
#if LV_VERSION_CHECK(9, 6, 0)
inline void set_hidden(lv_obj_t *obj, bool en) { lv_obj_set_hidden(obj, en); }
inline void set_clickable(lv_obj_t *obj, bool en) { lv_obj_set_clickable(obj, en); }
inline void set_scrollable(lv_obj_t *obj, bool en) { lv_obj_set_scrollable(obj, en); }
#else
inline void set_hidden(lv_obj_t *obj, bool en) {
  if (en)
    lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
  else
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
}
inline void set_clickable(lv_obj_t *obj, bool en) {
  if (en)
    lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
  else
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE);
}
inline void set_scrollable(lv_obj_t *obj, bool en) {
  if (en)
    lv_obj_add_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
  else
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
}
#endif

// --- RGB565 byte order (the screenshot capture path) ----------------------------

// Whether lv_snapshot_take's RGB565 draw buf holds low-byte-first pixels.
// 9.5 carried the framebuffer's byte order in the LV_COLOR_16_SWAP config
// macro; 9.6 removed the macro and moved the order into the color formats
// (byte_order: big_endian yields LV_COLOR_FORMAT_DEFAULT ==
// RGB565_SWAPPED), so #ifdef LV_COLOR_16_SWAP silently reports 0 on 9.6
// (troubleshooting/screenshot-png-colors-scrambled.md). snapshot_cf is the
// draw buf's header cf: lv_snapshot_take copies the screen buffer as-is,
// so the header reports the *requested* format while the memory keeps the
// panel's order - the buffer's own format plus the configured default is
// the reliable signal, and the header check only covers snapshot paths
// that genuinely carry a SWAPPED draw buf. (The draw buf header stores the
// format as uint32_t, hence the parameter type.)
inline bool rgb565_data_swapped(uint32_t snapshot_cf) {
#if LV_VERSION_CHECK(9, 6, 0)
  return snapshot_cf == LV_COLOR_FORMAT_RGB565_SWAPPED ||
         LV_COLOR_FORMAT_DEFAULT == LV_COLOR_FORMAT_RGB565_SWAPPED;
#elif defined(LV_COLOR_16_SWAP)
  (void) snapshot_cf;
  return LV_COLOR_16_SWAP;
#else
  (void) snapshot_cf;
  return false;
#endif
}

}  // namespace esphome::climate_display
