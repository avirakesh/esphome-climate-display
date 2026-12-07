# ESPHome-internals dependency report

*Assessed 2026-11-20 against ESPHome 2026.9.1 (bundled LVGL 9.5.0), the version current at the time.
The analysis below is that snapshot; the supported line has since been extended (currently
2026.9.0–2026.11.2, LVGL 9.6.0) - §7 records the later certifications and what they changed.*

**Question:** what does this component depend on inside ESPHome, and can it stop depending on
specific ESPHome versions?

**Short answer:** full version-independence is not achievable today — the component's core feature
(a first-class LVGL widget type) is built on LVGL's Python extension mechanism, which ESPHome treats
as private and refactors freely, and the C++ side inherits whichever LVGL release ESPHome pins
(`LVGL_VERSION = "9.5.0"` in 2026.9.1). There is also no mechanism in ESPHome for an external
component to declare a supported version range — the official guidance is literally "pin a version".
What *is* achievable is a **declared, tested support range** (e.g. "2026.9.x and later, re-verified
each upgrade") by (a) aggregating every internals import into one compat module with version guards,
(b) deleting the avoidable internals uses, and (c) compiling against a matrix of ESPHome versions in
CI. Keeping the documented plain-component fallback as the escape hatch if the widget registry ever
breaks. The recommended option mix is in section 6.

---

## 1. Dependency inventory

### 1.1 Public / stable dependencies (keep, low churn)

These are documented APIs or long-lived component classes; they break rarely and compile-visibly
when they do.

| Used | Where | Notes |
| --- | --- | --- |
| `esphome.codegen` (`cg`), `esphome.config_validation` (`cv`), `esphome.const` | `__init__.py` throughout | The documented external-component surface |
| `api::CustomAPIDevice` — `subscribe_homeassistant_state()`, `call_homeassistant_service()`, `is_connected()` | `climate_display.h:12`, `climate_display.cpp` | Documented hook for custom components. Good news: 2026.9.1 carries **both** `StringRef` and `std::string` callback overloads (`custom_api_device.h:137–194`), so the read path compiles against either generation's signature |
| `binary_sensor::BinarySensor`, `rotary_encoder::RotaryEncoderSensor`, `font::Font` classes | `__init__.py:54,56,61`, `climate_display.h:24-25` | Stable public component classes; only inline methods used, so no link-time coupling |
| `light.automation.validate_color` + `components.const.css_colors.CSS_COLORS` | imported in `lvgl_compat.py`, used by the ambient color option | ESPHome's "CSS name or `0xRRGGBB`" color surface (the same one the built-in light color options use). Kept behind the compat module anyway, so a move fails in the one version-anchored place |
| `esphome/core/defines.h`, `log.h`, `helpers.h`, `macros.h` | C++ throughout | Core build glue; `VERSION_CODE` + `ESPHOME_VERSION_CODE` (`macros.h`, `version.h`) are the *documented* version-guard mechanism for external components |

### 1.2 LVGL Python internals (the fragile core — no stability promise)

ESPHome's LVGL widget registry has no public extension API; every custom widget type in the wild
uses these paths and re-checks them every release. Locations are as assessed (the Python imports
now all live in `lvgl_compat.py` — see §7 for the implementation status):

| Used | Lines | Contract relied on |
| --- | --- | --- |
| `lvgl.widgets.WidgetType` / `Widget` | 60, 245 | Base class + **self-registration as an import side effect** (into `WIDGET_TYPES` in `lvgl/schemas.py`); constructor arg tuple; `required_component` property; `get_uses()` → `LV_USE_*`/`USE_LVGL_*` mapping; `validate()` runs *before* defaults; `obj_creator()` must return an lvcode **expression** |
| `lvgl.defines` — `CONF_MAIN`, `CONF_DISPLAYS`, `add_define`, `add_lv_use` | 57 | The shared-key/constants module ("the base of the import tree for LVGL"); `add_define` writes `lv_conf.h` (used deliberately for `LV_USE_DRAW_SW_COMPLEX_GRADIENTS`) |
| `lvgl.lvcode` — `lv_add`, `lv_expr` | 58 | LVGL's codegen DSL for its generated-object system |
| `lvgl.types` — `LvType`, `LvCompound` | 59 | Widget-class wrapper (`LvType`) and the C++ compound-object base the generated `set_obj()` wiring expects |
| schema-merge behavior of `container_schema_value` | 181–183 (comment) | Widget `schema` must be a **plain dict** (`base_schema.extend(...)`), not `cv.Schema` |
| pstorage-declaration ordering + `cg.add_global(..., prepend=True)` | 306–325 | Knowledge of *when* codegen emits the widget variable declaration |

Plus one behavioral dependency on the loader itself: **external-component modules are imported lazily
and only when the domain appears as a top-level key**, which is why the bare `climate_display:`
section is required and why import errors surface late (documented in
[troubleshooting/external-components-local-path.md](../troubleshooting/external-components-local-path.md)).

### 1.3 LVGL C API (upstream churn, mediated by ESPHome's pin)

`dial_view.cpp` / `screenshot.cpp` use ~60 distinct `lv_*` functions. ESPHome pins one exact LVGL
release per its own release (9.5.0 at the time of writing), so the component is versioned against
**two** things at once — and the pin moves underneath it (2026.11.x already ships 9.6.0), which is
why the C++ gates on the bundled LVGL version, not the ESPHome version. Notable
version-sensitive uses already hit in this repo (AGENTS.md §4): `lv_timer_create` argument order and
the repeat-count one-shot idiom (9.x vs 8.x), `lv_canvas` + `lv_draw_buf` (`LV_USE_IMAGE` coupling),
`lv_grad_radial_init` semantics, `lv_snapshot_take` behind `add_lv_use("snapshot")`. Within LVGL 9.x
these are quite stable; the risky jump is an ESPHome major-bump that changes the bundled LVGL.

### 1.4 Protocol / runtime behavior facts (unversioned, silently breakable)

Not API symbols, but behaviors that can change without a compile error — the AGENTS.md §4 list:

- HA pushes attribute values as Python `str()` → `hvac_modes` arrives as a **Python repr** (`['off', …]`), not JSON;
- empty `StringRef` payloads are not guaranteed null-terminated;
- LVGL setters always refresh regardless of equality (the render-gating design depends on knowing this);
- the codegen ordering that puts setters after `set_obj()`;
- `LV_USE_DRAW_SW_COMPLEX_GRADIENTS` off ⇒ radial gradients silently draw as linear.

## 2. Why "no version dependency" is not possible today

1. **No public widget-extension API.** `WidgetType` and the lvcode/lv_expr machinery are ESPHome
   private modules (the docstring of `lvgl/defines.py` says it is "the base of the import tree for
   LVGL" — internal plumbing). ESPHome's own widgets are the only intended consumer and they change
   every release cycle (LVGL 8→9 migrated the whole module in 2024.x).
2. **Double versioning.** ESPHome itself + the LVGL library it pins. Even a hypothetical stable
   ESPHome shim cannot make LVGL 9.5 C API calls version-independent.
3. **No declaration mechanism.** External components have no manifest `min_version` gate; the
   official external-components docs tell users to pin. `esphome.const.__version__` (Python) and
   `ESPHOME_VERSION_CODE` (C++) are the only programmatic anchors — usable for *guards*, not for
   *abstracting* the internals.
4. **Behavior contracts are invisible.** Several load-bearing facts (section 1.4) fail silently —
   no amount of version-proofing at the import level covers them; they need a runtime smoke test.

So the realistic goal is **version tolerance** (a wide tested range + cheap re-verification), not
version independence.

## 3. Breakage visibility (drives the test strategy)

| Failure class | Examples | Detected by |
| --- | --- | --- |
| Compile-visible (majority) | renamed imports/functions, `LvCompound` signature change, `add_lv_use` gone, missing `USE_LVGL_FONT`, subscribe callback type | `esphome compile` in CI — cheap |
| Config-visible | schema-merge contract broken (widget YAML no longer validates) | `esphome config` in CI — cheapest |
| **Silent behavioral** | double-created `obj_creator` object (stray-light-box gotcha), setter-always-refreshes regression, `LV_USE_*` mapping change, repr-payload format change, mock-tick skew | on-device screenshot pixel-diff (`tools/screenshot.py` infra) + host unit tests |

The two pure modules (`ClimateViewModel`, `DialGeometry`) already have version-free host tests —
they are unaffected by all of this.

## 4. Options

### Option A — Status quo: pin exactly + upgrade checklist (current state)

Pin one ESPHome version (2026.9.1), re-verify the AGENTS.md §4 list on each upgrade.

- **+** Zero code cost now; every known gotcha is already documented; most breakages are compile-time.
- **−** Every user must match the pin exactly; every upgrade is a full manual re-check with no
  automated safety net; "supported range" is a single point.

### Option B — Aggregate the internals behind one compat module + version guards

Move *every* ESPHome-internals import/symbol in `__init__.py` into a single `lvgl_compat.py` inside
the component (and a matching `#if ESPHOME_VERSION_CODE >= VERSION_CODE(y,m,d)` guard style in C++).
The compat module tries the current path, falls back to older paths, and raises one loud,
actionable error naming the ESPHome version and the symbol that moved.

- **+** A future upgrade breaks *one small file* instead of the whole widget; can declare "supports
  N back to X" where the shim covers known forks; the anchors are public
  (`esphome.const.__version__`, `esphome/core/macros.h`); keeps the full current UX (in-layout widget,
  theming, `width`/`height`).
- **−** Maintains a shim across versions; cannot shim *behavioral* contracts (section 1.4) — those
  still need the checklist + smoke test; a major LVGL-registry refactor (e.g. a new lvcode) could
  make the shim unwriteable — that is what Option E hedges.
- Effort: small (~1 day). Highest value-per-line of the structural options.

### Option C — Delete the avoidable internals uses

Two internals uses are pure optimization and can simply go away:

1. **`_panel_base_size()`** (`__init__.py:123–178`): the only reason it touches `CORE.config`,
   `CONF_DISPLAYS` and `get_display_metadata`. The runtime corrective (`DialView::apply_box_`)
   already makes it unnecessary — removing it costs one extra background re-bake at startup.
2. **`screenshot_after` / `add_lv_use("snapshot")`**: dev-only, already compile-switched; gate it so
   a broken `snapshot` binding degrades to "screenshot disabled" instead of a config error.

- **+** Shrinks the internals surface at near-zero cost; keeps everything else.
- **−** Only removes the *periphery* of the problem — the `WidgetType` core remains.
- Effort: trivial (a few hours, mostly deleting).

### Option D — Multi-version compile matrix (CI)

A CI job that runs `esphome config` (seconds) and `esphome compile` (or `compile --only-generate`,
no ESP-IDF toolchain needed) for a test config (this repo's local `config/test.yaml` — `config/` is
gitignored, so the job would check in its own stand-in, or point at one of the checked-in
`example-elecrow-crowpanels-*.yaml` configs) against a ladder of ESPHome Docker tags
(`ghcr.io/esphome/esphome:2026.9`, `latest`, and the next few monthly releases). Optionally extend to
the screenshot pixel-diff on a bench panel (the cross-build pixel-diff workflow already exists, incl.
the mock-tick-alignment gotcha) for the silent-behavior class.

- **+** Converts "pin + hope" into a *tested support range*; detects the compile-visible majority
  automatically on release day; docker makes it host-cheap (compile only — no flashing needed).
- **−** CI time/toolchain cache management; cannot cover silent behaviors without hardware.
- Effort: moderate (~half a day for config+compile matrix; hardware diff is separate).

### Option E — Architectural fallback: drop the custom widget type

The AGENTS.md-documented fallback: plain ESPHome component (normal `cv.Schema`, public codegen) that
builds the dial in C++ and attaches it to the active page via `LvglComponent::get_screen_active()`.

- **+** Eliminates the *entire fragile stack*: `WidgetType`/`WIDGET_TYPES` self-registration, the
  lvcode DSL, the plain-dict schema contract, `obj_creator` expression semantics, pstorage ordering +
  `add_global(prepend=True)`, and the bare-section import hack. What remains
  (`lvgl_esphome.h`, `LvglComponent`, the LVGL C API, `CustomAPIDevice`) is the more stable half —
  `lvgl_esphome.h` is the interface ESPHome's own C++ LVGL helpers use and has a much slower churn
  rate than the Python registry.
- **−** Loses YAML-level placement, theming, and the widget's `width`/`height` sizing model (the
  component would own layout against the display); a user-visible interface change, plus a
  real refactor of `__init__.py` and parts of the C++ wiring; the panel-size seed becomes *more*
  coupled (must read the display at runtime rather than codegen — fine, the corrective exists).
- Effort: substantial (~several days). **Do not do this preemptively** — keep it as the documented
  escape hatch if Option B's shim ever becomes unwriteable.

### Option F — Rejected paths (for completeness)

- **Vendor a fork of ESPHome's LVGL Python modules into this repo:** license is fine, but it means
  maintaining a private copy of ~4k lines of moving internals forever — strictly worse than a shim.
- **Upstream the widget into ESPHome:** removes all internals risk, but a Home-Assistant-climate-
  specific widget with mock/screenshot dev features is not what ESPHome's core accepts; and upstream
  review would itself gate progress on ESPHome releases.
- **Wait for a public widget API:** no roadmap item exists; the 2024.x LVGL-8→9 migration shows the
  internals churn faster than an API promise would land.
- **Pin LVGL independently of ESPHome:** not possible — the LVGL version is set by the `lvgl:`
  component's codegen (`add_library("lvgl/lvgl", LVGL_VERSION)`).

## 5. Risk summary of the remaining surface (after C)

| Remaining dependency | Churn risk | Breakage mode |
| --- | --- | --- |
| `WidgetType` base class + registration + schema/lvcode contracts | **High** — refactored most release families | mostly compile/config-visible, one silent (double object) |
| `add_lv_use` → `LV_USE_*`/`USE_LVGL_*` mapping | Medium | semi-silent (feature compiles out or renders wrong) |
| `LvCompound` / `lvgl_esphome.h` C++ helpers | Low–medium | compile-visible |
| Bundled LVGL 9.x C API | Low within 9.x, high on a 9→10 jump | compile-visible |
| `CustomAPIDevice` + HA push payload formats | Low API risk, medium behavior risk | payloads: silent (but parsing is lenient); callback types: compile-visible |
| pstorage/codegen ordering | Medium | compile-visible (unqualified class name) |

## 6. Recommendation

1. **Now:** do **Option C** (drop `_panel_base_size`; soft-gate the screenshot lv_use) — free
   surface reduction. Keep **Option A**'s AGENTS.md §4 checklist as the upgrade runbook.
   *Done 2026-11-20 — see §7.*
2. **Next:** add **Option B** — one `lvgl_compat.py` aggregating the internals imports, with
   `esphome.const.__version__` guards and clear failure messages; adopt `ESPHOME_VERSION_CODE`
   guards in C++ for any future fork instead of hard-switching.
   *Done 2026-11-20 — see §7.*
3. **Then:** stand up **Option D**'s config+compile matrix so the declared support range is tested,
   and document "works with ESPHome X.Y+ (tested through …)" in the README + the example configs.
   Extend it with the on-device screenshot diff only for release-bump PRs, where the silent-behavior
   class actually needs exercising.
4. **Contingency only:** **Option E** if a future ESPHome release makes the widget-registry shim
   unwriteable — the fallback is already designed (AGENTS.md) and the runtime box-corrective that it
   needs is already built.

This changes the answer to the original question from "requires exactly 2026.9.1" to
"requires ESPHome ≥ 2026.9, tested through the versions in the CI matrix" — full independence is not
on the table as long as the component registers an LVGL widget type.

## 7. Implementation status (2026-11-20)

Implemented, each as its own commit:

- **C1 — codegen size seed deleted.** `_panel_base_size()` is gone, along with the
  `CLIMATE_DISPLAY_BASE_SIZE` *build define* it emitted; the C++ constant of the same name in
  `dial_geometry.h` stays (it is the 480 px design base the geometry seeds from), so the widget
  always starts from the design base and the runtime corrective (`DialView::apply_box_`) re-seeds
  at first layout. The `CORE.config`/`CONF_DISPLAYS`/`get_display_metadata`/`CONF_ROTATION`
  internals reads are gone with it, and the AGENTS.md §4 re-check list no longer carries the
  "reading the panel size at codegen time" bullet.
- **C2 — screenshot soft-gated.** `add_lv_use` is an optional import; a missing or throwing
  binding (or a missing `"snapshot"` lv_use) warns and ignores `screenshot_after` instead of
  failing the config. Happy-path generated code verified unchanged.
- **B — `components/climate_display/lvgl_compat.py`.** Every LVGL-internals symbol
  (`WidgetType`/`Widget`, `LvType`/`LvCompound`, `lv_add`/`lv_expr`, `CONF_MAIN`, `add_define`,
  `add_lv_use`) is re-exported from this one module: a `SUPPORTED_FROM/THROUGH` line with an
  out-of-range `esphome.const.__version__` warning, and a loud import error naming the line and
  the failing symbol. `__init__.py` now imports no `esphome.components.lvgl.*` module directly;
  AGENTS.md forbids adding such imports elsewhere.

The same seam on the firmware side, `lvgl_compat.h`, came later: the 2026.11.0 certification below
produced the first fork to gate (LVGL 9.6 removed `LV_COLOR_16_SWAP`). Every bundled-LVGL fork now
sits behind one `LV_VERSION_CHECK` gate there (the per-flag setters, the RGB565 byte order), and the
call sites stay version-neutral. Gating the *bundled LVGL* version rather than
`ESPHOME_VERSION_CODE` is deliberate: ESPHome's LVGL pin moves independently of its own version, so
an ESPHome-side guard would branch on the wrong thing.

**2026.11.0 certified (2026-11-20):** `esphome config`, codegen and a full esp32s3 compile pass, and
the certification went through the hardware gate: cross-build screenshot diff on the reference
panel (2026.9.1/LVGL 9.5.0 vs 2026.11.0/LVGL 9.6.0, same config and mock state) lands at
191/230400 pixels (0.083%, max channel delta 9/255, localized to the pip/glow ring — LVGL 9.6
renderer anti-aliasing drift, not state drift). The gate earned its keep: it caught one real
silent breakage — LVGL 9.6 removed `LV_COLOR_16_SWAP` and the screenshot swap flag silently
fell to 0 ([troubleshooting/screenshot-png-colors-scrambled.md](../troubleshooting/screenshot-png-colors-scrambled.md)),
fixed in the component. `SUPPORTED_THROUGH` is now `(2026, 11, 0)`, the project `.venv` and the
reference panel run 2026.11.0, and **the project policy is to stay on the latest ESPHome release**:
certify each release (compile + cross-build screenshot diff), fix what breaks, extend the line.

**2026.11.1 certified (2026-11-29):** a patch release — its 12 fixes touch none of the surfaces this
component builds on (the LVGL component's Python internals and the bundled LVGL version, still 9.6.0,
are both untouched; the `image:`/`display:` fixes are on the raw display pipeline, not the LVGL one).
`lvgl_compat.py` imports all green; `esphome config` and a full esp32s3 compile pass for both test
panels (2.1" and 1.46"), zero warnings; all host tests pass. The hardware gate: cross-build screenshot
diff on the 1.46" panel (2026.11.0 vs 2026.11.1, same config and mock state) came back **byte-identical**
— all 259200 framebuffer bytes equal, not merely close. `SUPPORTED_THROUGH` is now `(2026, 11, 1)`;
the project `.venv` and the 1.46" panel run 2026.11.1.

**2026.11.2 certified (2026-12-05):** another patch release — its 14 fixes touch none of the surfaces
this component builds on. A wheel-level diff (2026.11.1 → 2026.11.2) shows the LVGL component changed
only in `encoders.py` (the native LVGL encoder indev — the widget consumes the `rotary_encoder` sensor
directly, not this) and in `lvgl_esphome.cpp`'s draw-buffer allocation rounding (an internal fix);
every module `lvgl_compat.py` imports (`defines`, `lvcode`, `types`, `widgets`) and the light color
helpers are byte-identical, as are the `api:`/`light:`/`number:`/input components the widget consumes;
the bundled LVGL is still 9.6.0. `lvgl_compat.py` imports all green; `esphome config` and a full
esp32s3 compile pass for both test panels (2.1" and 1.46"), zero component warnings; all host tests
pass. The hardware gate: cross-build screenshot diff on the 1.46" panel (2026.11.1 vs 2026.11.2, same
config and mock state) came back **byte-identical** again — identical PNG hashes, the snapshot buffer
at the same PSRAM address. `SUPPORTED_THROUGH` is now `(2026, 11, 2)`; the project `.venv` and the
1.46" panel run 2026.11.2.

Still open: **Option D**'s automation (a standing CI matrix instead of this one-off manual
certification). No `ESPHOME_VERSION_CODE` guard exists yet — every fork observed so far has been an
LVGL one, and those are gated in `lvgl_compat.h`; adopt the ESPHome macro at the first
ESPHome-side fork. The README states the supported line ("Version support"); the example configs
carry no such statement.
