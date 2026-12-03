# Temperature unit/decimal column overlaps the digits on the first render

## Symptom

On the first render of the current temperature (the first HA state push after
boot — or the mock's first value), the `°C` unit and the decimal digit land
**on top of** the large digits instead of to their right. As soon as the
current temperature changes again, the layout snaps to correct — no other
trigger fixes it.

## Root cause

`CenterStack::layout_temp_()` places the column from the labels' laid-out
boxes (`lv_obj_get_width(temp_int_label_)` etc.), but a label's
`LV_SIZE_CONTENT` size is only recomputed **during a layout pass**.
`layout_temp_()` runs in the
same loop cycle right after `lv_label_set_text`, so the measured widths are
those of the **previous** text — and on the very first render the labels never
went through a pass at all, so they measure 0: `x0 = -(w_int + w_col) / 2`
collapses and the unit/decimal column centers over the digits. (`w_dec`'s
visibility check, `lv_obj_is_visible`, has the same staleness.)

## Fix

Flush the pending layout before measuring — `lv_obj_update_layout()` at the
top of `layout_temp_()` (center_stack.cpp). Safe from the component's callers
(create, the render path, the stack relayout): all run from the main-loop
timer context, not inside LVGL's layout pass (contrast
[resize-rebuild-inside-layout-crash.md](resize-rebuild-inside-layout-crash.md),
where the rebuild *was* inside a layout event).

General rule: any `lv_obj_get_width/height` read on a `LV_SIZE_CONTENT`
object reflects the last layout pass, not the text/style just set.

Not visible in cross-build screenshot diffs: `screenshot_after` fires seconds
after boot, long after the first render was already superseded — verify this
class of bug by watching the panel between the first state delivery and the
next.
