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
                width: 100%             # required: the fixed-size dial is
                height: 100%            # centered on the widget, which must
                                        # fill the display (config validation
                                        # rejects a widget without a size)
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
import esphome.config_validation as cv
from esphome.components.binary_sensor import BinarySensor
from esphome.components.font import Font
from esphome.components.lvgl.defines import CONF_MAIN, add_define, add_lv_use
from esphome.components.lvgl.lvcode import lv_add, lv_obj
from esphome.components.lvgl.types import LvCompound, LvType
from esphome.components.lvgl.widgets import Widget, WidgetType
from esphome.components.rotary_encoder.sensor import RotaryEncoderSensor
from esphome.const import CONF_ENTITY_ID, CONF_HEIGHT, CONF_WIDTH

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
        # The dial geometry is fixed-size (480x480 panel coordinates) and
        # centered on the widget, so the widget must fill the display; without
        # an explicit size LVGL's default 100x50 clips the dial (see the
        # component's troubleshooting notes). Fail at config time instead.
        if CONF_WIDTH not in value or CONF_HEIGHT not in value:
            raise cv.Invalid(
                "the dial is fixed-size and centered on the widget: it must fill "
                "the display - set width: 100% and height: 100%"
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
        # buttons inside it.
        return lv_obj.create(parent)

    async def to_code(self, w: Widget, config):
        var = w.var
        # The pip's soft edge is a radial gradient; LVGL's software renderer
        # only draws radial/linear/conical gradients with this define (the
        # plain LV_USE_GRADIENT covers linear ones), off by default (ESPHome's
        # own `gradients:` config adds the same define).
        add_define("LV_USE_DRAW_SW_COMPLEX_GRADIENTS")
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
        if (font := config.get(CONF_FONT)) is not None:
            lv_add(var.set_font(await cg.get_variable(font)))
        if (font := config.get(CONF_FONT_DECIMAL)) is not None:
            lv_add(var.set_decimal_font(await cg.get_variable(font)))
        if (font := config.get(CONF_FONT_UNIT)) is not None:
            lv_add(var.set_unit_font(await cg.get_variable(font)))
        if (font := config.get(CONF_FONT_TEXT)) is not None:
            lv_add(var.set_text_font(await cg.get_variable(font)))
        if (font := config.get(CONF_FONT_CHIP)) is not None:
            lv_add(var.set_chip_font(await cg.get_variable(font)))
        if (font := config.get(CONF_FONT_MODE_ICON)) is not None:
            lv_add(var.set_mode_icon_font(await cg.get_variable(font)))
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
