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

After ``standby_timeout`` (default 5 min) without any encoder/press input
the display enters standby: the ``backlight`` light drops to
``standby_brightness``. Any input wakes it back to idle - the wake input
itself is consumed (it wakes the display, it does not start the highlight
cycle or select) - and restores ``active_brightness`` (or the level the
light had before dimming, when no active level is configured). Both
levels are an absolute integer 0-255, optionally carried by a number
entity of this device (``active_brightness_number`` /
``standby_brightness_number``) so the level is a slider in Home
Assistant and any automation can set it; the widget listens locally, so
that works with Home Assistant disconnected and in mock mode too. The
standby level never exceeds the active one: static int pairs are checked
at config time, and the view model caps the effective standby level at
runtime (whatever feeds the pair). Without a ``backlight`` the timeout has
no visible effect; ``standby_timeout: 0s`` disables standby.

An optional ``ambient_light`` (e.g. the CrowPanel's WS2812 ring) tracks the
HVAC action: pulsing (breathing) orange/red while heating, pulsing blue
while cooling, off in every other action. The effect name is selectable
with ``ambient_effect`` (default ``pulse``; any effect the light defines -
on an addressable light e.g. an ``addressable_lambda`` "spin"), the two
action colors with ``ambient_heat_color`` / ``ambient_cool_color`` (a CSS
color name or ``0xRRGGBB``), and the level with ``ambient_brightness`` (an
absolute 0-255 value; unset leaves the light's own level alone) or
``ambient_brightness_number`` (one of this device's number entities, so
HA gets a slider and automations a target).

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
a stable public API. Those imports are aggregated in ``lvgl_compat.py`` (one
version-anchored place to fix on an ESPHome bump, warning outside the
supported version line); still pin an ESPHome version you have compiled
against.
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
# version-anchored aggregation point for the private LVGL widget machinery
# (read it before touching this module). add_lv_use may be None there: the
# only use is the soft-gated dev-only screenshot below.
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
CONF_PRESS_BUTTON = "press_button"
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
    # A brightness level is an absolute integer on the Home Assistant
    # brightness scale (0-255). A level the user adjusts live is a number
    # entity of this device (see the *_brightness_number options): local, so
    # it works with Home Assistant disconnected and in mock mode too.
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


def _ambient_color(value):
    # A CSS color name or a 0xRRGGBB value - the same surface ESPHome's own
    # light color options take - resolved to the 0xRRGGBB integer the C++
    # side splits into the light's RGB channels.
    color = validate_color(value)
    return color if isinstance(color, int) else CSS_COLORS[color]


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
    # Standby: after standby_timeout without any encoder/press input the
    # display dims - the backlight light drops to standby_brightness. Any
    # input wakes it back to idle and restores the active level; the wake
    # input is consumed (it does not start the highlight cycle or select).
    # The timeout is anchored on user input only: Home Assistant state
    # pushes never delay standby. Without "backlight" (a light entity
    # driving the panel backlight, e.g. a monochromatic light over the
    # LEDC output) nothing visibly dims; standby_timeout: 0s disables
    # standby.
    cv.Optional(CONF_BACKLIGHT): cv.use_id(LightState),
    # Ambient action LEDs (optional): a light entity (e.g. an ESPHome
    # esp32_rmt_led_strip WS2812 ring) driven from the HVAC action - the
    # configured effect over the configured action color while heating /
    # cooling, off in every other action. The light should define the
    # built-in "pulse" effect (the breathing look); the widget sets
    # effect+color.
    cv.Optional(CONF_AMBIENT_LIGHT): cv.use_id(LightState),
    # Effect name for the ambient cue (matched case-insensitively against
    # the light's effects; the light must define one with this name).
    # Default "pulse"; any ESPHome light effect works - on an addressable
    # light e.g. an addressable_lambda "spin" or "scanner".
    cv.Optional(CONF_AMBIENT_EFFECT, default="pulse"): cv.string,
    # Action-LED colors: a CSS color name or a 0xRRGGBB value (the same
    # surface ESPHome's light color options take). Defaults: orange/red
    # while heating, blue while cooling.
    cv.Optional(CONF_AMBIENT_HEAT_COLOR, default=0xFF4D1A): _ambient_color,
    cv.Optional(CONF_AMBIENT_COOL_COLOR, default=0x1A8CFF): _ambient_color,
    # Ambient LED level: an absolute integer 0-255 (unset: the light's own
    # level stands - one set from HA, an automation or the light's defaults
    # is left alone), or ambient_brightness_number binding one of this
    # device's number entities, followed live.
    cv.Optional(CONF_AMBIENT_BRIGHTNESS): _brightness,
    cv.Optional(CONF_AMBIENT_BRIGHTNESS_NUMBER): _number_id,
    cv.Optional(CONF_STANDBY_TIMEOUT, default="5min"):
        cv.positive_time_period_milliseconds,
    # Backlight levels: absolute integers 0-255 (the Home Assistant
    # brightness scale). standby_brightness defaults to 51 (= 20% of 255).
    # active_brightness unset means the widget leaves the light alone outside
    # standby, restoring the level the light had before dimming on wake; set
    # means it owns and drives that level.
    # standby_brightness must never exceed active_brightness: static int
    # pairs are checked at config time, and the view model caps the
    # effective standby level at the active one whatever feeds them.
    cv.Optional(CONF_ACTIVE_BRIGHTNESS): _brightness,
    cv.Optional(CONF_STANDBY_BRIGHTNESS, default=51): _brightness,
    # The same levels carried by number entities of this device (declare
    # them `platform: template` with min_value 0 / max_value 255): HA shows
    # sliders for them, the dashboard or any automation sets them, and each
    # publish is applied at once - including while the panel is dimmed. A
    # bound number owns its level from its first publish (its setup() pushes
    # the initial/restored value); the static options above are the fallback
    # before that, and out-of-range values clamp.
    cv.Optional(CONF_ACTIVE_BRIGHTNESS_NUMBER): _number_id,
    cv.Optional(CONF_STANDBY_BRIGHTNESS_NUMBER): _number_id,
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
        # The standby level must not exceed the active level. Only the
        # static int pair can be compared here (validate() runs before
        # defaults; a *_brightness_number binding carries no value at config
        # time); the view model caps the effective standby level at runtime,
        # so a number-fed pair can never invert either.
        active = value.get(CONF_ACTIVE_BRIGHTNESS)
        standby = value.get(CONF_STANDBY_BRIGHTNESS, 51)
        if isinstance(active, int) and isinstance(standby, int) and standby > active:
            raise cv.Invalid(
                "standby_brightness must not be higher than active_brightness"
            )
        # The ambient knobs only mean something with an ambient light (the
        # setters are compiled out without a light component, so emitting
        # them against none would be a C++ error rather than a config one).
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
        # Geometry: the dial always starts at the 480 px design base
        # (dial_geometry.h); the runtime corrective (DialView::apply_box_)
        # re-seeds to the widget's resolved box at first layout. Off-design
        # panels pay one startup re-bake, and the config keeps no
        # ESPHome-internals read of the display config (internals-report
        # option C: the static seed was a pure optimization).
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
        # Standby dimming: the backlight light (optional) plus the view
        # model's standby settings. A level is either a static int (plain
        # setter) or carried by one of the device's own number entities
        # (a *_brightness_number binding, wired below).
        if (backlight := config.get(CONF_BACKLIGHT)) is not None:
            lv_add(var.set_backlight(await cg.get_variable(backlight)))
        if (ambient := config.get(CONF_AMBIENT_LIGHT)) is not None:
            lv_add(var.set_ambient_light(await cg.get_variable(ambient)))
            lv_add(var.set_ambient_effect(config[CONF_AMBIENT_EFFECT]))
            lv_add(var.set_ambient_heat_color(config[CONF_AMBIENT_HEAT_COLOR]))
            lv_add(var.set_ambient_cool_color(config[CONF_AMBIENT_COOL_COLOR]))
        lv_add(var.set_standby_timeout(config[CONF_STANDBY_TIMEOUT]))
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
            # Enable LVGL's snapshot module in the generated lv_conf.h (off by
            # default), mark the dev-only C++ module for compilation, and arm
            # the one-shot capture. No lodepng: the PNG is encoded on the host
            # after it reads the raw buffer over JTAG (tools/screenshot.py).
            # Soft-gated: the capture is dev-only tooling, so a release whose
            # snapshot binding is unavailable warns and disables
            # screenshot_after instead of failing the user's config.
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
