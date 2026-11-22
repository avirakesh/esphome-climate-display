// The build defines (including CLIMATE_DISPLAY_SCREENSHOT itself) live in the
// generated core/defines.h, so it must be included before screenshot.h's
// #ifdef is evaluated.
#include "esphome/core/defines.h"

#include "screenshot.h"

#ifdef CLIMATE_DISPLAY_SCREENSHOT

#include "esphome/core/log.h"
#include "esphome/components/lvgl/lvgl_proxy.h"

#include "lvgl_compat.h"

namespace esphome::climate_display {

namespace {

constexpr const char *TAG = "climate_display.screenshot";

}  // namespace

void Screenshot::setup(uint32_t delay_seconds) {
  // One-shot: no LV_TIMER_ONCE flag in this LVGL build, so a repeat count
  // of one makes the timer fire once and stop.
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
  // On-wire byte order of the RGB565 pixels (see rgb565_data_swapped in
  // lvgl_compat.h).
  const uint32_t swap = rgb565_data_swapped(snap->header.cf) ? 1 : 0;
  // The host parses this line (tools/screenshot.py): addr + bytes = stride*h
  // is the exact read, and swap gives the pixel byte order.
  ESP_LOGI(TAG,
           "screenshot ready: addr=0x%08lX w=%lu h=%lu stride=%lu cf=rgb565 swap=%lu bytes=%lu "
           "(read it with tools/screenshot.py over JTAG)",
           static_cast<unsigned long>(addr), static_cast<unsigned long>(w), static_cast<unsigned long>(h),
           static_cast<unsigned long>(stride), static_cast<unsigned long>(swap),
           static_cast<unsigned long>(bytes));
}

}  // namespace esphome::climate_display

#endif  // CLIMATE_DISPLAY_SCREENSHOT
