# Changelog

Dates are the day the firmware was flashed on the production feeder
(`feeder`, 192.168.0.12). Each entry says what broke, not just what changed.

## 2026-12-08

### Fixed

- **Physical button counted five portions.** The `feedstart` handler armed
  `pending_portions` from `outfood_num` (`siid 4 / piid 4`). That property does
  not carry the dose: the MCU republishes its own setting there, 5 on this unit.
  One press was booked as 5. The handler now arms 1, which is what a press
  actually dispenses. The Home Assistant path was never affected, it already
  counts `dispense_amount`.

- **24 h total never dropped.** `journal_evict_timer` had no `delay`. The script
  picked an eviction instant into a local `static` and then republished the
  unchanged total right away, so the drop was only applied by the next
  distribution. The delay now lives in the `evict_delay` global and the script
  rearms itself after publishing.

- **Hourly slices lost the day.** A slice stored only the hour. At boot, a slice
  at 09:59 from yesterday fell in the past of today and was dated today, so the
  daily total counted portions from the day before. Each slice now carries a
  `yesterday` bit.

- **Schedule statuses wiped at every boot.** A migration block reset all statuses
  to pending whenever `plan_schema_v < 2`. The flag came back as 0 on each start,
  so the migration ran every time: served slots were shown as failed as soon as
  their hour had passed. The migration was a one-off format conversion and is
  removed. The global stays in place, deleting it would shift the preference
  offsets of everything declared after it.

- **Expired entries stayed in the published journal.** `journal_readable` listed
  every entry regardless of age, so the list did not sum to the total printed in
  its header. Entries outside the 24 h window are now skipped.

- **Daily counters kept a stale value after `seed_journal`.** The service wrote
  the journal but did not trigger the rebuild, so the daily split stayed on its
  previous numbers. It now clears `today_rebuilt`, which forces the rebuild on
  the next pass.

### Changed

- **Journal persistence.** Reboot safety used to serialise timestamped events as
  text inside 180 bytes of NVS, which capped the journal at 24 entries. It now
  stores hourly slices: one byte of header, then two bytes per non-empty hour,
  and at most 64 slices. The journal in RAM keeps the second; only the restored
  copy is rounded to the end of the hour.

- **`api: services` replaced by `api: actions`.** ESPHome deprecated the old key
  in 2024.8. The action names are unchanged, so the card and the Home Assistant
  automations needed no edit.

- **OTA password removed.** The API key already encrypts the update, and the CLI
  uses it, so the password only served uploaders without encryption support. The
  build drops about 3 KB of flash.

## 2026-12-07

### Added

- `journal_24h` text sensor, a readable view of the last 24 h:
  `total=<sum>|<HHMM>:<portions>[M],...`. The `M` suffix marks a manual entry.
  Hours are local, and entries are ordered as stored.
