# Screenshot PNGs have scrambled colors after an LVGL 9.6 bump

## Symptom

A `tools/screenshot.py` capture of a build on ESPHome 2026.11+ (LVGL 9.6)
decodes as a color-scrambled panel — the dark UI renders magenta, greens
and blues everywhere — while the same config on ESPHome 2026.9 (LVGL 9.5)
decodes correctly. The on-screen UI on the physical panel looks normal,
and the pixel diff against the baseline is ~99% (every pixel differs),
even though the layout is identical. The device's log line changed:

```
screenshot ready: ... swap=1 ...   (LVGL 9.5)
screenshot ready: ... swap=0 ...   (LVGL 9.6)
```

## Root cause

The host tool's `swap` field is derived on-device from `#ifdef
LV_COLOR_16_SWAP` — but **LVGL 9.6 removed that config macro**, replacing
it with color formats that carry the byte order: the generated `lv_conf.h`
now has `LV_COLOR_FORMAT_DEFAULT LV_COLOR_FORMAT_RGB565_SWAPPED` (which is
what `byte_order: big_endian` produces). The buffer bytes are unchanged —
still swapped RGB565 — but the `#ifdef` silently falls through to `swap=0`,
and the host decodes every pixel with its two bytes swapped (a global
R↔B-ish channel scramble). A version change *inside* a preprocessor
fallback: compiles clean, changes behavior silently — exactly the kind of
breakage a compile cannot see, caught here only by the cross-build pixel
diff.

## Fix

`screenshot.cpp` now derives the flag from the configured default color
format, version-gated via `LVGL_VERSION_MAJOR/MINOR`:

```cpp
uint32_t swap = 0;
#if LVGL_VERSION_MAJOR == 9 && LVGL_VERSION_MINOR >= 6
  if (snap->header.cf == LV_COLOR_FORMAT_RGB565_SWAPPED ||
      LV_COLOR_FORMAT_DEFAULT == LV_COLOR_FORMAT_RGB565_SWAPPED)
    swap = 1;
#elif defined(LV_COLOR_16_SWAP)
  swap = LV_COLOR_16_SWAP;
#endif
```

Do **not** trust the snapshot draw buf's `header.cf` alone: `lv_snapshot_take`
memcpy's the screen buffer as-is, so its header reports the *requested*
`RGB565` even though the memory carries the panel's swapped order (verified
on hardware — the `header.cf`-only check still logged `swap=0`).

Re-verified by re-capturing across both builds (2026.9.1/LVGL 9.5 vs
2026.11.0/LVGL 9.6), identical config and mock state: the two PNGs diff at
**191/230400 pixels (0.083%), max channel delta 9/255**, localized to the
current-temperature pip/glow ring — LVGL 9.6 renderer anti-aliasing drift,
not a layout or state difference. Pre-fix the same diff was ~99% (every
pixel, full-panel channel scramble).
