# "HA offline" pill while the device is connected to WiFi

## Symptom

The panel shows the red "HA offline" pill even though the serial log shows a
healthy boot: WiFi connects (`wifi: … Connected`, `wifi cleared Warning flag`)
and nothing crashes.

## Root cause

The pill reports the **native-API client connection**, not WiFi: the widget's
connection poll (`poll_connection_()`, `climate_display.cpp`) shows it while
`is_connected()` is false — no client socket on the API server. The log
confirms this directly:

- `api set Warning flag: waiting for client connection` appears at setup and is
  **never cleared** (`ApiServer` clears it only when a client connects), while
  the wifi warning *does* get cleared a few lines later;
- the component's own `climate_display: HA connection established` (INFO) never
  appears.

In the field case, the reason was the simplest one: **the device had never
been added to Home Assistant** (Settings → Devices & Services → ESPHome).
Only a config entry in the core ESPHome integration makes HA connect to the
device and keep reconnecting — having flashed it, and even the ESPHome
*dashboard* add-on managing it, hold no persistent API connection.

## Fix

Add the device in HA: it should appear under **Discovered** on the ESPHome
integration page (zeroconf); add it manually by IP if discovery is blocked
(e.g. the panel sits on an isolated IoT VLAN — then also verify reachability
from the HA host, and expect mDNS-relay/firewall work):

```sh
nc -vz <device-ip> 6053   # connection succeeded ⇒ device side is fine, HA side is missing the entry
```

Once HA connects, the log shows the api warning flag clearing plus
`climate_display: HA connection established`, and the state pushes populate
the dial.

While diagnosing, rule out the adjacent causes first:

- A `mock: true` config *forces* the pill hidden — seeing the pill means a real
  (non-mock) config, which is what this check needs.
- An API **password mismatch** leaves an entry in HA showing "authenticate
  failed" (usually also a line in the device log).
- Repeated boots in the log are not necessarily a crash loop: check the reset
  reason — `rst:0x15 (USB_UART_CHIP_RESET)` is just the serial console/flashing
  tool resetting the chip, and the `safe_mode: Last reset too quick; invoke in
  N restarts` countdown tracks those manual resets.
