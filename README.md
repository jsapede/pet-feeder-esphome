# pet-feeder-esphome

ESPHome firmware for the Xiaomi Smart Pet Food Feeder (`mmgg.feeder.fi1`). The ESP
is the only authority: schedule, quota and anti-gulp live there, and the feeder's
own MCU is reduced to an actuator that dispenses and reports its state.

This repo reworks the configuration shipped with
[esphome-miot](https://github.com/dhewg/esphome-miot). It speaks the same MIoT
serial protocol, keeps the same entity names, and stays compatible with the
[dispenser-schedule-card](https://github.com/cristianchelu/dispenser-schedule-card)
Lovelace card without touching the card.

## Upstream projects

Three references, and what this repo takes from each.

- **[dhewg/esphome-miot](https://github.com/dhewg/esphome-miot)**: the ESPHome
  component that speaks the MIoT serial protocol, plus
  [`config/mmgg.feeder.fi1.yaml`](https://github.com/dhewg/esphome-miot/blob/main/config/mmgg.feeder.fi1.yaml)
  from which this firmware is derived. The component is pulled as-is through
  `external_components: source: github://dhewg/esphome-miot@main`, with no patch.
- **[cristianchelu/dispenser-schedule-card](https://github.com/cristianchelu/dispenser-schedule-card)**:
  the Lovelace card that shows and edits the schedule. The firmware keeps its
  contract on purpose (see [docs/contrat-ha.md](docs/contrat-ha.md)), so the card
  runs unmodified.
- **[MIoT spec for this model](https://home.miot-spec.com/spec/mmgg.feeder.fi1)**:
  the source of truth for the `siid`/`piid` pairings used here, recorded in
  [docs/protocole-miot.md](docs/protocole-miot.md).

## Differences from the upstream config

| Area | Upstream | This repo |
|---|---|---|
| Schedule | written to the MCU, read back as an opaque frame (`5/12`) | stored in ESP NVS, in the card's own format |
| Plan decoding | `strtok`/`atoi` over the MCU frame | removed: there is no frame to parse |
| Quota | daily counter reset at midnight | rolling 24 h journal of timestamped events |
| Clock | Home Assistant only | Home Assistant, SNTP as fallback |
| Dispense decision | split between HA and the MCU | one function, in the ESP (`feeder::decide`) |
| Anti-gulp | Home Assistant timer | in the ESP, one cooldown shared by every path |

The decisions and the reasoning behind them are in [PLAN.md](PLAN.md).

## Feed rules

Three sources can dispense food, and they do not have the same rights.

The schedule runs on its own. When a slot comes due the ESP sends the command
and reserves the cooldown at that moment, not when the feeder confirms.

An on-demand request, the camera path, goes through the same decision function
and is refused in two cases: a distribution happened less than `anti_gulp`
minutes ago (`cooldown`), or a scheduled slot is due within those same minutes
(`slot_soon`). The second rule exists because the cat was getting a camera dose
right before its scheduled one.

A manual press is a full bypass. It dispenses, and it changes nothing else: it
does not touch the cooldown, so it does not extend or re-arm whatever is running,
and it does not count against the automatic 24 h total, so the schedule and the
camera lose nothing. The native button and the Home Assistant service follow the
same path.

They differ on the amount. The device button always dispenses one portion, that
is what the MCU does on its own. The Home Assistant call sends the value of
`number.<dev>_dispense_amount`. Both are booked as manual, with the amount that
actually went out.

The schedule itself is exposed as `sensor.<dev>_raw_feed_plan`, one
`id,hour,minute,portions,status` per slot. The status is what the Lovelace card
reads, so the six cases are kept distinct:

| Code | Meaning |
| --- | --- |
| `255` | Pending, not due yet |
| `254` | Dispensing, command sent and waiting for the MCU |
| `0` | Dispensed |
| `1` | Failed, refused outright or never confirmed |
| `2` | Ignored until tomorrow, the slot was created or moved to a past hour |
| `3` | Abandoned by the anti-gulp, the retry window expired while a recent automatic distribution still blocked it |

Codes `2` and `3` exist so the card can tell "nothing was expected today" and
"the anti-gulp ate it" apart from a real failure.

Statuses are stored with the plan in NVS and survive a reboot. The plan string
carries them, so nothing else has to be persisted. An earlier build converted
the plan format at startup and did it again on every boot, which reset every
status to pending: a slot already served was then shown as failed once its hour
had passed. That conversion is gone. Codes `2` and `3` still fall back to
pending at local midnight.

That gives two families of counters, and they are meant to stay apart. Each one
tracks the day since midnight and a rolling 24 h window.

- Automatic: fed by the schedule and the camera. Its rolling 24 h total is the
  limiter, so this is the only counter that can refuse a request.
- Manual: fed by the native button and by the service call. Nothing limits it,
  and its entries never enter the automatic total, they only report.

The sum of the two is what the cat actually received.

## Counters and sensors

Everything is computed on the ESP. Home Assistant receives plain values and does
no arithmetic of its own.

Ten sensors, all named `Pet Feeder <label>`, all with the same unit, precision
and icon family so they read as one block in the device page:

- `Total journalier`, the daily total, all sources.
- `Auto, total journalier` and `Manuel, total journalier`, the daily split.
- `Total 24h`, `Auto, Total 24h` and `Manuel, Total 24h`, the rolling window.
- `Auto, % journalier`, `Manuel, % journalier`, `Auto, % 24h` and `Manuel, % 24h`,
  the shares. They return 0 when the denominator is 0.

`Total journalier` carries `state_class: total_increasing`. Home Assistant treats
the midnight reset as a counter rollover, the same way it handles a utility
meter, so the long-term statistics stay correct without any helper in front of
it.

How the numbers move:

- Every confirmed distribution adds its amount to the daily total and to the
  counter of its origin. Nothing is counted at send time, only on the
  `feedsuccess` confirmation from the MCU.
- Both 24 h windows are exact: every confirmed distribution is stored as one
  timestamped event, and the total is the sum of the events still inside the
  last 86400 seconds. An event drops out to the second when it reaches 24 h, so
  the total can go down without anything being fed. No recharge, no rounding.
- Reboot safety is coarser on purpose. The journal is written to NVS as hourly
  slices, not as events: one byte of header, then two bytes per non-empty hour,
  capped at 64 slices. The restored copy keeps the portions and the origin but
  rounds the time to the end of the hour. The live journal keeps the second;
  only what survives a reboot is rounded, which is the price of fitting in 180
  bytes of NVS regardless of how many distributions happened.
- The automatic total is the only one compared against `quota`. The manual
  events are kept apart and never consume it.
- At local midnight the daily counters go back to zero and every slot status is
  reset to pending, so a slot that failed yesterday is not condemned today. The
  journal is untouched, it slides on its own.

Three controls, all from Home Assistant:

- `Plafond 24h` switch. Turning it off removes only the quota refusal. The
  journal keeps recording, so the counters stay truthful, and the anti-gulp
  still applies. The schedule and the camera can then dispense without any
  ceiling.
- `RAZ total journalier` button. Sets the daily total, both daily splits and the
  failure count back to zero. The journal is not touched.
- `RAZ cumul 24h` button. Clears the journal, so the 24 h counters and shares go
  back to zero and the remaining quota returns to `quota`.

The older `Reset Daily Total` button is still there. It does the same as
`RAZ total journalier` with a configurable target value instead of zero.

## How the anti-gulp works

The anti-gulp is a minimum delay between two distributions. It lives in the ESP,
not in Home Assistant, so it keeps working while HA is down or restarting.

The delay is the entity `number.<dev>_anti_glouton`, in whole minutes, from 1 to
240, 30 by default. It is a box with step buttons rather than a slider, and it
survives a reboot.

It is measured on `last_feed_epoch`, which is written when the command is sent,
not when the feeder confirms. A command in flight therefore already counts. That
reservation is what stops the schedule and the camera from firing on top of each
other: the second one arrives with the delay already started.

The delay is checked in one place, `feeder::decide`, and every path goes through
it. What differs is what happens after a refusal.

- The camera, through `request_feed`, is simply refused. `last_verdict` says
  `cooldown` if the last distribution is too recent, or `slot_soon` if a
  scheduled slot is due within those same minutes. Nothing is dispensed and
  nothing is queued.
- The schedule is refused too if the delay has not elapsed or if the 24 h
  quota is full, but the slot is not lost: it stays due and the loop retries on
  every pass for up to one hour (`report_min`). It fires on the first pass where
  both checks pass, so a slot blocked by the quota leaves as soon as enough
  events have expired. Past the hour it is marked abandoned. Only a disabled
  distribution switch or an invalid amount marks it failed outright.

A manual press never reads the delay. It dispatches, and it leaves
`last_feed_epoch` untouched, so it neither shortens nor extends a cooldown already
running. Pressing it twice in a row gives two doses, which is the point of a
manual button.

To see where the delay stands, read `last_verdict` and `last_error`. The ESP does
not publish a countdown: the progress bar on the dashboard is a Home Assistant
timer started by an automation when `last_verdict` turns `ok`, and skipped when
`last_feed_source` is `Manuelle` since a manual press arms nothing. The bar is a
display of the decision, never the decision itself.

## Layout

```
firmware/
  feeder_core.h     pure logic (schedule, journal, verdict), no ESPHome dependency
  common.yaml       the firmware: entities, services, decision loop
  feeder-dev.yaml   build entry with no secrets, never flash it
  feeder.yaml       production entry (reads secrets.yaml)
tools/
  test_core.cpp     runnable check of the core
docs/
  protocole-miot.md what the miot component actually exposes, with real frames
  contrat-ha.md     entities and services HA and the card depend on
patches/
  README.md         how to patch an upstream repo properly, if that ever comes up
esphome/
  pet-feeder.yaml   single-file build for the ESPHome dashboard
  feeder_core.h     copy of the header the dashboard file includes
```

## Testing the logic without hardware

```bash
cd tools
g++ -std=c++17 -Wall -Wextra -I../firmware test_core.cpp -o /tmp/test_core && /tmp/test_core
```

It prints `TOUT OK`. The check covers schedule parsing, the edit guards, journal
sum and expiry, the hourly slice round-trip, the verdicts, and the catch-up
window.

## Build and flash

Copy `firmware/` to your ESPHome host, then:

```bash
# schema and C++ validation
esphome config  feeder-dev.yaml
esphome compile feeder-dev.yaml

# production: fill in secrets.yaml first
esphome compile feeder.yaml
esphome upload  feeder.yaml --device <feeder-ip>
```

Two things that cost time and are worth writing down:

- `esphome upload` does not recompile. It replays the last `firmware.bin`. After
  a YAML change, run `compile` then `upload`, or you flash the old firmware while
  believing you are testing the new one.
- The OTA port depends on the declared platform. The legacy `ota` platform
  listens on **8266**, `ota: platform: esphome` on **3232**. Probing the wrong
  port returns `Connection refused` while OTA is in fact working.
- Updates are encrypted with the API key, so there is no OTA password to set.
  `esphome upload` reads the key from `secrets.yaml` and negotiates the encrypted
  transport on its own. A password would only help an uploader that cannot
  encrypt, and it costs flash and RAM for nothing.

## Using it from the ESPHome dashboard

`esphome/pet-feeder.yaml` is the same firmware as `firmware/`, laid out for the
web dashboard instead of the command line. Everything is inlined: no
`!include`, no package, one device entry, and the five secrets referenced
directly from `secrets.yaml`. The entities, services, decision loop and pin
mapping are identical byte for byte, so what you validate in the dashboard is
what the CLI builds. Keep `firmware/` as the source of truth and treat this copy
as a generated view: change the firmware first, then regenerate this file.

Copy it and `esphome/feeder_core.h` into the folder the dashboard scans
(usually `config/`), and the device shows up in the list with a compile button.
ESPHome cannot inline a C++ `includes:` target, so the header has to sit next to
the YAML; that is the only reason this is two files and not one.

It is deliberately build-only. The device name is `pet-feeder`, not `feeder`,
and the static IP is `192.168.1.12`, which is outside the network this firmware
runs on. So a stray Install click finds nothing to flash instead of overwriting
the feeder in service and recreating every Home Assistant entity. Change both
values before flashing for real.

Checked with `esphome config` (`Configuration is valid!`) and `esphome compile`
(`Successfully compiled program`, RAM 48.3 %, flash 46.6 %, 490 976 bytes) on
ESPHome 2026.10.0.

## Dashboard card

[`lovelace/feeder-card.yaml`](lovelace/feeder-card.yaml) is the card this
install runs: the anti-gulp countdown, the two totals, and the four buttons.
The header lists the entities it expects and the one HACS resource it needs
(`timer-bar-card`).

The schedule is displayed with
[dispenser-schedule-card](https://github.com/cristianchelu/dispenser-schedule-card).
Use its `custom` device type rather than `xiaomi-smart-feeder`, because the
built-in type has a fixed status table and cannot name codes `2` and `3`. Both
the map and the display are plain YAML, so the card itself is never patched:

```yaml
device:
  type: custom
  entity: sensor.feeder_raw_feed_plan
  status_pattern: "(?<id>[0-9]),(?<hour>[0-9]{1,3}),(?<minute>[0-9]{1,3}),(?<amount>[0-9]{1,3}),(?<status>[0-9]{1,3}),?"
  status_map:
    - "0 -> dispensed"
    - "1 -> failed"
    - "2 -> paused"
    - "3 -> blocked"
    - "254 -> dispensing"
    - "255 -> pending"
  max_entries: 10
  max_amount: 30
  min_amount: 1
  step_amount: 1
display:
  paused:
    icon: mdi:calendar-arrow-right
    label: Tomorrow
  blocked:
    icon: mdi:weight-kilogram
    label: Anti-gulp
```

Status names are free text. You can keep the canonical ones above and override
their `label`, or put your own wording directly in `status_map` and reference it
from `display`.

## Home Assistant compatibility

`entity_id` values derive from the device name. Production keeps the name
`feeder`, so existing entities (`sensor.feeder_raw_feed_plan`,
`switch.pet_feeder_feeding_distribution` and the rest) are preserved and
automations keep working untouched. [docs/contrat-ha.md](docs/contrat-ha.md) has
the exact list and the gaps.

## License

MIT, see [LICENSE](LICENSE). The `esphome-miot` component and the
`dispenser-schedule-card` keep their own licenses; this repo does not
redistribute them.
