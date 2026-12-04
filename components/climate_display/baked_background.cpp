#include "baked_background.h"

#include <algorithm>
#include <cmath>

#include "esphome/core/log.h"

#include "lvgl_compat.h"

namespace esphome::climate_display {

namespace {

// Same log tag as the view: the bake is the dial's background, and the
// bake/rescale/failure lines read as one story in the console.
constexpr const char *TAG = "climate_display.dial";

/// The wash's opacity at the very center; it fades linearly to 0 at
/// DialGeometry::glow_reach. This is a color/styling constant, not a pixel
/// dimension, so it lives here next to the tint table rather than in the
/// geometry. A touch above the old nested-disk stack's center alpha (~74%) -
/// the per-pixel recipe made the wash read thinner than intended. The old
/// recipe's >= ~16 per-disk opacity floor
/// (troubleshooting/glow-bands-invisible-low-opa.md) does not apply: the
/// per-pixel blend dithers the faint tail instead, so low alphas render fine.
constexpr uint16_t GLOW_CENTER_OPA = 210;  // ~82% at the center

/// The 4x4 Bayer matrix for ordered dithering of the RGB565 encode: the
/// glow's smooth falloff moves each channel by well under one 565 step per
/// pixel, and without dithering those sub-step gradients quantize into
/// visible bands of identical values.
constexpr uint8_t GLOW_DITHER[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

}  // namespace

void BakedBackground::attach(lv_obj_t *parent, const DialGeometry &geom, const Style &style) {
  this->geom_ = &geom;
  this->style_ = style;
  this->canvas_ = lv_canvas_create(parent);
  set_clickable(this->canvas_, false);
  set_scrollable(this->canvas_, false);
  // Eagerly baking all five variants would cost 5 x 460,800 B of PSRAM;
  // a typical session needs ~2 live.
  this->bake_(0);
}

void BakedBackground::show(int glow) {
  // The state background: swap the pre-baked panel when the action's tint
  // changes. The canvas is never hidden: the dial track lives in the bake,
  // so idle/off use the plain variant. The glow comes from the shared
  // action->cue table (view_model.h), same as the ambient LED cue; the
  // GlowTint value is the variant index minus one (NONE -> the plain
  // variant 0).
  if (glow == this->drawn_glow_)
    return;
  const int variant = glow + 1;
  // Glow variants bake on first use; the bake repoints the canvas and fills
  // it in one synchronous pass, so no refresh can see a half-drawn variant.
  if (this->bufs_[variant] == nullptr)
    this->bake_(variant);
  // Accept the new tint only when a buffer exists: a failed bake keeps
  // drawn_glow_, so the next show retries.
  if (this->bufs_[variant] == nullptr)
    return;
  this->drawn_glow_ = glow;
  lv_canvas_set_draw_buf(this->canvas_, this->bufs_[variant]);
}

void BakedBackground::resize() {
  // Re-bake the background for the new box. The old draw bufs may only be
  // freed once the canvas points at a new one: lv_canvas_set_draw_buf
  // drops the image-cache entry of the src it replaces by resolving that
  // src's type, so freeing the buffer the canvas still points at first is
  // a use-after-free read (troubleshooting/canvas-drawbuf-freed-before-
  // repoint.md). Stash the old, bake the new (each set_draw_buf then drops
  // a still-live src), then free the stash — except when no re-bake of
  // the displayed variant succeeded (PSRAM): the canvas is still on that
  // old buf then, and every refresh would read freed pixels, so it stays
  // alive in canvas_stale_buf_ (the documented degradation to the
  // previous background) until a later bake re-points the canvas and frees
  // it.
  const int shown_glow = this->drawn_glow_;
  lv_draw_buf_t *old_bufs[BG_VARIANT_COUNT];
  for (int i = 0; i < BG_VARIANT_COUNT; i++) {
    old_bufs[i] = this->bufs_[i];
    this->bufs_[i] = nullptr;
  }
  this->bake_(0);
  if (shown_glow >= 0)
    this->bake_(shown_glow + 1);
  // The variant the canvas points at before this re-bake (plain, unless a
  // glow tint is shown; -2 has never shown anything, but attach's plain
  // bake may well have pointed the canvas).
  const int shown_variant = shown_glow >= 0 ? shown_glow + 1 : 0;
  // Each successful bake re-points the canvas to a fresh buf; only when
  // neither did can an old buf still be the canvas's src.
  const bool repointed = this->bufs_[0] != nullptr || this->bufs_[shown_variant] != nullptr;
  for (int i = 0; i < BG_VARIANT_COUNT; i++) {
    if (old_bufs[i] == nullptr)
      continue;
    if (!repointed && i == shown_variant) {
      this->canvas_stale_buf_ = old_bufs[i];
      continue;
    }
    lv_draw_buf_destroy(old_bufs[i]);
  }
  if (this->bufs_[shown_variant] == nullptr) {
    // The displayed variant has no fresh buf (the bake failed - PSRAM):
    // the canvas is on the plain variant or on the kept-alive stale one;
    // GLOW_BAKE_FAILED is unreachable by any GlowTint value, so the next
    // show() treats the tint as a change and retries the bake.
    this->drawn_glow_ = GLOW_BAKE_FAILED;
  }
}

void BakedBackground::bake_(int variant) {
  // Variant index = glow tint index + 1; variant 0 is the plain (unglowed)
  // panel. Draw bufs come from PSRAM on large panels; on allocation failure
  // log and leave the slot null - the canvas is only repointed after a
  // successful bake, so a failed bake can never leave the panel on a
  // half-baked or unintended variant.
  lv_draw_buf_t *buf =
      lv_draw_buf_create(this->geom_->panel_w, this->geom_->panel_h, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
  if (buf == nullptr) {
    ESP_LOGE(TAG, "background bake failed: no PSRAM for variant %d (%d bytes needed)", variant,
             static_cast<int>(this->geom_->panel_w * this->geom_->panel_h * 2));
    return;
  }
  this->bufs_[variant] = buf;

  // Draw the panel into it: fill -> glow -> dial track (the zone
  // arcs/handles/labels stay live objects drawn on top of the canvas).
  // The glow is a direct pixel pass rather than a layer draw, and that
  // dictates the staging: queued layer tasks only run when finish_layer
  // flushes them, so the fill must be flushed before the glow writes and
  // the track drawn after it (its correct z-order at degenerate scales
  // where glow_reach could touch the ring).
  lv_canvas_set_draw_buf(this->canvas_, buf);
  lv_layer_t layer;
  lv_canvas_init_layer(this->canvas_, &layer);

  lv_area_t whole = {0, 0, this->geom_->panel_w - 1, this->geom_->panel_h - 1};
  lv_draw_rect_dsc_t bg;
  lv_draw_rect_dsc_init(&bg);
  bg.bg_color = this->style_.bg;
  bg.bg_opa = LV_OPA_COVER;
  lv_draw_rect(&layer, &bg, &whole);
  lv_canvas_finish_layer(this->canvas_, &layer);

  if (variant > 0)  // variant 0: plain, no glow
    this->paint_glow_(buf, this->style_.glow_tints[variant - 1]);

  // The dark track (baked: it never changes).
  lv_canvas_init_layer(this->canvas_, &layer);
  lv_draw_arc_dsc_t arc;
  lv_draw_arc_dsc_init(&arc);
  arc.center.x = this->geom_->panel_w / 2;
  arc.center.y = this->geom_->panel_h / 2;
  arc.color = this->style_.track;
  arc.opa = LV_OPA_COVER;
  arc.radius = this->geom_->dial_size / 2;
  arc.width = this->geom_->ring_width;
  arc.start_angle = this->style_.track_start_angle;
  arc.end_angle = this->style_.track_end_angle;
  arc.rounded = true;
  lv_draw_arc(&layer, &arc);

  lv_canvas_finish_layer(this->canvas_, &layer);

  if (this->canvas_stale_buf_ != nullptr) {
    // The canvas now points at the fresh buf: a buf kept alive by resize
    // because a re-bake failed while the canvas displayed it
    // (troubleshooting/canvas-drawbuf-freed-before-repoint.md) is now
    // unreachable — free it, after the re-point, never before.
    lv_draw_buf_destroy(this->canvas_stale_buf_);
    this->canvas_stale_buf_ = nullptr;
  }
}

// The state glow, computed per pixel straight into the bake buffer: color
// = base + (tint - base) * alpha(d), alpha falling linearly from
// GLOW_CENTER_OPA at the center to 0 at glow_reach. Writing the pixels
// directly replaces LVGL's stacked solid-fill disks - the disk staircase
// showed as visible concentric rings once the bake moved to the dial center,
// while a per-pixel falloff is exact, smooth (with dithering), and cheap:
// one integer pass over the ~pi*reach^2 disk, once per variant per box -
// unlike the live full-panel gradient it never touches (and never can
// trip) the render pass (troubleshooting/full-panel-radial-gradient-watchdog.md).
void BakedBackground::paint_glow_(lv_draw_buf_t *buf, lv_color_t tint) {
  const int32_t w = this->geom_->panel_w;
  const int32_t h = this->geom_->panel_h;
  const int32_t cx = w / 2;
  const int32_t cy = h / 2;
  const int32_t reach = this->geom_->glow_reach;
  const uint32_t reach2 = static_cast<uint32_t>(reach) * reach;
  // In-place blend: every pixel is read once, then written.
  uint16_t *buf_px = reinterpret_cast<uint16_t *>(buf->data);
  const uint32_t stride_px = buf->header.stride / sizeof(uint16_t);
  // The tint is loop-invariant: decode it to 8-bit channels once.
  const uint32_t tint_r = color_red(tint), tint_g = color_green(tint), tint_b = color_blue(tint);

  // The wash radiates from the box center (the old disk stack's peak sat
  // there); everything outside reach keeps the base color.
  for (int32_t y = std::max<int32_t>(0, cy - reach); y <= std::min<int32_t>(h - 1, cy + reach); y++) {
    const int32_t dy = y - cy;
    for (int32_t x = std::max<int32_t>(0, cx - reach); x <= std::min<int32_t>(w - 1, cx + reach); x++) {
      const int32_t dx = x - cx;
      const uint32_t d2 = static_cast<uint32_t>(dx * dx + dy * dy);
      if (d2 > reach2)
        continue;
      // Linear falloff on the true distance. One sqrtf per pixel over a
      // ~pi*reach^2 disk, once per variant per box, is negligible - and
      // +-0.5 px of distance rounding only moves alpha by <1%.
      const int32_t d = static_cast<int32_t>(sqrtf(static_cast<float>(d2)) + 0.5f);
      const uint32_t alpha = GLOW_CENTER_OPA * (reach - d) / reach;
      if (alpha == 0)
        continue;
      // Decode the base pixel (the panel fill: the track is baked after the
      // glow and reach stops short of it, so inside reach this is always
      // the plain background) from RGB565 to 8-bit channels.
      uint16_t *px = buf_px + static_cast<uint32_t>(y) * stride_px + x;
      const uint32_t r5 = (static_cast<uint32_t>(*px) >> 11) & 0x1F, g6 = (*px >> 5) & 0x3F,
                     b5 = *px & 0x1F;
      const uint32_t base_r = (r5 << 3) | (r5 >> 2), base_g = (g6 << 2) | (g6 >> 4),
                     base_b = (b5 << 3) | (b5 >> 2);
      // alpha + (256 - alpha) = 256, so the weighted mean is a clean >> 8.
      const uint32_t r8 = (base_r * (256 - alpha) + tint_r * alpha) >> 8;
      const uint32_t g8 = (base_g * (256 - alpha) + tint_g * alpha) >> 8;
      const uint32_t b8 = (base_b * (256 - alpha) + tint_b * alpha) >> 8;
      // Re-encode to RGB565 with ordered dithering: adding a 4x4 Bayer
      // threshold (mean at the channel's rounding midpoint) before the
      // shift turns each sub-step gradient slice into a fine checkered
      // average instead of a band of identical values. The clamps catch
      // threshold overshoot.
      const uint32_t thr = GLOW_DITHER[(y & 3) * 4 + (x & 3)];
      const uint32_t dr = std::min<uint32_t>(31, std::min<uint32_t>(248 + 7, r8 + (thr >> 1)) >> 3);
      const uint32_t dg = std::min<uint32_t>(63, std::min<uint32_t>(252 + 3, g8 + (thr >> 2)) >> 2);
      const uint32_t db = std::min<uint32_t>(31, std::min<uint32_t>(248 + 7, b8 + (thr >> 1)) >> 3);
      *px = static_cast<uint16_t>((dr << 11) | (dg << 5) | db);
    }
  }
}

}  // namespace esphome::climate_display
