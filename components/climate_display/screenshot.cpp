// The build defines (including CLIMATE_DISPLAY_SCREENSHOT itself) live in the
// generated core/defines.h, so it must be included before screenshot.h's
// #ifdef is evaluated.
#include "esphome/core/defines.h"

#include "screenshot.h"

#ifdef CLIMATE_DISPLAY_SCREENSHOT

#include "esphome/core/log.h"
#include "esphome/components/lvgl/lvgl_proxy.h"

namespace esphome::climate_display {

namespace {

constexpr const char *TAG = "climate_display.screenshot";

}  // namespace

void Screenshot::setup(uint32_t delay_seconds) {
  // One-shot: this LVGL build has no LV_TIMER_ONCE flag, so a repeat count of
  // one makes the timer fire once and then stop (the idiom lv_async uses).
  this->timer_ = lv_timer_create(&Screenshot::on_timer_, static_cast<uint32_t>(delay_seconds) * 1000, this);
  lv_timer_set_repeat_count(this->timer_, 1);
  ESP_LOGI(TAG, "screenshot armed: capturing in %lu s", static_cast<unsigned long>(delay_seconds));
}

void Screenshot::on_timer_(lv_timer_t *timer) {
  auto *self = static_cast<Screenshot *>(lv_timer_get_user_data(timer));
  self->capture_();
}

void Screenshot::capture_() {
  lv_obj_t *screen = lv_screen_active();
  if (screen == nullptr) {
    ESP_LOGW(TAG, "no active screen to capture");
    return;
  }
  // RGB565: the panel's native depth, and half the transfer size of RGB888.
  lv_draw_buf_t *snap = lv_snapshot_take(screen, LV_COLOR_FORMAT_RGB565);
  if (snap == nullptr) {
    ESP_LOGW(TAG, "lv_snapshot_take failed");
    return;
  }
  // Keep the buffer alive: store it and never free it, so the host can read
  // it over JTAG at any point after this log line.
  this->buffer_ = snap;
  const uint32_t addr = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(snap->data));
  const uint32_t w = snap->header.w;
  const uint32_t h = snap->header.h;
  const uint32_t stride = snap->header.stride;
  const uint32_t bytes = stride * h;
  // The on-wire byte order is a property of the framebuffer, not of the
  // snapshot's requested format. LVGL 9.5 exposed it as the
  // LV_COLOR_16_SWAP config macro; LVGL 9.6 moved it into the color formats
  // (byte_order: big_endian yields LV_COLOR_FORMAT_DEFAULT ==
  // RGB565_SWAPPED) and removed the macro, so #ifdef LV_COLOR_16_SWAP
  // silently reports 0 on 9.6 (troubleshooting/
  // screenshot-png-colors-scrambled.md). Note: lv_snapshot_take copies the
  // screen buffer as-is, so its header cf reports the *requested* RGB565
  // while the memory keeps the panel's order — the configured default is
  // the reliable signal; the header check covers snapshot paths that do
  // carry a SWAPPED draw buf.
  uint32_t swap = 0;
#if LVGL_VERSION_MAJOR == 9 && LVGL_VERSION_MINOR >= 6
  if (snap->header.cf == LV_COLOR_FORMAT_RGB565_SWAPPED ||
      LV_COLOR_FORMAT_DEFAULT == LV_COLOR_FORMAT_RGB565_SWAPPED)
    swap = 1;
#elif defined(LV_COLOR_16_SWAP)
  swap = LV_COLOR_16_SWAP;
#endif
  // The host parses this line (tools/screenshot.py): addr is where the pixel
  // data lives, bytes = stride * h is the exact size to read, and swap tells
  // it the on-wire byte order of each 16-bit RGB565 pixel (derived above:
  // the snapshot's color format on LVGL 9.6+, LV_COLOR_16_SWAP on 9.5).
  ESP_LOGI(TAG,
           "screenshot ready: addr=0x%08lX w=%lu h=%lu stride=%lu cf=rgb565 swap=%lu bytes=%lu "
           "(read it with tools/screenshot.py over JTAG)",
           static_cast<unsigned long>(addr), static_cast<unsigned long>(w), static_cast<unsigned long>(h),
           static_cast<unsigned long>(stride), static_cast<unsigned long>(swap),
           static_cast<unsigned long>(bytes));
}

}  // namespace esphome::climate_display

#endif  // CLIMATE_DISPLAY_SCREENSHOT
