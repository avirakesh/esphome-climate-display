"""LVGL widget that renders a Home Assistant climate entity in a Material-3-style radial
thermostat and acts as a remote for it.

The widget subscribes to the climate entity's state and attributes over the
ESPHome native API and renders a 270-degree temperature dial with setpoint
handles (two of them in ``heat_cool`` mode), the current temperature, the
target temperature (or low/high bounds), the HVAC mode, the fan mode (when
the entity exposes fan modes) and the HVAC action.
Controls (an optional rotary encoder and an optional press button)
call the ``climate.set_hvac_mode``, ``climate.set_fan_mode`` and
``climate.set_temperature`` services.
Home Assistant applies the change and pushes the confirmed state back through
the same subscriptions, so the panel only ever shows what HA has actually set
(no optimistic UI, no polling).

Interaction model: the display starts idle (nothing highlighted). Rotating
the encoder highlights controls in sequence (the mode card, then the target
or the low/high handles in heat_cool); pressing selects the highlighted
control. Once selected, rotating nudges its value and pressing returns to
highlight mode. After 30 s without input the display returns to idle.

Usage (requires ``api:`` with ``homeassistant_states: true`` and
``homeassistant_services: true``):

.. code-block:: yaml

    climate_display:  # bare section: registers the widget type

    lvgl:
      pages:
        - id: main_page
          widgets:
            - climate_display:
                width: 100%             # required: the dial scales to the
                height: 100%            # widget's box (px sizes make a
                                        # sub-panel dial; an unset size
                                        # falls back to LVGL's 100x50)
                entity_id: climate.living_room_ac
                encoder: knob             # optional: a rotary_encoder sensor
                press_button: knob_press  # optional: a binary_sensor
                mock: true                # optional: simulate HA locally (panel testing)

The bare top-level ``climate_display:`` section is required: ESPHome only
imports an external component's Python module when the config references its
domain, and importing the module is what registers the widget type with LVGL.

Note: this component builds on ESPHome's LVGL Python internals, which are not
a stable public API. Pin the ESPHome version you develop against.
"""

from esphome import codegen as cg
from esphome import core as esphome_core
import esphome.config_validation as cv
from esphome.components.binary_sensor import BinarySensor
from esphome.components.display import get_display_metadata
from esphome.components.font import Font
from esphome.components.lvgl.defines import CONF_DISPLAYS, CONF_MAIN, add_define, add_lv_use
from esphome.components.lvgl.lvcode import lv_add, lv_expr
from esphome.components.lvgl.types import LvCompound, LvType
from esphome.components.lvgl.widgets import Widget, WidgetType
from esphome.components.rotary_encoder.sensor import RotaryEncoderSensor
from esphome.const import (
    CONF_ENTITY_ID,
    CONF_HEIGHT,
    CONF_ROTATION,
    CONF_WIDTH,
)
import logging

LOGGER = logging.getLogger(__name__)

# A bare top-level section is required in the user's YAML. It exists only to
# make the loader import this module, which registers the widget type below
# (the widget itself is configured inside the ``lvgl:`` pages).
CONFIG_SCHEMA = cv.Schema({})

api_ns = cg.esphome_ns.namespace("api")
climate_display_ns = cg.esphome_ns.namespace("climate_display")

# C++ class: ClimateDisplay : public api::CustomAPIDevice, public lvgl::LvCompound
ClimateDisplay = LvType(
    "ClimateDisplay",
    parents=(api_ns.class_("CustomAPIDevice"), LvCompound),
)

CONF_ENCODER = "encoder"
CONF_FAN_MODES = "fan_modes"
CONF_FONT = "font"
CONF_FONT_DECIMAL = "font_decimal"
CONF_FONT_UNIT = "font_unit"
CONF_FONT_TEXT = "font_text"
CONF_FONT_CHIP = "font_chip"
CONF_FONT_MODE_ICON = "font_mode_icon"
CONF_HVAC_MODES = "hvac_modes"
CONF_MAX_TEMPERATURE = "max_temperature"
CONF_MIN_TEMPERATURE = "min_temperature"
CONF_MOCK = "mock"
CONF_PRESS_BUTTON = "press_button"
CONF_SCREENSHOT_AFTER = "screenshot_after"
CONF_STEP = "step"

# The standard HVAC modes of a Home Assistant climate entity.
HVAC_MODES = ("off", "heat", "cool", "auto", "heat_cool", "fan_only", "dry")


def _hvac_mode(value):
    if isinstance(value, bool):
        # YAML 1.1 parses an unquoted `off` as the boolean False.
        value = "off" if value is False else "on"
    return cv.Any(*HVAC_MODES)(value)


def _fan_mode(value):
    if isinstance(value, bool):
        # YAML 1.1 parses an unquoted `off` as the boolean False.
        value = "off" if value is False else "on"
    elif isinstance(value, int):
        # Numeric fan speeds (1..4 on variable-speed units) arrive unquoted.
        value = str(value)
    return cv.string_strict(value)


def _panel_base_size():
    """The build-time geometry seed: the smaller edge of the display the
    LVGL component drives, in LVGL coordinates (rotation-aware).

    The C++ widget starts from this and corrects to the widget's real box
    when first laid out (DialView::apply_box_), so a None here - or a wrong
    guess - only means one re-bake at startup, never a wrong layout.

    New ESPHome-internals dependency, re-check on upgrades: reading the
    'lvgl' and 'display' domain configs and display metadata (their
    config-time stand-ins for lv_display's resolution).
    """
    # The 'lvgl' domain has no CONF_ constant; the key is the domain string.
    # lvgl is a multi-conf domain: the validated value is a list of sections.
    # (Our widget lives in one of them; several sections with different
    # displays is exotic - take the first, the runtime corrective covers it.)
    lvgl_sections = esphome_core.CORE.config.get("lvgl") or []
    if isinstance(lvgl_sections, dict):
        lvgl_sections = [lvgl_sections]
    if not lvgl_sections:
        return None
    lvgl_config = lvgl_sections[0]
    displays = lvgl_config.get(CONF_DISPLAYS) or []
    if len(displays) != 1:
        LOGGER.warning(
            "climate_display: no single LVGL display to seed the dial size from "
            "(%d configured); using the compile-time fallback",
            len(displays),
        )
        return None
    meta = get_display_metadata(displays[0])
    width, height = meta.width, meta.height
    if width <= 0 or height <= 0:
        LOGGER.warning(
            "climate_display: display %s has no statically known resolution; "
            "using the compile-time fallback",
            displays[0].id,
        )
        return None
    # Rotation: the lvgl domain's own setting is what rotates the LVGL
    # display (ESPHome applies it via the LVGL component); the display
    # config's rotation is the same knob seen driver-side. They should not
    # disagree; when they do, skip the seed rather than guess.
    lvgl_rotation = lvgl_config.get(CONF_ROTATION) or 0
    if lvgl_rotation and meta.rotation and lvgl_rotation != meta.rotation:
        LOGGER.warning(
            "climate_display: lvgl rotation %s disagrees with display rotation %s; "
            "using the compile-time fallback",
            lvgl_rotation,
            meta.rotation,
        )
        return None
    if (lvgl_rotation or meta.rotation) % 180 == 90:
        # 90/270 swap LVGL's horizontal/vertical resolution.
        width, height = height, width
    return min(width, height)


# Plain dict (not a cv.Schema): LVGL merges this into the obj schema, which
# requires dict-based schemas.
SCHEMA = {
    cv.Required(CONF_ENTITY_ID): cv.entity_id,
    # Optional inputs driving the selection state machine (see the module
    # docstring):
    #   encoder      -> highlight/select a control, then adjust it
    #   press_button -> select / deselect the highlighted control
    cv.Optional(CONF_ENCODER): cv.use_id(RotaryEncoderSensor),
    cv.Optional(CONF_PRESS_BUTTON): cv.use_id(BinarySensor),
    # Target temperature adjustment
    cv.Optional(CONF_STEP, default=0.5): cv.float_range(min=0.05, max=5.0),
    cv.Optional(CONF_MIN_TEMPERATURE, default=10.0): cv.float_,
    cv.Optional(CONF_MAX_TEMPERATURE, default=30.0): cv.float_,
    # HVAC modes the mode control can select. This is only the startup
    # fallback: once the entity's own "hvac_modes" attribute is pushed from
    # Home Assistant it takes over (in mock mode no push arrives, so this
    # list is what the simulation cycles). Include "heat_cool" for
    # dual-setpoint (low/high) support.
    cv.Optional(CONF_HVAC_MODES, default=["off", "heat", "cool"]): cv.ensure_list(
        _hvac_mode
    ),
    # Fan modes the fan control can select. This is only the startup
    # fallback: once the entity's own "fan_modes" attribute is pushed from
    # Home Assistant it takes over. Empty (the default) keeps the fan
    # control hidden until the entity pushes its list; set a list (e.g.
    # [off, low, medium, high]) to test fan control in mock mode, where no
    # push arrives.
    cv.Optional(CONF_FAN_MODES, default=[]): cv.ensure_list(_fan_mode),
    # Fonts for the center stack (optional; the LVGL default font is used
    # when not set):
    #   font          -> the large current-temperature digits
    #   font_decimal  -> the smaller decimal digit
    #   font_unit     -> the °C unit
    #   font_text     -> the HVAC action and the target row
    #   font_chip     -> the mode/fan card labels
    #   font_mode_icon -> the Material 3 icon font for the cards: the mode
    #                    card's mode icon and the fan card's fan glyph (an
    #                    icon font carrying the Material Symbols codepoints
    #                    the widget maps to; without it the cards show text
    #                    only). The card shows its text label when this is
    #                    unset or the mode has no icon mapping
    cv.Optional(CONF_FONT): cv.use_id(Font),
    cv.Optional(CONF_FONT_DECIMAL): cv.use_id(Font),
    cv.Optional(CONF_FONT_UNIT): cv.use_id(Font),
    cv.Optional(CONF_FONT_TEXT): cv.use_id(Font),
    cv.Optional(CONF_FONT_CHIP): cv.use_id(Font),
    cv.Optional(CONF_FONT_MODE_ICON): cv.use_id(Font),
    # Simulate Home Assistant locally (development / panel testing): the
    # widget seeds a fake climate state and applies its own control actions
    # to it, so the full UI can be exercised without an HA server.
    cv.Optional(CONF_MOCK): cv.boolean,
    # Development only: ``screenshot_after: <seconds>`` arms a one-shot
    # capture that many seconds after boot. The device snapshots the active
    # screen into a buffer it keeps alive and logs its address/size; the host
    # reads that memory over JTAG and writes a PNG (tools/screenshot.py).
    # The supporting C++ module is compiled out entirely when this is unset.
    # Bounded: the seconds value becomes a uint32_t ms timer period on the
    # device (silent overflow past ~49.7 days), and a dev capture waiting
    # longer than an hour is never intentional.
    cv.Optional(CONF_SCREENSHOT_AFTER): cv.int_range(min=1, max=3600),
}


class ClimateDisplayWidget(WidgetType):
    """The ``climate_display`` LVGL widget."""

    def __init__(self):
        super().__init__(
            "climate_display",
            ClimateDisplay,
            (CONF_MAIN,),
            schema=SCHEMA,
        )

    @property
    def required_component(self):
        # Enforced at config validation time; the C++ static_asserts in
        # custom_api_device.h additionally catch missing
        # homeassistant_states/homeassistant_services flags.
        return "api"

    def validate(self, value):
        # Cross-field checks that can't live in the (dict-only) schema.
        # Defaults mirror SCHEMA; validate() runs before they are applied.
        if value.get(CONF_MIN_TEMPERATURE, 10.0) >= value.get(CONF_MAX_TEMPERATURE, 30.0):
            raise cv.Invalid("min_temperature must be lower than max_temperature")
        # The dial scales to the widget's resolved box, but the box must be
        # explicit: without width/height LVGL's default 100x50 applies and
        # the dial renders at that tiny size (see the component's
        # troubleshooting notes). Fail at config time instead.
        if CONF_WIDTH not in value or CONF_HEIGHT not in value:
            raise cv.Invalid(
                "the dial scales to the widget's box, so the size must be "
                "explicit: set width/height to 100% for the full panel, or to "
                "px sizes for a sub-panel dial (unset falls back to LVGL's "
                "100x50)"
            )
        return value

    def get_uses(self) -> tuple:
        # LVGL features the C++ widget uses directly (not through YAML widget
        # schemas); these enable the matching LV_USE_* in the generated
        # lv_conf.h:
        #   arc    -> lv_arc_create / lv_arc_set_angles (the temperature dial)
        #   label  -> lv_label_create / lv_label_set_text
        #   button -> lv_button_create (the mode/fan cards)
        #   flex   -> lv_obj_set_flex_flow / lv_obj_set_flex_align (the target
        #             row under the temperature)
        #   canvas -> lv_canvas_create / lv_canvas_set_draw_buf (the pre-baked
        #             background + state glow); "image" comes along because
        #             lv_canvas_t embeds an lv_image_t (LV_USE_IMAGE guard)
        #   font   -> USE_LVGL_FONT: enables font::Font::get_lv_font()
        return ("arc", "label", "button", "flex", "canvas", "image", "font")

    async def obj_creator(self, parent, config):
        # A plain container object; the C++ widget builds its own labels and
        # buttons inside it. Must return an *expression* like the default
        # WidgetType.obj_creator does: returning lv_obj.create(parent) (a
        # statement wrapper) makes codegen emit it twice - once as a
        # standalone line (an orphaned default-styled object on the page,
        # invisible under a 100%-size widget, exposed by sub-page sizes) and
        # once inside set_obj().
        return lv_expr.call("obj_create", parent)

    async def to_code(self, w: Widget, config):
        var = w.var
        # The pip's soft edge is a radial gradient; LVGL's software renderer
        # only draws radial/linear/conical gradients with this define (the
        # plain LV_USE_GRADIENT covers linear ones), off by default (ESPHome's
        # own `gradients:` config adds the same define).
        add_define("LV_USE_DRAW_SW_COMPLEX_GRADIENTS")
        # Build-time geometry seed (dial_geometry.h): scale the 480 px design
        # constants to the panel the LVGL component drives. The runtime
        # size-change corrective (DialView::apply_box_) covers anything this
        # static read cannot see (sub-page px sizes, no-seed setups).
        if (base := _panel_base_size()) is not None:
            # cg.add_define (not lvgl's add_define, which emits into
            # lv_conf.h): the core defines header reaches the component's
            # translation units.
            cg.add_define("CLIMATE_DISPLAY_BASE_SIZE", base)
        # Prepend: the widget variable's pstorage declaration (which names
        # ClimateDisplay unqualified) is added before this to_code runs, so
        # the using-directive must precede it in the generated main.cpp.
        cg.add_global(climate_display_ns.using, prepend=True)
        lv_add(var.set_entity_id(config[CONF_ENTITY_ID]))
        lv_add(var.set_temp_step(config[CONF_STEP]))
        lv_add(var.set_min_temperature(config[CONF_MIN_TEMPERATURE]))
        lv_add(var.set_max_temperature(config[CONF_MAX_TEMPERATURE]))
        lv_add(var.set_hvac_modes(config[CONF_HVAC_MODES]))
        lv_add(var.set_fan_modes(config[CONF_FAN_MODES]))
        # Optional center-stack fonts: each maps a config key to the setter
        # that forwards it to the DialView. w.var is a codegen MockObj, so
        # getattr(var, name)(...) emits the call.
        for conf_key, setter_name in (
            (CONF_FONT, "set_font"),
            (CONF_FONT_DECIMAL, "set_decimal_font"),
            (CONF_FONT_UNIT, "set_unit_font"),
            (CONF_FONT_TEXT, "set_text_font"),
            (CONF_FONT_CHIP, "set_chip_font"),
            (CONF_FONT_MODE_ICON, "set_mode_icon_font"),
        ):
            if (font := config.get(conf_key)) is not None:
                lv_add(getattr(var, setter_name)(await cg.get_variable(font)))
        if (encoder := config.get(CONF_ENCODER)) is not None:
            lv_add(var.set_encoder(await cg.get_variable(encoder)))
        if (button := config.get(CONF_PRESS_BUTTON)) is not None:
            lv_add(var.set_press_button(await cg.get_variable(button)))
        # Last: set_mock() starts the simulation and needs the UI (built by
        # set_obj) and the other configuration setters to have run.
        if config.get(CONF_MOCK):
            lv_add(var.set_mock())
        if (delay := config.get(CONF_SCREENSHOT_AFTER)) is not None:
            # Enable LVGL's snapshot module in the generated lv_conf.h (off by
            # default), mark the dev-only C++ module for compilation, and arm
            # the one-shot capture. No lodepng: the PNG is encoded on the host
            # after it reads the raw buffer over JTAG (tools/screenshot.py).
            add_lv_use("snapshot")
            cg.add_define("CLIMATE_DISPLAY_SCREENSHOT")
            lv_add(var.set_screenshot_after(delay))


ClimateDisplayWidget()
