# Light box at the panel corner when the widget is smaller than the page

## Symptom

With the widget given a sub-page px size (e.g. `width: 360`, `height: 360`
centered, or `480`×`400`), a light-gray rounded 130×130 box sits at the
panel's top-left corner, next to the now-scaled dial. At `width: 100%`
nothing shows — the box has been there in **every** build, hidden under the
widget's opaque full-panel background canvas.

Dumping the live object tree (iterate `lv_obj_get_child` from
`lv_screen_active`, print `obj->class_p->name` and `obj->coords` via
`core/lv_obj_private.h` — a temporary patch to the screenshot timer works
well) shows the screen with two direct children:

```
lv_obj (0,0)-(479,479)                      # the page
  lv_obj (0,0)-(129,129)                    # the orphan: default light theme
  lv_obj (0,40)-(479,439)                   # the real widget
    lv_canvas ...
```

## Root cause

The widget's `obj_creator` override returned `lv_obj.create(parent)` —
lvcode's **statement** wrapper, not an expression. ESPHome's
`Widget.create_to_code` does, for compound widgets,
`lv_add(var.set_obj(creator))`; a statement wrapper additionally flushes
itself as its own line **and** its text is embedded in the call, so the
generated `main.cpp` created the object twice:

```cpp
lv_obj_create(main_page->obj);                            // the orphan
climatedisplay_id->set_obj(lv_obj_create(main_page->obj));  // the real one
```

The orphan is a default-styled `lv_obj` (light background, theme padding —
exactly the chrome described in `light-band-at-panel-edges.md`). A full-size
widget with an opaque canvas simply covered it; the sub-page size was the
first build that *exposed* a bug that had existed since the widget was
written.

## Fix

Return an **expression**, the same shape as the default
`WidgetType.obj_creator` (`lv_expr.call(f"{lv_name}_create", parent)`):

```python
return lv_expr.call("obj_create", parent)
```

## Prevention

- An `obj_creator` override must return an `lv_expr` expression
  (`lv_expr.call(...)`); the lvcode helpers (`lv_obj.create`, `lv.add`) are
  statements and get emitted standalone in addition to being embedded.
- "Covered by an opaque sibling" is not "does not exist": when a layout
  change surfaces a foreign artifact, suspect a pre-existing bug, and identify
  the object with a live object-tree dump instead of guessing — the dump is a
  dozen lines in the dev screenshot hook.
