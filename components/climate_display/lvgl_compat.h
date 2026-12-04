#pragma once

// The C++ counterpart of lvgl_compat.py: every bundled-LVGL version branch
// lives here, and all call sites stay version-neutral. Gate on the *bundled
// LVGL* version (LV_VERSION_CHECK), never the ESPHome version - ESPHome's
// bundled LVGL moves under us (2026.9.x ships 9.5, 2026.11.x ships 9.6).
// The supported line declared in lvgl_compat.py decides which branches stay.

#include <cstdint>

#include "esphome/components/lvgl/lvgl_proxy.h"

namespace esphome::climate_display {

// --- object flags -------------------------------------------------------------

// LVGL 9.6 deprecated the generic flag API (lv_obj_add_flag etc.) in favor
// of per-flag setters, which the supported-line floor (LVGL 9.5) lacks.
// LVGL v10 removes the old API outright: drop the 9.5 branch once the floor
// moves past 9.6. Only the flags and directions our call sites use are
// wrapped; add more when a call site needs them.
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

// --- lv_color_t channels --------------------------------------------------------

// 9.6 reworked lv_color_t from an RGB565 union (.ch 5/6/5 bitfields, so
// lv_color_make keeps 5/6/5 bits per channel) into a plain RGB888 struct
// (.red/.green/.blue uint8_t). These return 8-bit channels on both - used
// by the glow bake's per-pixel blend (baked_background.cpp).
#if LV_VERSION_CHECK(9, 6, 0)
inline uint8_t color_red(lv_color_t c) { return c.red; }
inline uint8_t color_green(lv_color_t c) { return c.green; }
inline uint8_t color_blue(lv_color_t c) { return c.blue; }
#else
inline uint8_t color_red(lv_color_t c) { return static_cast<uint8_t>(c.ch.red << 3); }
inline uint8_t color_green(lv_color_t c) { return static_cast<uint8_t>(c.ch.green << 2); }
inline uint8_t color_blue(lv_color_t c) { return static_cast<uint8_t>(c.ch.blue << 3); }
#endif

// --- RGB565 byte order (the screenshot capture path) ----------------------------

// Whether lv_snapshot_take's RGB565 draw buf holds low-byte-first pixels.
// 9.5 reported this via the LV_COLOR_16_SWAP macro; 9.6 removed it and moved
// the order into the color formats, so #ifdef-based detection silently
// reports 0 on 9.6 (troubleshooting/screenshot-png-colors-scrambled.md).
// The snapshot is a memcpy of the screen buffer, so its header reports the
// *requested* format while the memory keeps the panel's order:
// LV_COLOR_FORMAT_DEFAULT is the reliable signal, the header check only
// covers paths that genuinely carry a SWAPPED draw buf.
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
