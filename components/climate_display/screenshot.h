#pragma once

#ifdef CLIMATE_DISPLAY_SCREENSHOT

#include <cstdint>

// LVGL types (lv_timer_t, lv_draw_buf_t); lvgl_proxy.h pulls in <lvgl.h>.
#include "esphome/components/lvgl/lvgl_proxy.h"

namespace esphome::climate_display {

/// Development-only: after a configurable delay, snapshot the active LVGL
/// screen into a draw buffer that is kept alive for the device's lifetime
/// (never freed) and log its address, dimensions, stride and byte count.
/// The host reads that memory over JTAG (OpenOCD) and turns it into a PNG —
/// see tools/screenshot.py.
///
/// Unlike a console-streaming approach this does no serial I/O, no on-device
/// PNG encoding and touches no peripheral interrupts: it is just a snapshot
/// and a log line, so it cannot disturb the console. The whole module is
/// compiled out when CLIMATE_DISPLAY_SCREENSHOT is not defined (set by the
/// widget's ``screenshot_after`` option).
class Screenshot {
 public:
  /// Arm a one-shot capture: ``delay_seconds`` after boot, snapshot the active
  /// screen and log where the kept-alive buffer lives. Must run in the LVGL
  /// task context (the generated setters do).
  void setup(uint32_t delay_seconds);

 private:
  static void on_timer_(lv_timer_t *timer);
  /// Snapshot the active screen into a kept-alive buffer and log its location.
  void capture_();

  lv_timer_t *timer_{nullptr};
  /// The snapshot buffer. Deliberately never freed: the host reads it over
  /// JTAG at any time after the capture, so it must stay allocated.
  lv_draw_buf_t *buffer_{nullptr};
};

}  // namespace esphome::climate_display

#endif  // CLIMATE_DISPLAY_SCREENSHOT
