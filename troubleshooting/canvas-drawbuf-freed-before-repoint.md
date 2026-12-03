# `image src … invalid magic` errors when the dial rescales to its box

## Symptom

On a panel whose widget box differs from the 480 px design base (first seen:
the CrowPanel 1.46", 360×360), boot logs two LVGL errors right after the
rescale line, on an otherwise clean render:

```
I climate_display.dial: dial rescaled to the widget box 360x360 (seeded for 480 px)
E lvgl: [Error] lv_image_src_get_type: image src 0x3c17358c invalid magic: 0x14
E lvgl: [Error] lv_image_src_get_type: image src 0x3c17358c invalid magic: 0x14
```

The panel renders correctly — the errors are not cosmetic-free, though: the
magic of the reported src (a PSRAM `0x3C…` address) belongs to no live object.

## Root cause

`DialView::apply_box_` used to free the old pre-baked background draw bufs
**before** re-baking, while the background canvas still pointed at one of
them. Every `lv_canvas_set_draw_buf` call drops the image-cache entry of the
src it replaces — and resolving that entry's src type calls
`lv_image_src_get_type` on it. With the old buffer already destroyed, that is
a use-after-free header read; LVGL detects the destroyed buffer's magic (the
allocator scribbles `0x14`) and logs the error — once per bake (two live bufs
at the time → two errors).

On the 2.1" reference panel the path never ran: the resolved box equals the
design seed, so `apply_box_` no-ops and the bufs are never re-baked.

## Fix

Reorder in the re-bake path (`apply_box_` at the time, since extracted to
**`BakedBackground::resize()`**): stash the old bufs and null the slots, bake the new
ones (each `set_draw_buf` now drops a still-live src), and only then
`lv_draw_buf_destroy` the stashed bufs. The single-task invariant still means
no render can observe the intermediate state — but the cache-drop path now
never reads freed memory.

A second case on the same path: when a re-bake **fails** (PSRAM pressure),
the canvas still points at the old buf of the displayed variant, so freeing
that buf with the rest of the stash leaves the canvas reading freed pixels
on every refresh (and the retry sentinel only fired for glow variants, never
for the plain one). The failed variant's old buf is now kept alive
(`BakedBackground::canvas_stale_buf_`) until a later successful bake re-points the canvas
and frees it — the documented "degrade to the previous background" behavior,
which the free-all cleanup had broken.

## Prevention

- A draw buf owned by an `lv_canvas` must outlive the canvas's pointer to it:
  free/replace **after** `lv_canvas_set_draw_buf` has re-pointed, never
  before.
- Any code that frees an LVGL object's current src can trip cache-drop-side
  src resolution (`lv_image_cache_drop` → `lv_image_src_get_type`) — release
  the src from its object first.
- Cross-check: `invalid magic` errors naming a PSRAM address with correct
  rendering point to a freed draw/image buf, not to a corrupt image.
