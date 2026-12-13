# Home Assistant and MQTT

The monitor subscribes directly to the cumulative water meter's MQTT state topic.
It does not call the Home Assistant API. An MQTT-backed meter needs no bridge
automation; another meter source must publish its cumulative value to MQTT.

## Meter input

In the portal, open **Connectivity → Home Assistant** and configure:

| Field | Value |
| --- | --- |
| MQTT broker host / Port | Hostname or IP, plain TCP; blank uses `homeassistant.local` / `1883` |
| Broker username / Broker password (optional) | Broker credentials, if required |
| Water meter MQTT state topic | The actual meter topic, for example `home/water_meter/reading` |
| JSON reading field (optional) | Field name; blank enables auto-detection |
| Water session data topic (optional) | Output topic, for example `shower_monitor_ground_floor/session` |
| Home Assistant device name (optional) | Name used in Home Assistant and for the network hostname |

MQTT topics have no defaults. A blank water meter state topic
disables meter input; a blank session data topic disables output and discovery.
Blank device names use **Shower Monitor**, with ** - Location** appended when a
location is saved under **Device → Location**. For example, **Ground floor** gives
**Shower Monitor - Ground floor**. A custom device name takes precedence.
Location changes refresh discovery while connected; device and sensor IDs stay
stable. The same resolved name supplies the station DHCP hostname, converted
to lowercase ASCII words separated by hyphens and limited to 32 characters.
The router sees hostname changes after Wi-Fi reconnects or the device restarts.
Blank broker passwords keep the saved
password unless **Clear saved password** is selected.

A Home Assistant entity ID such as `sensor.water_meter` is not necessarily
the MQTT topic. Use the sensor's `state_topic`. The broker host accepts
`.local` names through lwIP mDNS queries; if local multicast is unavailable,
use an IP address or local DNS hostname.

Input may be a numeric payload in litres or flat JSON such as:

```json
{"current_reading":207.501,"unit":"m3"}
```

Auto-detection tries `total`, `current_reading`, `state`, then `value`.
Set the field explicitly for another name. Unit metadata uses `unit` or
`unit_of_measurement`; litres and cubic metres (`m3`, `m^3`, `m³`) are
supported. Numeric or unitless values use the stored fallback unit, which
defaults to litres and is not editable in the portal. Prefer explicit JSON units.
Unsupported units and invalid values are rejected. The maximum payload is 1024 bytes.

Retain the meter's latest state if it should be delivered immediately on
subscription. Otherwise the monitor waits for the next publication.
The portal separates **MQTT broker status**, **MQTT topic status**, and
**Meter reading** with its age so a successful connection is not mistaken for
received data.

The portal shows the latest received reading. Session accounting and reminders
use the **Meter update interval** under **Water session → Timing and checks**
(15 seconds by default). The initial baseline and final session reading are
captured immediately; intermediate cumulative readings are coalesced. The session
screen updates on the configured meter and sound deadlines, even when readings
are unchanged or missing. MQTT messages and baseline capture do not trigger
additional screen updates.

## Session output and discovery

Use a separate session topic for each monitor. For example, **Ground floor**
can publish to `shower_monitor_ground_floor/session` and **Upstairs** to
`shower_monitor_upstairs/session`. Sharing a session topic makes both Home
Assistant devices display whichever monitor published most recently.
The portal suggests a topic from **Device → Location**. Select **Use suggested
topic**, then save Home Assistant settings to apply it. Location changes update
the suggestion; saved topics stay unchanged until edited.

Set **Water session data topic (optional)** under **Connectivity → Home Assistant**
to publish the latest completed session as retained, QoS 1 JSON. For example:

```json
{
  "litres": 42,
  "duration_seconds": 360,
  "temperature_c": 23.4,
  "humidity_percent": 71.2,
  "battery_percent": 85,
  "wifi_rssi_dbm": -58
}
```

Unavailable environmental, battery, or signal values are `null`. These readings
are collected at session completion, not streamed continuously. The latest
summary is stored in NVS and republished after MQTT reconnects.

The monitor publishes retained discovery configurations under
`homeassistant/sensor/shower_meter_<station_mac>/<sensor>/config`.
The MAC suffix is lowercase hexadecimal without separators.
Home Assistant creates six last-session sensors and groups them under one
device. The device information includes firmware version, station Wi-Fi MAC,
and a **Visit** link to its current portal address on home Wi-Fi.
The portal is reachable only while the device is awake. Clearing the session
topic removes discovery configurations on the next broker connection.

## Interpreting usage

The first reading received after sound detection establishes the session
baseline. Earlier use can be missed, and whole-house meters also count other
outlets. Fractional cumulative readings are preserved during subtraction;
completed totals are rounded to the nearest litre, with halves rounded up.

A decreasing meter counter rebases subsequent counting while preserving usage
already accumulated. Repeated readings are ignored. Missing readings do not
create consumption, but can trigger the configured meter-idle session timeout.
See [session behavior and defaults](setup.md#controls-and-session-behavior).

For Home Assistant configuration details, see its
[MQTT sensor](https://www.home-assistant.io/integrations/sensor.mqtt/) and
[MQTT device discovery](https://www.home-assistant.io/integrations/mqtt/#mqtt-discovery)
documentation.
