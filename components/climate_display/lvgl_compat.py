"""Single aggregation point for ESPHome's Python-internals imports.

Registering ``climate_display`` as an LVGL widget type builds on ESPHome's
private LVGL machinery - the widget registry, the lvcode codegen DSL, the
define/lv_use emission (see docs/esphome-internals-dependencies.md) - plus a
few helper locations outside LVGL (the light component's color validator).
None of it carries a stability promise, so no other module in this component
imports it directly: every symbol is re-exported from here, version-anchored.
When an upgrade moves a symbol, *this file alone* fails, with an error naming
the supported line and the failing import.

Do not add ESPHome-internals imports elsewhere in the component; extend this
module instead. The C++ side has the same seam: ``lvgl_compat.h``.
"""

import logging

from esphome.const import __version__ as ESPHOME_VERSION

LOGGER = logging.getLogger(__name__)

# The version line this component is developed and compile-tested against.
# Policy: track the latest ESPHome release - verify it (compile + on-device
# screenshot diff on the reference panel) and extend the line when it passes
# (docs/esphome-internals-dependencies.md, section 7). 2026.11.0 verified
# 2026-11-20 (bundles LVGL 9.6.0; one component fix was needed -
# troubleshooting/screenshot-png-colors-scrambled.md). 2026.11.1 verified
# 2026-11-29 (same LVGL 9.6.0; a patch release that touches none of the
# surfaces this component uses - the cross-build screenshot diff came out
# byte-identical). 2026.11.2 verified 2026-12-05 (same LVGL 9.6.0; a patch
# release whose two LVGL changes are both off this component's surfaces -
# encoders.py, the native indev this widget does not use, and the draw-buffer
# allocation rounding inside lvgl_esphome.cpp; the cross-build screenshot diff
# came out byte-identical again).
SUPPORTED_FROM = (2026, 9, 0)
SUPPORTED_THROUGH = (2026, 11, 2)


def _version_tuple(version: str) -> tuple:
    """Parse '2026.9.1' (also -beta/-dev suffixed) to an int tuple."""
    parts = []
    for field in version.split(".")[:3]:
        digits = ""
        for char in field:
            if not char.isdigit():
                break
            digits += char
        parts.append(int(digits or "0"))
    return tuple(parts)


_VERSION = _version_tuple(ESPHOME_VERSION)
if not (SUPPORTED_FROM <= _VERSION <= SUPPORTED_THROUGH):
    LOGGER.warning(
        "climate_display: ESPHome %s is outside the supported line %s-%s; "
        "the private LVGL widget internals this component builds on may have "
        "moved (docs/esphome-internals-dependencies.md)",
        ESPHOME_VERSION,
        ".".join(str(p) for p in SUPPORTED_FROM),
        ".".join(str(p) for p in SUPPORTED_THROUGH),
    )

try:
    # The LVGL widget-type registration surface.
    from esphome.components.lvgl.defines import CONF_MAIN, add_define
    from esphome.components.lvgl.lvcode import lv_add, lv_expr
    from esphome.components.lvgl.types import LvCompound, LvType
    from esphome.components.lvgl.widgets import Widget, WidgetType
except ImportError as exc:
    # The loader would surface this only as the much later "Unknown widget
    # type" (troubleshooting/external-components-local-path.md), so the full
    # explanation belongs here, at the failing import.
    _msg = (
        f"climate_display: could not import ESPHome's private LVGL widget "
        f"internals ({exc}). This component builds against ESPHome "
        f"{'.'.join(str(p) for p in SUPPORTED_FROM)}- "
        f"{'.'.join(str(p) for p in SUPPORTED_THROUGH)} (running "
        f"{ESPHOME_VERSION}); update components/climate_display/lvgl_compat.py "
        f"to the moved symbol's new location, or pin a supported ESPHome "
        f"version."
    )
    LOGGER.error("%s", _msg)
    raise ImportError(_msg) from exc

try:
    # The light component's "CSS name or 0xRRGGBB" color validator and the
    # CSS table. Not LVGL internals, but the aggregation rule is the same:
    # these are ESPHome helper locations, not a public API.
    from esphome.components.const.css_colors import CSS_COLORS
    from esphome.components.light.automation import validate_color
except ImportError as exc:
    _msg = (
        f"climate_display: could not import ESPHome's light color helpers "
        f"({exc}). This component builds against ESPHome "
        f"{'.'.join(str(p) for p in SUPPORTED_FROM)}- "
        f"{'.'.join(str(p) for p in SUPPORTED_THROUGH)} (running "
        f"{ESPHOME_VERSION}); update components/climate_display/lvgl_compat.py "
        f"to the moved symbol's new location, or pin a supported ESPHome "
        f"version."
    )
    LOGGER.error("%s", _msg)
    raise ImportError(_msg) from exc

# Soft-gated on purpose: only the dev-only screenshot_after calls it, so a
# release where the binding moved must degrade the capture, not break the
# user's config. Callers must check for None.
try:
    from esphome.components.lvgl.defines import add_lv_use
except ImportError:
    add_lv_use = None
