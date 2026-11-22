# Boot crash-loop (`LoadProhibited`, EXCVADDR `0x70`) when a level entity drives a light

## Symptom

With the widget's brightness levels bound to the device's own number
entities (`*_brightness_number`, `platform: template` numbers), the device
crash-loops at boot. The last component log line is the first light command
(the ambient cue line), followed by the panic — no `setup() finished
successfully!` ever appears:

```
I climate_display: ambient: heating - 0xFFB300 at 160/255 over the 'Spin' effect
Guru Meditation Error: Core  1 panic'ed (LoadProhibited). Exception was unhandled.
EXCVADDR: 0x00000070
```

The decoded backtrace is the giveaway:

```
light::LightState::get_output()            (light_state.cpp)
light::AddressableLightEffect::start_internal()
light::LightState::start_effect_(unsigned long)
light::LightCall::perform()
climate_display::ClimateDisplay::sync_ambient_()
climate_display::ClimateDisplay::apply_ambient_brightness_number_(float)
<the set_*_brightness_number lambda>
number::Number::publish_state(float)
template_::TemplateNumber::setup()
Application::setup()
```

## Root cause

`template.number`'s `setup()` publishes its initial/restored value from
inside `App.setup()`, and `publish_state` fires `add_on_state_callback`
synchronously. Components set up in priority order with equal default
priorities in registration order — the number's `setup()` ran **before the
ring light's**, so the callback's `turn_on().set_effect(...).perform()`
started an effect on a `LightState` that had not completed its own `setup()`:
`start_effect_` resolves the light's output through the effect
(`get_addressable_` → `get_output()`) and dereferences an uninitialized
member → LoadProhibited reading `NULL + 0x70`.

Before the number binding, the first light command always came from the
housekeeping LVGL timer (loops run only after `App.setup()` finished), so
the light was always fully set up and the bug stayed hidden.

## Fix

Gate every light command in the wiring layer on `App.is_setup_complete()`
(both `sync_standby_` and `sync_ambient_`). The level itself is stored
immediately (pure memory), so nothing is lost; the first housekeeping poll
after setup applies it. `App.is_setup_complete()` flips at the very end of
`Application::setup()` (core `application.cpp`), which is exactly the
boundary needed.

## Prevention

- A component callback that fires during a peer's `setup()` can run before
  the subsystem it touches is initialized — any path that commands another
  component from a *publish/state* callback must be deferred (or gated on
  `App.is_setup_complete()`) until the setup pass completes.
- Bound number entities publish from their own `setup()`
  (`restore_value`/`initial_value`), so expect a synchronous callback during
  `App.setup()` — bind order aside, seed with `number->has_state()` and
  defer the *apply*, never the *store*.
- A boot crash-loop whose last log line is a light command, with
  `EXCVADDR` a small offset (`0x70`-ish), points at a not-yet-set-up
  `LightState`, not at the light call itself.
