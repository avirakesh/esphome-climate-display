#pragma once

#include <cstdint>

#include "esphome/components/lvgl/lvgl_esphome.h"

#include "dial_geometry.h"

namespace esphome::climate_display {

/// The dial's pre-baked state background: the dark panel fill, the
/// state-glow center wash (computed per pixel into the bake: a linear alpha
/// falloff from the panel center to glow_reach, dithered against RGB565
/// banding - see baked_background.cpp) and the dial track, baked into one
/// RGB565 draw buf per glow tint (PSRAM) and shown through one canvas.
/// Variant 0 (plain) bakes at attach, glow variants lazily on first use.
/// Live bands would be re-drawn by every partial refresh (their boxes
/// intersect any dirty rect); a canvas swap is a pointer assignment. The
/// canvas is never hidden - the dial track lives in the bake too.
///
/// LIFETIME RULE (load-bearing, the reason this logic is one type): a draw
/// buf must outlive the canvas's pointer to it. lv_canvas_set_draw_buf
/// resolves the type of the src it replaces, so freeing the buffer the
/// canvas still points at before the re-point is a use-after-free read
/// (troubleshooting/canvas-drawbuf-freed-before-repoint.md). Every path that
/// drops a buf runs it through that rule: bake_ frees the superseded stale
/// buf only after a successful re-point; resize keeps a still-displayed old
/// buf alive in canvas_stale_buf_ until a later bake re-points the canvas.
class BakedBackground {
 public:
  static constexpr int GLOW_TINT_COUNT = 4;                 // heat, cool, dry, fan
  static constexpr int BG_VARIANT_COUNT = GLOW_TINT_COUNT + 1;  // variant 0: plain
  /// drawn_glow_ sentinel: no tint has been shown, or the shown variant's
  /// last bake failed (PSRAM) - unreachable by any GlowTint value, so the
  /// next show() re-tests the tint and retries the bake.
  static constexpr int GLOW_BAKE_FAILED = -2;

  /// The baked panel's fixed look: colors and the dial-track arc (start and
  /// end angle, 1-degree units, the same convention as the live zone arcs).
  /// The pixel dimensions come from the geometry handed to attach().
  struct Style {
    lv_color_t bg;
    lv_color_t track;
    lv_color_t glow_tints[GLOW_TINT_COUNT];
    int32_t track_start_angle;
    int32_t track_end_angle;
  };

  /// Create the canvas as parent's first child and bake the plain variant -
  /// the base every session shows, so it is guaranteed before any
  /// PSRAM-tight glow bake can fail. ``geom`` must outlive this object (the
  /// view's geometry, corrected in place by its owner).
  void attach(lv_obj_t *parent, const DialGeometry &geom, const Style &style);

  /// Show the baked variant for a glow tint (a GlowTint value; -1: the
  /// plain variant). Glow variants bake on first use; the bake repoints the
  /// canvas and fills it in one synchronous pass, so no refresh can see a
  /// half-drawn variant. A failed bake leaves the shown variant in place
  /// and is retried on the next call.
  void show(int glow);

  /// Re-bake the needed variants for a corrected geometry (the referenced
  /// DialGeometry already carries the new box), keeping the canvas on live
  /// pixels throughout - see the lifetime rule above.
  void resize();

 private:
  /// Bake one variant into a fresh RGB565 draw buf and point the canvas at
  /// it (variant index = glow tint index + 1; 0 is the plain panel).
  void bake_(int variant);

  /// Write the glow wash for ``tint`` around the box center out to
  /// glow_reach, blending per pixel straight into a freshly baked ``buf``.
  void paint_glow_(lv_draw_buf_t *buf, lv_color_t tint);

  lv_obj_t *canvas_{nullptr};
  const DialGeometry *geom_{nullptr};
  Style style_{};
  lv_draw_buf_t *bufs_[BG_VARIANT_COUNT] = {};
  /// A stale-geometry draw buf the canvas still points at because the last
  /// re-bake of its variant failed (PSRAM): like every draw buf, it must
  /// outlive the canvas's pointer to it, so resize keeps it alive here
  /// instead of freeing it; bake_ frees it once a successful bake has
  /// re-pointed the canvas. Only the canvas's current variant can dangle,
  /// so one slot suffices.
  lv_draw_buf_t *canvas_stale_buf_{nullptr};
  /// The glow tint currently shown (a GlowTint value; GLOW_BAKE_FAILED:
  /// none shown). Gating cache of show(), written nowhere else.
  int drawn_glow_{GLOW_BAKE_FAILED};
};

}  // namespace esphome::climate_display
