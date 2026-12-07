"""LVGL widget that renders a Home Assistant climate entity as a Material-3
style radial thermostat and acts as a remote for it.

The widget subscribes to the climate entity's state and attributes over the
ESPHome native API; an optional rotary encoder and press button call the
``climate.set_hvac_mode``, ``climate.set_fan_mode`` and
``climate.set_temperature`` services, and Home Assistant pushes the
confirmed state back through the same subscriptions (nothing is polled).
The full behavior - selection states, standby dimming, ambient action LEDs,
brightness levels - is documented in README.md; the design decisions in
AGENTS.md §1.

Usage (requires ``api:`` with ``homeassistant_states: true`` and
``homeassistant_services: true``):

.. code-block:: yaml

    climate_display:  # bare section: registers the widget type

    lvgl:
      pages:
        - id: main_page
          widgets:
            - climate_display:
                width: 100%             # required (with height): the dial
                height: 100%            # scales to the widget's box
                entity_id: climate.living_room_ac
                encoder: knob             # optional: a rotary_encoder sensor
                press_button: knob_press  # optional: a binary_sensor
                mock: true                # optional: simulate HA locally

The bare top-level ``climate_display:`` section is required: ESPHome only
imports an external component's Python module when the config references its
domain, and importing the module is what registers the widget type with LVGL.

This component builds on ESPHome's private LVGL widget internals, which are
aggregated in ``lvgl_compat.py`` - the one place an ESPHome upgrade breaks,
and it warns outside its supported version line. Still pin an ESPHome
version you have compiled against.
"""

from esphome import codegen as cg
import esphome.config_validation as cv
from esphome.components.binary_sensor import BinarySensor
from esphome.components.font import Font
from esphome.components.light import LightState
from esphome.components.number import Number
from esphome.components.rotary_encoder.sensor import RotaryEncoderSensor
from esphome.const import (
    CONF_ENTITY_ID,
    CONF_HEIGHT,
    CONF_WIDTH,
)
import logging

# ESPHome-internals symbols arrive only through lvgl_compat - the single
# version-anchored aggregation point (read it before touching this module).
# add_lv_use may be None there: its only use is the dev-only screenshot.
from .lvgl_compat import (
    CONF_MAIN,
    add_define,
    add_lv_use,
    CSS_COLORS,
    lv_add,
    lv_expr,
    LvCompound,
    LvType,
    validate_color,
    Widget,
    WidgetType,
)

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
CONF_BACKLIGHT = "backlight"
CONF_AMBIENT_LIGHT = "ambient_light"
CONF_AMBIENT_EFFECT = "ambient_effect"
CONF_AMBIENT_HEAT_COLOR = "ambient_heat_color"
CONF_AMBIENT_COOL_COLOR = "ambient_cool_color"
CONF_AMBIENT_BRIGHTNESS = "ambient_brightness"
CONF_AMBIENT_BRIGHTNESS_NUMBER = "ambient_brightness_number"
CONF_ACTIVE_BRIGHTNESS = "active_brightness"
CONF_ACTIVE_BRIGHTNESS_NUMBER = "active_brightness_number"
CONF_HVAC_MODES = "hvac_modes"
CONF_MAX_TEMPERATURE = "max_temperature"
CONF_MIN_TEMPERATURE = "min_temperature"
CONF_MOCK = "mock"
CONF_PIXEL_SHIFT_INTERVAL = "pixel_shift_interval"
CONF_PRESS_BUTTON = "press_button"
CONF_ROTATION = "rotation"
CONF_SCREENSHOT_AFTER = "screenshot_after"
CONF_STANDBY_BRIGHTNESS = "standby_brightness"
CONF_STANDBY_BRIGHTNESS_NUMBER = "standby_brightness_number"
CONF_STANDBY_TIMEOUT = "standby_timeout"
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


def _brightness(value):
    # An absolute 0-255 level on the Home Assistant brightness scale; for a
    # level to adjust live, bind one of this device's number entities.
    try:
        return cv.int_range(min=0, max=255)(value)
    except cv.Invalid as exc:
        raise cv.Invalid(
            "brightness must be an integer 0-255; for a level to adjust live, "
            "bind one of this device's number entities with "
            "*_brightness_number"
        ) from exc


def _number_id(value):
    # A number entity that carries a level (a template number with
    # min_value: 0 / max_value: 255 is the usual shape).
    return cv.use_id(Number)(value)


def _rotation(value):
    # Bounded to +/-45 degrees: rotation compensates a bezel tilt, it is not
    # a general screen rotation. Quarter turns (90/180/270) belong to the
    # display platform's own rotation option - much cheaper than the widget
    # transform this option drives (which stages the subtree in a layer on
    # every refresh).
    try:
        return cv.float_range(min=-45.0, max=45.0)(value)
    except cv.Invalid as exc:
        raise cv.Invalid(
            "rotation must be between -45.0 and 45.0 degrees (it compensates "
            "a glass seated a few degrees off in its bezel); for a 90/180/270 "
            "degree rotation use the display platform's own rotation option"
        ) from exc


def _ambient_color(value):
    # A CSS color name or 0xRRGGBB (the same surface ESPHome's own light
    # color options take); resolves to the integer the C++ side splits into
    # the light's channels.
    color = validate_color(value)
    return color if isinstance(color, int) else CSS_COLORS[color]


# A plain dict, not a cv.Schema: LVGL's container_schema_value merges the
# widget schema into the obj schema with dict.extend().
SCHEMA = {
    cv.Required(CONF_ENTITY_ID): cv.entity_id,
    # The optional inputs driving the selection state machine: encoder to
    # highlight/cycle and adjust, press to select/deselect.
    cv.Optional(CONF_ENCODER): cv.use_id(RotaryEncoderSensor),
    cv.Optional(CONF_PRESS_BUTTON): cv.use_id(BinarySensor),
    # Target temperature adjustment
    cv.Optional(CONF_STEP, default=0.5): cv.float_range(min=0.05, max=5.0),
    cv.Optional(CONF_MIN_TEMPERATURE, default=10.0): cv.float_,
    cv.Optional(CONF_MAX_TEMPERATURE, default=30.0): cv.float_,
    # Startup fallback; the entity's own hvac_modes push takes over (this is
    # also the only source in mock mode, where no push arrives). Include
    # "heat_cool" for dual-setpoint (low/high) support.
    cv.Optional(CONF_HVAC_MODES, default=["off", "heat", "cool"]): cv.ensure_list(
        _hvac_mode
    ),
    # Same fallback rule for the fan control. Empty (the default) keeps it
    # hidden until the entity pushes its fan_modes; set a list to test fan
    # control in mock mode.
    cv.Optional(CONF_FAN_MODES, default=[]): cv.ensure_list(_fan_mode),
    # Physical tilt compensation: pre-rotates the whole dial by signed
    # degrees (clockwise positive) to cancel a glass seated a few degrees
    # off in its bezel. A per-panel value; 0 (the default) applies no
    # rotation. Capped at +/-45: quarter turns belong to the display
    # platform's own rotation option (see _rotation; details in
    # troubleshooting/display-appears-rotated.md).
    cv.Optional(CONF_ROTATION, default=0.0): _rotation,
    # Burn-in pixel shift: every pixel_shift_interval the whole widget is
    # nudged 2 px along a four-step square, so static dial content is never
    # pinned to the same panel cells (LCD image retention - see
    # troubleshooting/ghost-image-after-long-static-display.md). Off by
    # default (0s). A box flush with the panel edge plus a non-zero shift
    # phase leaves stale ~4 px bands along the trailing edges (LVGL
    # repaint gap), so when enabled the view insets a box lacking that
    # edge clearance itself (DialView::autoinset_wiggle_box_; details in
    # troubleshooting/pixel-shift-shows-thin-edge-lines.md).
    cv.Optional(CONF_PIXEL_SHIFT_INTERVAL, default="0s"):
        cv.positive_time_period_milliseconds,
    # Standby: after standby_timeout without encoder/press input the
    # backlight light drops to standby_brightness; any input wakes and
    # restores. Without "backlight" (a light entity driving the panel
    # backlight) nothing visibly dims; standby_timeout: 0s disables standby.
    cv.Optional(CONF_BACKLIGHT): cv.use_id(LightState),
    # Ambient action LEDs: a light entity (e.g. a WS2812 ring) driven from
    # the HVAC action - the configured effect over the configured color
    # while heating/cooling, off otherwise.
    cv.Optional(CONF_AMBIENT_LIGHT): cv.use_id(LightState),
    # Effect name, matched case-insensitively against the light's effects
    # (default "pulse", the built-in breathing look; an addressable_lambda
    # "spin" or "scanner" work on an addressable light).
    cv.Optional(CONF_AMBIENT_EFFECT, default="pulse"): cv.string,
    # Action-LED colors: CSS color name or 0xRRGGBB.
    cv.Optional(CONF_AMBIENT_HEAT_COLOR, default=0xFF4D1A): _ambient_color,
    cv.Optional(CONF_AMBIENT_COOL_COLOR, default=0x1A8CFF): _ambient_color,
    # Ambient LED level 0-255 (unset: the light's own level stands), or
    # ambient_brightness_number binding one of this device's number entities.
    cv.Optional(CONF_AMBIENT_BRIGHTNESS): _brightness,
    cv.Optional(CONF_AMBIENT_BRIGHTNESS_NUMBER): _number_id,
    cv.Optional(CONF_STANDBY_TIMEOUT, default="5min"):
        cv.positive_time_period_milliseconds,
    # Backlight levels 0-255 (standby defaults to 51 = 20%). active_brightness
    # unset: the widget leaves the light alone outside standby and restores
    # its pre-dim level on wake; set: the widget owns and drives that level.
    # standby_brightness must never exceed active_brightness (checked below
    # for the static pair; the view model caps it at runtime regardless).
    cv.Optional(CONF_ACTIVE_BRIGHTNESS): _brightness,
    cv.Optional(CONF_STANDBY_BRIGHTNESS, default=51): _brightness,
    # The same levels carried by number entities of this device (declare them
    # `platform: template`, 0-255): HA shows sliders, automations set them,
    # and each publish is applied at once - even while dimmed. A bound number
    # owns its level from its first publish; out-of-range values clamp.
    cv.Optional(CONF_ACTIVE_BRIGHTNESS_NUMBER): _number_id,
    cv.Optional(CONF_STANDBY_BRIGHTNESS_NUMBER): _number_id,
    # Fonts for the center stack (optional; LVGL default when unset):
    #   font          -> the large current-temperature digits
    #   font_decimal  -> the smaller decimal digit
    #   font_unit     -> the °C unit
    #   font_text     -> the HVAC action and the target row
    #   font_chip     -> the mode/fan card labels
    #   font_mode_icon -> the Material 3 icon font for the cards (the mode
    #                    icon and the fan glyph); without it, or for a mode
    #                    with no icon mapping, cards show text
    cv.Optional(CONF_FONT): cv.use_id(Font),
    cv.Optional(CONF_FONT_DECIMAL): cv.use_id(Font),
    cv.Optional(CONF_FONT_UNIT): cv.use_id(Font),
    cv.Optional(CONF_FONT_TEXT): cv.use_id(Font),
    cv.Optional(CONF_FONT_CHIP): cv.use_id(Font),
    cv.Optional(CONF_FONT_MODE_ICON): cv.use_id(Font),
    # Simulate Home Assistant locally: the widget seeds a fake climate state
    # and applies its own control actions to it, so the full UI can be
    # exercised without an HA server.
    cv.Optional(CONF_MOCK): cv.boolean,
    # Development only: arm a one-shot screen capture N seconds after boot;
    # the device logs the buffer's address and tools/screenshot.py reads it
    # over JTAG. The supporting C++ compiles out when unset. Bounded to an
    # hour: the value becomes a uint32_t ms timer period (silent overflow
    # past ~49.7 days), and a capture waiting longer is never what you want.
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
        # Cross-field checks that can't live in the dict-only schema.
        # Defaults mirrored below: validate() runs before they are applied.
        if value.get(CONF_MIN_TEMPERATURE, 10.0) >= value.get(CONF_MAX_TEMPERATURE, 30.0):
            raise cv.Invalid("min_temperature must be lower than max_temperature")
        # Only the static int pair is comparable here (a *_brightness_number
        # binding carries no value at config time); the view model caps the
        # effective standby level at runtime either way.
        active = value.get(CONF_ACTIVE_BRIGHTNESS)
        standby = value.get(CONF_STANDBY_BRIGHTNESS, 51)
        if isinstance(active, int) and isinstance(standby, int) and standby > active:
            raise cv.Invalid(
                "standby_brightness must not be higher than active_brightness"
            )
        # The ambient knobs are meaningless without an ambient light (the
        # setters are compiled out without a light component, so emitting
        # them would be a C++ error, not a config one).
        ambient_only = (
            CONF_AMBIENT_EFFECT,
            CONF_AMBIENT_HEAT_COLOR,
            CONF_AMBIENT_COOL_COLOR,
            CONF_AMBIENT_BRIGHTNESS,
            CONF_AMBIENT_BRIGHTNESS_NUMBER,
        )
        if CONF_AMBIENT_LIGHT not in value and any(k in value for k in ambient_only):
            raise cv.Invalid(
                "ambient_effect/ambient_heat_color/ambient_cool_color/"
                "ambient_brightness[_number] need ambient_light (the light to drive)"
            )
        # Without width/height, LVGL's default 100x50 applies and the dial
        # renders at that tiny size (troubleshooting/widget-sizing.md). Fail
        # at config time instead.
        if CONF_WIDTH not in value or CONF_HEIGHT not in value:
            raise cv.Invalid(
                "the dial scales to the widget's box, so the size must be "
                "explicit: set width/height to 100% for the full panel, or to "
                "px sizes for a sub-panel dial (unset falls back to LVGL's "
                "100x50)"
            )
        return value

    def get_uses(self) -> tuple:
        # LVGL features the C++ code calls directly; each name enables the
        # matching LV_USE_* in the generated lv_conf.h:
        #   arc    -> lv_arc_create / lv_arc_set_angles (the temperature dial)
        #   label  -> lv_label_create / lv_label_set_text
        #   button -> lv_button_create (the mode/fan cards)
        #   flex   -> lv_obj_set_flex_flow / lv_obj_set_flex_align
        #   canvas -> lv_canvas_create / lv_canvas_set_draw_buf (the pre-baked
        #             background); "image" comes along because lv_canvas_t
        #             embeds an LV_USE_IMAGE-guarded lv_image_t
        #   font   -> USE_LVGL_FONT: enables font::Font::get_lv_font()
        return ("arc", "label", "button", "flex", "canvas", "image", "font")

    async def obj_creator(self, parent, config):
        # A bare container object; the C++ widget builds its own inside it.
        # Must return an lvcode *expression* like the default: returning
        # lv_obj.create(parent) (a statement) makes codegen create the object
        # twice - an orphan default-styled object on the page plus the real
        # one (troubleshooting/stray-light-box-on-page.md).
        return lv_expr.call("obj_create", parent)

    async def to_code(self, w: Widget, config):
        var = w.var
        # The pip's soft edge is a radial gradient: the SW renderer needs this
        # define (LV_USE_GRADIENT alone only covers linear), off by default.
        add_define("LV_USE_DRAW_SW_COMPLEX_GRADIENTS")
        # Geometry always seeds from the 480 px design base (dial_geometry.h);
        # DialView::apply_box_ re-seeds to the resolved box at first layout,
        # so off-design panels pay one startup re-bake and the config keeps no
        # ESPHome-internals read of the display.
        # Prepend: the widget's pstorage declaration (unqualified ClimateDisplay)
        # is emitted before this to_code runs, so the using-directive must
        # precede it in the generated main.cpp.
        cg.add_global(climate_display_ns.using, prepend=True)
        lv_add(var.set_entity_id(config[CONF_ENTITY_ID]))
        lv_add(var.set_temp_step(config[CONF_STEP]))
        lv_add(var.set_min_temperature(config[CONF_MIN_TEMPERATURE]))
        lv_add(var.set_max_temperature(config[CONF_MAX_TEMPERATURE]))
        lv_add(var.set_hvac_modes(config[CONF_HVAC_MODES]))
        lv_add(var.set_fan_modes(config[CONF_FAN_MODES]))
        # Only a non-zero rotation costs anything; the default emits nothing.
        if (rotation := config.get(CONF_ROTATION, 0.0)) != 0.0:
            lv_add(var.set_rotation(rotation))
        # Optional center-stack fonts: each key maps to the setter forwarding it
        # to the DialView (w.var is a codegen MockObj, so getattr emits the call).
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
        # Standby dimming: the backlight light plus the view model's standby
        # settings. A level is either a static int or carried by one of the
        # device's own number entities (wired below).
        if (backlight := config.get(CONF_BACKLIGHT)) is not None:
            lv_add(var.set_backlight(await cg.get_variable(backlight)))
        if (ambient := config.get(CONF_AMBIENT_LIGHT)) is not None:
            lv_add(var.set_ambient_light(await cg.get_variable(ambient)))
            lv_add(var.set_ambient_effect(config[CONF_AMBIENT_EFFECT]))
            lv_add(var.set_ambient_heat_color(config[CONF_AMBIENT_HEAT_COLOR]))
            lv_add(var.set_ambient_cool_color(config[CONF_AMBIENT_COOL_COLOR]))
        lv_add(var.set_standby_timeout(config[CONF_STANDBY_TIMEOUT]))
        lv_add(var.set_pixel_shift_interval(config[CONF_PIXEL_SHIFT_INTERVAL]))
        # Levels: the static values first, then the number entities that
        # carry the same levels (the widget listens to those locally, so a
        # slider move or the entity's own setup() publish drives the level
        # with no Home Assistant round trip - mock mode included).
        for conf_key, setter in (
            (CONF_ACTIVE_BRIGHTNESS, var.set_active_brightness),
            (CONF_STANDBY_BRIGHTNESS, var.set_standby_brightness),
            (CONF_AMBIENT_BRIGHTNESS, var.set_ambient_brightness),
        ):
            if (level := config.get(conf_key)) is not None:
                lv_add(setter(level))
        for conf_key, setter in (
            (CONF_ACTIVE_BRIGHTNESS_NUMBER, var.set_active_brightness_number),
            (CONF_STANDBY_BRIGHTNESS_NUMBER, var.set_standby_brightness_number),
            (CONF_AMBIENT_BRIGHTNESS_NUMBER, var.set_ambient_brightness_number),
        ):
            if (num := config.get(conf_key)) is not None:
                lv_add(setter(await cg.get_variable(num)))
        # Last: set_mock() starts the simulation and needs the UI (built by
        # set_obj) and the other configuration setters to have run.
        if config.get(CONF_MOCK):
            lv_add(var.set_mock())
        if (delay := config.get(CONF_SCREENSHOT_AFTER)) is not None:
            # Enable LVGL's snapshot module, compile in the dev-only C++
            # module, and arm the one-shot capture; the PNG is encoded on the
            # host after the JTAG read (tools/screenshot.py). Soft-gated: a
            # release where the snapshot binding moved warns and ignores
            # screenshot_after rather than failing the config.
            if add_lv_use is None:
                LOGGER.warning(
                    "climate_display: this ESPHome version does not expose "
                    "lvgl add_lv_use; screenshot_after disabled (dev-only feature)"
                )
            else:
                try:
                    add_lv_use("snapshot")
                except Exception as exc:  # noqa: BLE001 - degrade, don't break config
                    LOGGER.warning(
                        "climate_display: could not enable LVGL's snapshot module "
                        "(%s); screenshot_after disabled (dev-only feature)",
                        exc,
                    )
                else:
                    cg.add_define("CLIMATE_DISPLAY_SCREENSHOT")
                    lv_add(var.set_screenshot_after(delay))


ClimateDisplayWidget()
