#include "baked_background.h"

#include "esphome/core/log.h"

#include "lvgl_compat.h"

namespace esphome::climate_display {

namespace {

// Same log tag as the view: the bake is the dial's background, and the
// bake/rescale/failure lines read as one story in the console.
constexpr const char *TAG = "climate_display.dial";

/// The glow's nested-disk opacities: the radii are geometry
/// (DialGeometry::glow_disk_radius), the opacities are not a pixel dimension
/// so they live here - largest disk dimmest, smallest brightest, so the
/// stacked wash peaks at the panel center. Each stays >= ~16 because the
/// RGB565 blend rounds smaller steps away
/// (troubleshooting/glow-bands-invisible-low-opa.md), and stacked disks beat
/// a true full-panel radial gradient because that trips the task watchdog
/// (troubleshooting/full-panel-radial-gradient-watchdog.md).
const lv_opa_t GLOW_DISK_OPAS[DialGeometry::GLOW_DISK_COUNT] = {18, 24, 30, 36, 42, 48, 54, 60};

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

  // Draw the panel into it through a layer bound to the canvas:
  // fill -> glow disks -> dark dial track (the zone arcs/handles/labels stay
  // live objects drawn on top of the canvas).
  lv_canvas_set_draw_buf(this->canvas_, buf);
  lv_layer_t layer;
  lv_canvas_init_layer(this->canvas_, &layer);

  lv_area_t whole = {0, 0, this->geom_->panel_w - 1, this->geom_->panel_h - 1};
  lv_draw_rect_dsc_t bg;
  lv_draw_rect_dsc_init(&bg);
  bg.bg_color = this->style_.bg;
  bg.bg_opa = LV_OPA_COVER;
  lv_draw_rect(&layer, &bg, &whole);

  lv_draw_arc_dsc_t arc;
  lv_draw_arc_dsc_init(&arc);
  arc.center.x = this->geom_->panel_w / 2;
  arc.center.y = this->geom_->panel_h / 2;
  arc.start_angle = 0;
  arc.end_angle = 360;  // full circle
  arc.rounded = false;
  if (variant > 0) {  // variant 0: plain, no glow disks
    arc.color = this->style_.glow_tints[variant - 1];
    for (int i = 0; i < DialGeometry::GLOW_DISK_COUNT; i++) {
      // A filled disk: an arc whose width equals its radius has inner
      // radius 0 (LVGL clamps width to the radius). Nested largest-first,
      // smallest brightest last - the center gets the whole stack.
      arc.radius = this->geom_->glow_disk_radius[i];
      arc.width = this->geom_->glow_disk_radius[i];
      arc.opa = GLOW_DISK_OPAS[i];
      lv_draw_arc(&layer, &arc);
    }
  }
  // The dark track (baked: it never changes).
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

}  // namespace esphome::climate_display
