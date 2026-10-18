# Rotary encoder: direction inverted, or one step per two detents

Both gotchas verified on the reference CrowPanel 2.1" (EC28A C15H15P3 knob).
They are hardware/wiring issues that look exactly like software bugs.

## Gotcha 1: clockwise rotation *decreases* the value

### Symptom

Rotating the knob clockwise lowers the target temperature (counter
decreases), i.e. the control feels inverted.

### Root cause

The board's encoder is physically wired **A=GPIO42, B=GPIO4**. Reading the
pins as wired makes clockwise rotation *decrease* the `rotary_encoder`
counter. The quadrature direction depends on which of A/B is read first —
the `rotary_encoder` config, not the wiring.

### Fix

Read the pins **swapped** (`pin_a: GPIO4`, `pin_b: GPIO42`) so that
clockwise increases the count:

```yaml
sensor:
  - platform: rotary_encoder
    id: knob
    # A/B read swapped: on this board only that way does clockwise increase the count.
    pin_a: {number: 4,  mode: {input: true, pullup: true}}
    pin_b: {number: 42, mode: {input: true, pullup: true}}
```

## Gotcha 2: the target moves one step per *two* detents

### Symptom

The value only changes every other felt detent — symmetric in both
directions and independent of turn speed, which is why it looks like a
software bug (debounce, rounding, step-size, …).

### Root cause

The knob is an **EC28A C15H15P3**: **30 detents** per turn but only **15
electrical quadrature cycles** (two felt detents per cycle, per the
[vendor datasheet](https://github.com/Elecrow-RD/CrowPanel-2.1inch-HMI-ESP32-Rotary-Display-480-480-IPS-Round-Touch-Knob-Screen/tree/master/Datasheet)).
With the default `resolution: 1` (one count per cycle), the target moves
once per two detents.

### Fix

Count both edges of each cycle — `resolution: 2` gives exactly one count
per felt detent:

```yaml
    # The knob has 2 detents per electrical cycle; 2 pulses per cycle = 1 count per detent.
    resolution: 2
```

## Prevention

Keep both fixes in the config with explanatory comments (the example config
in AGENTS.md does), and check the wiring/resolution here before debugging
the widget's state machine when rotation "feels wrong".
