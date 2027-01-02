# Changelog

Notable changes to firefly-touch. Format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [Unreleased]

## [2.17] — 2027-01-02

### Added (#155: phone app stage 3)

- **The Firefly app for Android** (`android/`, version 1.0). Pair once from `main_cabinet` (ADD, then
  PAIR in the app, then the code), then lights (tap, hold to dim, ALL ON / ALL OFF), tanks with the
  dump valves' positions, climate (three zones, pending change in amber) and power (bank, packs,
  shore, solar). A phone layout with tabs, and a two-pane layout for an unfolded Fold or a tablet.
  "--" for anything not heard, NO CONNECTION after a loss, reconnects by itself and lets go of the
  hub 60 s after it goes to the background. A demo coach, marked with an amber strip, for trying it
  without the hub. Dump valves cannot be opened or closed from the phone.
- Reviewed by both specialist agents before the first install; every agreed fix is in.

### Added (#154: phone app stage 2)

- **Pair phones and laptops with the services hub** (hub v2.17, `main_cabinet` v2.13). The update
  card becomes SERVICES HUB: ADD opens a 2-minute pairing window; the 6-digit code appears once the
  phone starts pairing, and is typed on the phone. HOLD: FORGET ALL removes every paired device. Up to 6. A paired phone proves itself
  with the app's own secret on every connection, then gets the coach's lights, tanks and readings
  and can switch lights, set the thermostat and change the Bluetooth power.
- **`tools/phone_test.py`**: a laptop stand-in for the app, for testing the hub before the app
  exists.
- **SYNC** (`0x26`): the app says it is listening; the hub streams nothing before it, so a link the
  phone's system kept open from an earlier run never loses the first messages. The hub paces its
  status (100 messages a second at most) so the phone's own writes always find a buffer.

### Added (#151, #152: phone app stages 0 and 1)

- **Services hub on the RV-C bus** at source address `0x86` (hub v2.12): it reads lights, tanks and
  the gateway's DGNs, sends nothing until it has heard the G6, and counts any other node using its
  address. Proven on the coach by turning the entry light on and off from the hub.
- **Bluetooth LE on the hub** (NimBLE, hub v2.11): a range test showed -43 to -64 dBm across the
  coach and outside at +20 dBm. It now runs at +9 dBm; the level can be changed while running
  and is kept (hub v2.13; USB `ble power <dBm>` until the app exists).

### Changed (#148)

- **One local secrets file for every project.** The network key, passwords and Bluetooth
  addresses now live only in the gitignored `secrets.local.defaults` (template:
  `secrets.example.defaults`). Every build applies it, so build folders and `sdkconfig` files are
  disposable, and a local build without it stops instead of carrying the public test key. Device
  images are unchanged.

### Added (in development, #140)

- **`main_cabinet` turns the update network on and off (v2.11, hub v2.10).** Hold the UPDATES OFF
  chip beside the version on the home screen for 2 s, then hold HOLD TO TURN ON for 1 s; while it
  is on, a blue chip shows the minutes left on every screen and one tap turns it off. The panel
  asks with a signed frame and repeats until the hub's report agrees.
- **`main_cabinet` takes remote updates (v2.09).** Radio on for updates only, LVGL and radio memory
  moved to PSRAM, rollback on. v2.09 arrived over the air, and a deliberately bad v2.10 rolled back.

- **Services hub** (`hub/`, v2.03): a new node for remote firmware updates, on the gateway's board.
  Its WPA2 update network `fireflyupdate` is off by default: on for 30 min after the hub powers up,
  or with `net on` over its USB cable (or from `main_cabinet`, above), and goes off by itself.
  Uploads need a manifest signed with the network key; the hub passes the image to the device over
  the signed coach radio, or installs it on itself. Updated itself over the air on the bench.
- **The gateway (v2.08) and `bedroom_remote` (v2.07) take updates from the hub**
  (`components/fw_receiver`). Both move to a two-slot flash layout with bootloader rollback, so
  their next flash must be by USB; after that, no cable.
- `components/fw_update` (pure C, host-tested), `tools/remote_flash.py` to send an image, and
  `tools/find_key.py` to recover a lost network key from a device.
- Docs: how to back up the key and passwords in a password manager, and how to recover them
  (`docs/FLASHING.md` → *Back up your secrets*).

### Added

- **The cargo-bay lights turn themselves off after 4 hours** (gateway v2.07 on its branch, shipped in v2.08, #109). The gateway counts from the G6's
  own status, so lights switched on at the wall or from the Firefly app are covered too. The limit and the instance
  (43, still to be confirmed on the bus, #125) are gateway settings; 0 minutes turns it off.

### Removed (cleanup, #124)

New builds for the four devices below, merged before a hardware check and flashed later (owner's decision
2026-12-23). Only `main_cabinet` looks different: its light screens are turned (#136). The valve node
keeps its 2026-12-20 build: only code it never used was removed.

| Device | Version |
|---|---|
| `mid_coach` | v2.08 |
| `bedroom_remote` | v2.06 |
| `main_cabinet` | v2.06 |
| Gateway | v2.06 |

- **The old unsigned radio frames** and their settings (PMK, LMK, partner addresses). Every radio message is
  signed now (#86, #95).
- **The retired `hvac_panel` and basement proxy** (`proxy/`), the unused 7-inch board (`board_lcd7`), and the
  screen code only they used: the side menu, button grid, second button screen and the old battery, shore,
  solar and thermostat widgets. Tag `v2.00` still has all of it.

### Changed

- **`main_cabinet` light screens turned half round** (#136). The panel is above the door on the passenger side, so
  the front is now on the left and the passenger side at the top, the way the coach lies in front of you. Only
  positions moved; every light switches the same fixtures as before.

### Fixed in the docs

- The valve wiring drawing had the digital-input terminals in reverse order. `COM` is at the USB end.

## Confirmed on the coach, 2026-12-20 (PR 138)

All five devices ran this on the coach and were confirmed there by 2026-12-20.

| Device | Version |
|---|---|
| `mid_coach` | v2.07 |
| `bedroom_remote` | v2.05 |
| `main_cabinet` | v2.05 |
| Gateway | v2.05 |
| Valve node | unversioned, flashed 2026-12-20 |

### Added

- **Dump valves through the gateway** (#124), from `mid_coach` and `main_cabinet`. Lost radio messages are sent
  again for up to 1.5 seconds, and the valve acts once.
- **`bedroom_remote` shows an open dump valve** in its header.
- **The gateway restarts the valve node when it starts up itself** (#137), because the main switch does not reach the
  node's supply. Never while a valve is in use.

### Security

- **Valve commands exist only as signed messages**, and the gateway no longer sends or accepts the old unsigned
  ones (#124, #129).

### Fixed

- **Living-room ceiling came on dim** (`mid_coach`, `main_cabinet`). CEILING drives 26 and 27 again, and SINK only 34.
  v2.00 had moved 27 to SINK, so the ceiling ran on half its circuits and dimmed when the sink was turned off.
- **The valve node could refuse every command after 49.7 days of uptime** (#131). Its timing no longer wraps.
- **CLOSE works right after OPEN.** The 3-second wait between drives no longer holds it back.
- **The valve cut-off timer** starts before the motor does and keeps trying until the relays confirm they are off.
- **The valve node reports at start-up** instead of waiting for its first 15-second report.
- **One stalled battery no longer blocks the others' Bluetooth** (#135). The shore power monitor has the same limit.
- **Panels recover from a bus fault on their own** even when nobody touches them, and keep trying every minute (#134).

### Changed

- **`mid_coach` runs without Wi-Fi.** It had it only for the valve link.
- **All lights means inside lights only** (#132), on every panel, for on, off and the *N on* count. MASTER on
  `main_cabinet` no longer repeats the factory rocker, so on is now full brightness, not the remembered level.
- **Missing data is shown as missing** (#133): NO CONNECTION, VALVE CTRL OFFLINE, "--" on lights and tanks, and
  NOT CLOSED for a close that did not finish. An open-valve alert stays until the valve is seen closed.
- **The gateway stays silent until it has heard the G6** (#134).

## [2.00] — 2026-12-19

One gateway, two kinds of panel, and new screens everywhere.

⚠️ **The new screens (#121, #122) have not run on the real panels.** They were built and checked in the
simulator while the coach was out of reach. The hardware checklist is issue #126. The gateway, the signed
radio link and the moves off the old proxy were confirmed on the coach on 2026-12-18.

⚠️ **The panel zips are for a bench look only.** They are built with the public test key, so a released
`bedroom_remote` can't talk to a gateway that has a real key. The gateway and valve node aren't included.
Build from source with your own key for a coach.

| Device | Version |
|---|---|
| `mid_coach` | v2.04 |
| `bedroom_remote` | v2.03 |
| `main_cabinet` | v2.03 |
| Gateway | v2.02 (only the number changed) |
| `hvac_panel` (retired) | v2.00 |

**Known open items:** a dump valve that once did not open from the panel (#123), valves through the gateway
(#124), unsigned commands still accepted on the older radio link (#129, see `SECURITY.md`), and cargo lights
auto-off (#109).

### Changed — mid_coach and bedroom_remote redesigned (#122)

- **A tab bar along the bottom** replaces the menu buttons and BACK. Each tab shows a live value: lights on,
  tanks, climate, battery.
- **The lights tab is also the master.** It counts every light in the coach, not only the ones with a button
  here. On the lights screen it turns all lights off, or all on when none is lit, one load every 100 ms. From
  another tab the first tap only goes back to the lights.
- **One POWER screen** with battery, shore and solar. Packs show as tiles, which replaces the pack-detail popup.
- **`mid_coach`**: eight light groups, the same as on `main_cabinet`. Ceiling (26) and counter accent (27) are no
  longer one button.
- **`bedroom_remote`** (on-screen name now BEDROOM): ten light buttons that stay dark with an amber outline when
  lit, and a new climate screen.

### Changed — main_cabinet climate, power, solar and valves (#121)

- New CLIMATE, POWER and SOLAR screens in the style of the home dashboard.
- Dump-valve buttons that send `0FFCE` on CAN. **Nothing acts on them until #124.**

### Changed — on every panel

- **One button per dump valve** that offers the opposite of what the sensor reads. Opening still takes two taps.
- **The header names the tank and its percentage** ("Grey 85%, empty soon"), and an open valve takes its place.
- **AUTO is gone** from the thermostat mode choices. A zone set to auto elsewhere still reads correctly.
- Shore lines warn at 80 % and 90 % of the breaker and below 108 V.

### Fixed — the first hold on a light at full brightness did nothing

The first press-and-hold ramped up. It now dims a light that is already at 100 %.

### Added — browser simulator

All three panels, running the real screen code as WebAssembly, share one pretend coach at
<https://gauthig.github.io/firefly-touch/>. `python sim/web/build.py` builds the same page locally, for trying
your own panel layout.

### Added — security policy

`SECURITY.md`: how each connection is protected, known weaknesses, and a review of the published ESP-IDF and
LVGL advisories.

### Changed — documentation

All guides rewritten for version 2, with new screen images. Open work is now in GitHub issues #109 and #123–#129.

### Changed — main_cabinet redesign: home dashboard + floor-plan lights (#119)

- **`main_cabinet` v1.02** opens on a colourful **home dashboard** (tanks, battery ring with bank / shore /
  solar, the three climate zones, and one colour tile per section plus MASTER). Every other screen has a
  status-bar **HOME** button. The side-nav rail is gone (`PANEL_HAS_HOME_DASHBOARD`, `main/ui/ui_dashboard.c`).
- **Inside lights as a floor plan** of the 44W, each light drawn where it is: 17 lights, multi-fixture loads
  (Center Spots, Bedroom Ceiling) show every fixture. **Outside lights** get their own screen around a coach
  outline. Plan screens are panel data (`PANEL_PLAN_*`, `panel_def.h`) drawn by `main/ui/ui_plan.c`; every
  fixture is an ordinary `ui_dimmer_button`, so tap / hold-to-ramp / status-driven display are unchanged.
  ALL LIGHTS covers every plan light.
- **Coloured tanks** (fresh blue, grey slate, black brown; orange at 80 %, red at 89 %) with **inert**
  dump-valve controls under GREY and BLACK until epic #98 step E.
- Load mapping per the owner: Ceiling = 26 only, Sink/Counter = 34 + 27 (counter accent), Side Ceiling split
  into theater (30) and sofa (31). Lavatory Accent (14) is not on the plan.
- **LVGL heap:** the new screens peak at ~205 KiB (simulator, builtin allocator), past the 128 KiB internal
  pool, and an exhausted pool hangs the renderer. `board_lcd7b.c` now adds a **192 KiB PSRAM pool**
  (`BOARD_LVGL_PSRAM_POOL_KB`, sized by `CONFIG_LV_MEM_POOL_EXPAND_SIZE_KILOBYTES` in the new
  `panels/sdkconfig.main_cabinet.defaults`). Peak stays flat across repeated navigation.

Coach-verified 2026-12-18.

### Changed — main_cabinet goes CAN-only (#117, epic #98 step D)

- **`main_cabinet` v1.01** reads battery, shore, solar and now the **thermostat zones** from the gateway's custom
  DGNs on CAN. `main/dgn_convert.c` rebuilds the zone status from `0FFC0`/`0FFC1` (host-tested), and a zone the
  gateway has not read recently shows as missing.
- Its thermostat changes go out as **`0FFCA`** frames on CAN (`twai_enqueue_raw()`, `main/bridge_tx.c`); the
  gateway has accepted them since #111.
- **No Wi-Fi or ESP-NOW** on this panel any more (`PANEL_WANTS_TELEMETRY` off). The image is ~0.73 MB, down from
  ~1.3 MB, and free internal RAM rose from ~125 KB to ~158 KB.
- **ALL COOL / ALL AQUA / ALL OFF** on CLIMATE (#106).

Coach-verified 2026-12-18: power, solar, climate (including the ALL row), tanks and lights.

### Changed — mid_coach reads the gateway's DGNs; bedroom_remote goes signed (#115, epic #98 step B/C)

- **`mid_coach` v1.03:** battery, shore power and solar come from the gateway's custom DGNs on CAN
  (`main/dgn_rx.c`, behind `PANEL_DGN_RX`) instead of ESP-NOW broadcasts. The CAN receive task only queues the
  frames; a separate task converts them (`main/dgn_convert.c`, pure C, host-tested and in CI) and calls the same
  UI entry points, so the screens are unchanged. It stays the valve node's ESP-NOW peer until step E.
- **`bedroom_remote` v1.02:** signed ESP-NOW frames only (`panels/sdkconfig.bedroom_remote.defaults`; the key is
  set only in the local sdkconfig). The gateway bridges its lights and thermostat; the old mid_coach relay is idle.
- **Thermostat commands survive a burst.** Signed frames are broadcasts, which get no radio-level retry, and the
  gateway misses frames while its radio is busy with the thermostat's BLE session, so the 2nd and 3rd of three
  quick changes were lost. The widget now re-sends a pending change every 5 s until a status confirms it (25 s
  limit), and gateway v1.2 broadcasts the zones as soon as each read lands
  (`easytouch_client_set_status_cb()`).
- **ALL COOL / ALL AQUA / ALL OFF** row on `bedroom_remote`'s thermostat screen (`PANEL_THERMOSTAT_ALL_ZONES`,
  #106). Mode only; every zone keeps its setpoints. `main_cabinet` gets it in step D.

Coach-verified 2026-12-18: mid_coach's readouts and valves, bedroom_remote's lights and readouts, three quick thermostat changes, and ALL OFF / ALL COOL / ALL OFF. The gateway kept 6/6 BLE links with
no bad tags, replays or out-of-sync rejections.

### Fixed — a battery pack could read offline while connected (#113)

The JBD client ended a reassembled response at the first `0x77` byte, its end marker. But `0x77` is also an
ordinary data byte; for example, a temperature probe at 20.4 °C reads raw `0x0B77`. Whenever a pack's reading
contained one, every frame was cut short and thrown away without a log message, so the pack showed offline until
its values drifted. Seen on the gateway 2026-12-18: pack 1 silent for more than 3 minutes across two boots.

- Frames are now completed by their length byte (`len + 7`).
- The reassembly moved into the pure-C protocol code (`jbd_bms_reasm_push()`) and is host-tested: a `0x77` inside
  the payload, frames split across notifications, back-to-back frames after junk bytes, a bad end byte, and an
  oversized length.
- A frame that fails to parse is now logged.
- This affects every node that runs the client: the gateway and the proxy.

Hardware-verified 2026-12-18 on the gateway: 6/6 links, all three packs reading, panels showing "3 of 3".

### Added — the gateway publishes on CAN and signs its ESP-NOW frames (#111, epic #98 step 3a)

The gateway now transmits on the RV-C bus at source address `0x85` (index 5). That address is recorded in
`panels/REGISTRY.md` under a new *Headless CAN nodes* table, and `tools/check_panels.py` checks it.

- **Custom DGNs:** publishes `0FFC0`–`0FFCF` from its six BLE links at the rates in `docs/RVC-CUSTOM-DGNS.md`.
  That covers thermostat status and extras, per-pack readings and detail, the bank (via `jbd_bms_combine()`),
  shore lines and pedestal, solar, and a heartbeat whose bits show which links are up. An unreachable device is
  published as offline; missing values are sent as not-available.
- **Thermostat commands:** accepted from CAN (`0FFCA`) and from ESP-NOW `HVAC_CMD`, and passed to the local
  EasyTouch client.
- **Lights bridge:** ESP-NOW dimmer commands go onto the bus as `DC_DIMMER_COMMAND_2`. Status changes, plus a
  resync every 30 s, go back out. Idle until `bedroom_remote` moves over (step B/C); mid_coach stays its bridge
  for now.
- **Tanks:** tank levels are read from CAN and broadcast.

**Signed ESP-NOW frames (`components/espnow_auth`).** Every frame carries an HMAC-SHA256 tag (64 bits) made with
one network key that all nodes share. The tag covers the sender's MAC and a counter that never goes backwards;
the counter is reserved in NVS in blocks.
- Receivers accept any frame that verifies, from any sender, so a new panel can join without the others being
  told about it.
- Commands are accepted only from senders seen recently, which blocks replays.
- While the fleet changes over, the old unsigned frames still go out alongside the signed ones. Nodes opt in with
  `FIREFLY_ESPNOW_SIGNED`; the panels, proxy and valve node are unchanged for now.
- The SHA-256 and HMAC are self-contained and checked against the FIPS 180-4 and RFC 4231 vectors (119 host-test
  checks).
- ⚠️ The committed key default `TEST-ONLY-…` is public. Every user sets their own key locally (`docs/FLASHING.md`),
  and a new CI step fails on any other key value in a tracked file.

Coach-verified 2026-12-18:
- CAN: 0 bus or TX errors; the G6, the factory switches and the tank monitor kept their normal rates.
- 6/6 BLE links healthy; lights fine from every control; no G6 issues.

### Added — the gateway broadcasts over ESP-NOW alongside its six BLE links (#108, epic #98 step 2c)

The gateway now broadcasts what its six links read over ESP-NOW. Frames use the formats the panels already decode:
the proxy's per-pack battery, shore-power and solar frames, and hvac_panel's per-zone thermostat frames. Channel and
cadences are the same as before, so the panels show the gateway's data without being reflashed. ESP-NOW starts
before Bluedroid, as on the proxy. Thermostat **commands** from panels still go to hvac_panel until the step-5
cutover.

- Optional synthetic load (`FIREFLY_GW_ESPNOW_STRESS_HZ`, off by default) re-sends copies of the latest real
  frames at a fixed rate, starting `FIREFLY_GW_ESPNOW_STRESS_AFTER_S` after boot. It stands in for the light-status
  traffic the gateway carries after the cutover.
- The 30 s report gains an ESP-NOW line: frames sent per kind, failures, and the current rate.
- WiFi/LWIP buffers go to PSRAM (`SPIRAM_TRY_ALLOCATE_WIFI_LWIP`).

Coach run 2026-12-17, with the proxy and hvac_panel off, 1 h. The first 30 minutes ran at the normal ~0.4 frames/s;
the second 30 added 20 frames/s of synthetic load:
- 6/6 healthy in 119 of 120 reports. The one exception was the first report, while pack 3's first connect retried.
- The five held links never dropped, with RSSI −63 to −80, the same as in step 2b.
- 106 thermostat poll cycles; 112 opens with 1 failed at boot and 0 timeouts; no "cannot start new connection".
- ESP-NOW: 1,558 real frames and 36,027 synthetic frames, 0 send failures.
- CAN: 37,776 frames, 0 errors.
- Internal heap is flat at ~131 KB free (minimum ~98 KB). WiFi costs ~120 KB of internal RAM next to step 2b.
- `bedroom_remote` showed batteries, shore and thermostat from the gateway alone.

Single-box gate passed: the two-board fallback is not needed.

### Added — the stool-room gateway holds all six BLE links (#105, epic #98 step 2b)

`gateway/` now runs the four real BLE clients on one Waveshare ESP32-S3 RS485-CAN board: three JBD packs, the
Power Watchdog, the Renogy solar controller and the EasyTouch thermostat. Each client can be switched on or off
in Kconfig. A link report every 30 s shows online state, RSSI, connects, drops and heap. CAN stays listen-only;
the gateway publishes nothing yet.

- **`ble_host` connect arbiter.** The controller runs one LE connection attempt at a time, and the clients
  each opened their own links. `ble_host_open()` now issues an open or queues it, and frees the controller on
  that peer's `OPEN_EVT`, with a 35 s safety timer as a backstop. It also owns the BLE 4.2/5.0 open-API choice
  that was copied into four clients. `ble_host_open_cancel()` withdraws a queued open. Scan matchers now
  receive the advertiser's address, and the observer cap goes from 4 to 8.
- **Watchdog MAC pin** (`CONFIG_FIREFLY_WD_MAC`, local sdkconfig only). A neighbouring rig's Watchdog matches
  the name test and is heard from the stool room more often than ours. With the pin empty, the proxy's
  any-name behaviour is unchanged.
- **Fixed:** the Watchdog client logged every packet forever, two lines a second, instead of only the first
  five. Its counter was checked after the increment with `<=`. The proxy had this bug too.
- EasyTouch's connect timeout goes from 15 s to 40 s, because a queued open can wait behind another device's
  failing connect (~30 s).
- CI gains a `gateway` build job.

Coach run 2026-11-26, with the proxy and hvac_panel off, 1 h:
- 6/6 devices healthy in 121 of 122 reports; the exception was the first report, before solar's first poll.
- The five held links never dropped.
- 111 thermostat poll cycles; 116 opens with 0 failed and 0 timeouts; no "cannot start new connection".
- Heap flat at ~252 KB free.
- CAN receive confirmed on GPIO15/16: 30,483 frames, 0 errors.

### Changed — the bus probe covers all 16 custom DGNs (#99)

Probe stage 2 now transmits the whole `0FFC0`–`0FFCF` block at the rates the spec plans (~5 frames/s,
never two in one 100 ms tick); the command DGNs carry instance `0xFF` so nothing could act on them.
Coach run 2026-11-25: 3,671 frames over 12 minutes, 0 rate changes on the bus, owner saw nothing odd —
the whole block is now transmit-tested. Diagnostic build only; production firmware unchanged.

### Added — codec for the coach's custom DGN block (#100, epic #98)

New pure-C component `components/firefly_dgn`: encode/decode for all 16 DGNs in `0FFC0`–`0FFCF`,
including the three filled in for architecture v2 (`0FFCD` valve status, `0FFCE` valve command,
`0FFCF` gateway heartbeat). Golden byte-vector host tests in CI. [docs/RVC-CUSTOM-DGNS.md](docs/RVC-CUSTOM-DGNS.md)
is now v2: one stool-room gateway produces everything, CAN-only and broadcast-only panels. No firmware
uses the codec yet, so no device changes.

### Added — RV-C bus survey and custom-DGN probe, diagnostic build (#96)

An opt-in `mid_coach` build (`CONFIG_FIREFLY_BUS_SURVEY`, `CONFIG_FIREFLY_BUS_PROBE`, both **off by
default**, so production firmware is unchanged) that records what is actually on the coach's RV-C bus
over time and can transmit synthetic frames in a candidate custom DGN block to test whether the G6 tolerates
them. New pure-C component `bus_survey` (host-tested), `tools/survey_capture.ps1`, and
[docs/BUS-SURVEY.md](docs/BUS-SURVEY.md). Commands work over the USB port (the build polls the
USB-Serial/JTAG RX FIFO) as well as the UART.

First coach session: about 9 frames/s and 0.5 % bus load, no address claiming, and **the G6 ignored the unknown
DGNs** (7,282 probe frames, no rate changes, no diagnostics, no errors). The custom layouts built on that are
designed in [docs/RVC-CUSTOM-DGNS.md](docs/RVC-CUSTOM-DGNS.md) (design only, not yet built).

### Fixed — bathroom lights drifted apart from the bed remote (#93)

`bedroom_remote` v1.01. The BATHROOM button drove only RV-C instance 13, but the
bath wall switch (source `0x9C`) sends a separate TOGGLE to **13 and 14**, each
from its own state. After the remote turned the bathroom off, light 14 stayed on
and every wall-switch press then swapped the pair instead of toggling both. The
button now drives `{13, 14}`, so it sends an explicit ON/OFF to both and
re-syncs a pair that is already out of step. Found with a sniffer capture on
`mid_coach`; instances 13 and 14 are now marked verified in
`docs/instance_map.yaml`. Hardware-verified 2026-10-17: a second capture showed
the remote's ON and OFF reaching both instances 17 ms apart, and the wall switch
and remote staying in step. The wall switch itself is untouched, so a pair left
out of step by it can still swap until the remote brings both to the same state.

## [1.02] — 2026-10-17

Second tagged release, and the first with real dump-valve control.

⚠️ **Only `mid_coach` changed: it is on v1.02.** `bedroom_remote`,
`hvac_panel` and `main_cabinet` are unchanged and **still report v1.00** —
their zips in this release hold the same firmware as v1.00. The zips are named
after the tag, not after each panel's own version, so `bedroom_remote-v1.02.zip`
is v1.00 firmware. Read the version on the panel's status bar or in its boot log,
and `docs/FLASHING.md` → *Current flash status*.

### Added — panel-commanded dump valves with sensor-driven position (#64)

`mid_coach` v1.01–v1.02. The GREY and BLACK controls on the tank screen now drive
the real DrainMaster dump valves through the valve node (`valves/`) over
encrypted ESP-NOW, and show the valve's **sensed** state. Hardware-verified
2026-10-16: a valve moved with the wall rocker shows on the panel, and the
panel opens and closes the real valve.

- **Close is a single tap; open is tap-to-arm then tap again within 5 s.**
  Three states — closed, open (red, meaning *not closed*), unknown — driven
  only by the sensors, never by the tap.
- **v1.02: the tap is a strict toggle on the sensed state** — it never repeats
  what the valve already reads. Reads closed → arm, then OPEN on the second
  tap; reads open → CLOSE; unknown or stale → CLOSE (the safe direction, so a
  latched failed-CLOSE can be retried without opening first). The arm is
  dropped the moment the valve is seen anywhere but closed, so the confirming
  tap can't fire an OPEN on a valve that already opened, or turn into a
  surprise CLOSE. The valve node does **not** filter commands — keeping a
  CLOSE away from an already-closed valve is the panel's job, and an OPEN must
  never be suppressed because the reed leaves its closed position early in the
  stroke and a repeat OPEN is how a part-open valve finishes opening.
- **The reported position follows the reed sensor**, so a valve moved with the
  wall rocker shows on the panel too. CLOSE is closed-loop on the sensor; OPEN
  stays a timed 1 s drive under the 2 s watchdog. A CLOSE that never reaches
  the sensor latches *unknown* rather than being relabelled open.
- New `FIREFLY_VALVE_SENSE_TEST` build on the valve node: logs DI1/DI2 plus an
  eight-pin scan and drops every drive command, so no relay can fire.

### Fixed — found while bringing the sense circuits up

- **DI1 floated LOW with nothing connected** and looked like a dead input for
  hours. The driver had the DI pull-ups off and that channel has no working
  external one; the internal pull-ups are now on.
- **The board's DI is active-low** (`raw=0` = fully closed). The docs had
  assumed the opposite; now measured on the real valves
  (`FIREFLY_VALVE_DI_ACTIVE_LOW`, default on).
- **The breadboard diagram drew the black transistor wrongly** (flat face right
  with E still on top, which is impossible — turning a TO-92 swaps C and E).
  Built that way the part is reversed: with the sensor signal removed it reads
  base ≈ 0.6 V / collector ≈ 7 V and holds the input on. Diagram and doc fixed.

Panels: `mid_coach` v1.02 flashed and boot-verified over 15 s on 2026-10-16, and the v1.02 toggle confirmed on both valves; the other three are unaffected. The valve node was reflashed the same day
with the sensor-driven build.

### Docs — OTA decision restated (2026-10-16)

No code change; no OTA code exists. The OTA work (2026-08-16) was a **test**, and
the owner has decided not to pursue OTA. CLAUDE.md, README, FLASHING.md and
SYSTEM.md now say so, keeping the WPA3+PMF finding as a side note. The leftover
empty `components/ota_update` directories were deleted locally.

## [1.00] — 2026-09-07

First tagged release. Published as a GitHub Release with a flashable
per-panel bundle attached for each of the four panels
(`<panel>-v1.00.zip` = app image + bootloader + partition table +
`flash_args`).

**All four panels ship on v1.00**, each flashed and boot-verified over 15 s:
`mid_coach`, `bedroom_remote`, `main_cabinet`, `hvac_panel`.

### Added — firmware version numbering

`main/firefly_version.h`. Scheme is `MAJOR.MINOR`, rendered `v1.00`:

- **MAJOR** is global — bump it for anything that should reach *every*
  device (wire format, shared component, protocol fix). A major bump makes
  every row of the flash-status table stale at once.
- **MINOR** is per panel (`PANEL_VERSION_MINOR` in `panels/<name>.h`) — bump
  it for a fix touching only that panel. Panels are *expected* to sit on
  different minors.

Shown in each panel's status bar between the panel name and the right-hand
readout (`MID COACH  v1.00  Grey-Black OK`), and on the first line of the
boot log so a serial capture identifies the build.

### Added — the device-connect checklist

[docs/FLASHING.md](docs/FLASHING.md) → *Every time a device is connected*.
Whenever a board is plugged in to flash, test or monitor: capture the MAC,
flash, **listen to the log for 15 seconds**, capture free flash and free
RAM, capture the feature inventory, and update the version table. A flash
nobody watched boot is not a flash that worked — this is how both the 7B CAN
fault and a bad-peer-MAC boot loop were caught.

`docs/FLASHING.md`'s *Current flash status* table gained **Last validated**
and **Recommended** columns, so the table alone answers "what needs
reflashing?" without connecting anything. `board_4_3b.c` now logs
`heap free after display init` to match `board_lcd7b.c`.

### Changed — credentials moved out of git

Device MACs, ESP-NOW PMK/LMK, BLE peer addresses and the EasyTouch account
password now live **only** in the gitignored `DEVICES.local.md` and each
`build_<panel>/sdkconfig`. Committed docs name devices by role. A fresh
clone needs `DEVICES.local.md` recreating — the template is in
[docs/FLASHING.md](docs/FLASHING.md) → *Local machine setup*.

### Fixed — the release tag filter never matched

`on.push.tags` was `['v*.*.*']`, which requires three-part semver. This
project versions as `MAJOR.MINOR`, so the `v1.00` tag matched nothing, no
workflow ran, and no release was published. Now `['v*']`.

⚠️ The workflow that runs for a tag is the one **at that tag's commit**, so
fixing the filter also meant moving the tag onto the fixed commit.

### Removed — `ent_center` panel (2026-09-07)

`panels/ent_center.h` (index 1, "ENT CENTER"), its screenshot, and every
reference to it in the docs and build tooling were removed. The panel was
scaffolded early but never programmed for the coach or flashed to hardware,
so nothing that ships depends on it. RV-C index **1** (`0x81`) is now unused
and free to reclaim if the entertainment-center panel is built later. The
factory `SW4-E7 Ent. Center` switch panel still exists on the coach and its
row stays in `docs/instance_map.yaml` as a hardware reference.

### Added — dump-valve control specified (2026-08-30, docs only)

Design and full wiring spec for panel-commanded DrainMaster dump valves on a
**sixth node**: a Waveshare `ESP32-S3-ETH-8DI-8RO` relay board in the basement
bay. At the time of this entry: no firmware, board ordered, coach wiring
measured. New doc:
[docs/DRAINMASTER-VALVES.md](docs/DRAINMASTER-VALVES.md).

> **Superseded since:** the `valves/` project and `components/valve_control`
> (relay interlock, 2 s watchdog, DI sense) were scaffolded and merged, and
> CI builds the node. Panel→node ESP-NOW control remains on a branch under
> issue #64, held until the reed sense circuit is wired.

Nothing in `proxy/`, `main/`, `components/` or `panels/` changed; this release
is documentation only.

Facts worth carrying, all measured rather than assumed:

- **WHITE positive opens** — the opposite of what the DrainMaster harness
  labels imply.
- **Motor wires float at rest**, which is the property that lets our relays
  parallel the factory wall rocker.
- **The MAG reed senses fully closed, not open**, so closing can be
  closed-loop and opening must be a timed run under a hard 2 s ceiling.
- **Four relays per valve** (H-bridge, NC contacts unwired) rather than the
  two DPDT relays first designed — forced by the board's Form-C contacts, and
  it trades construction-guaranteed short-proofing for a firmware interlock.
- ⚠️ The `-8DO` sibling board is **transistor sinks, not relays**, and cannot
  drive the valve.

### Changed — the light master now sends the real rocker frames (2026-08-28)

Issue #59, **coach-verified**. `main_cabinet`'s MASTER replays exactly what the
factory rocker sends instead of synthesising the action: six
`DC_DIMMER_COMMAND_2` frames, groups `0x84`–`0x89` (`PANEL_MASTER_GROUPS` in
`main/panel_config.h`), instance `0xFF` — `MEMORY_OFF` for off, SET_LEVEL with
`RVC_LEVEL_RESTORE` (251) for on. `PANEL_MASTER_ON[]` and the state-manager
sweep are gone.

Group addressing is plumbed as its own path: `bridge_enqueue_dimmer_group_cmd()`
/ `twai_enqueue_dimmer_group_cmd()`, with `group` added to `dimmer_cmd_msg_t`.
⚠️ That struct is **main-local** — `espnow_link` mirrors it with its own, whose
size is pinned by a `_Static_assert` — so the ESP-NOW wire format is untouched.

⚠️ **Caught on the coach, not by any test: the brightness clamp ate the
sentinel.** `rvc_encode_dc_dimmer_command_2()` clamps levels to
`RVC_LEVEL_MAX` (200), and `RVC_LEVEL_RESTORE` is 251 — so the first version
emitted `SET_LEVEL 200`, i.e. "set every light in these groups to 100 %". It
lit loads that had been off and was indistinguishable from the scene behaviour
it was meant to replace. The clamp now exempts the sentinels.

The simulator could not have caught this: its fake bus works on semantic
values and never calls the encoder. `host_test/test_rvc.c` now asserts both
master frames byte-for-byte against the captured ones, plus that a genuine
out-of-range brightness still clamps.

Also: `PANEL_HAS_LIGHT_MASTER` replaces the old habit of testing for
`PANEL_MASTER_ON_COUNT` to detect a master button, with the
`PANEL_HAS_CAN` consistency check moved into `main/panel_config.h`.

### Verified — the factory LIGHT MASTER rocker, and `0x0E8FF` (2026-08-28)

Sniffed on `mid_coach` with a temporary `CONFIG_FIREFLY_SNIFFER_MODE=y` build
(since reverted). Docs only — no firmware change yet.

**It is not an unknown DGN.** The rocker (source `0x9F`) sends six ordinary
`DC_DIMMER_COMMAND_2` (`0x1FEDB`) frames, one per group `0x84`–`0x89`, each
addressed to instance `0xFF`:

- **off** — level `0x00`, command `0x06` = `RVC_DIMMER_CMD_MEMORY_OFF`
- **on** — command `0x00` SET_LEVEL with level `0xFB` (251), the RV-C
  "restore remembered level" value

**Memory-restore semantics are proven.** The OFF burst drove 24 instances
(13–36) to zero; the ON burst restored exactly four — 25, 26, 27, 34 — which
are precisely the four observed lit earlier in the same capture.

**`0x0E8FF` is resolved**: it is J1939 PGN 59392, the standard Acknowledgment
PGN (byte 0 = ACK, bytes 5-7 = the acknowledged DGN little-endian), not the
"unidentified proprietary DGN" the docs had carried. The G6 sends one per
command frame.

⚠️ **`main_cabinet`'s synthesised MASTER is therefore not equivalent to the
rocker** — its ON applies a fixed 100 % scene rather than restoring remembered
levels, and its OFF can only reach instances it has seen report. Replacing it
is tracked separately.

### Added — MID COACH gains battery, solar, shore power and valve controls (2026-08-28)

Issues #57 and #55. **Coach-verified 2026-08-28.**

- **Screen 1 is now a 2×5 grid**, which is what shrank the buttons —
  `build_button_grid()` derives its row count from the button count, so going
  from 8 entries to 10 re-sized it with no layout code change. The seven light
  buttons and TANK LEVELS kept their cells; BATTERY and SHORE POWER are the
  new bottom row.
- **Two new screens**: the combined battery bank with the solar strip stacked
  beneath it (same as `bedroom_remote`), and Line 1 / Line 2 shore power.
- **Tank screen gains the three dump-valve controls** from `main_cabinet` —
  GREY/BLACK CLOSED↔OPEN and GRAVITY↔MACERATOR. As there, they are
  `PANEL_BTN_LOCAL_TOGGLE`: they flip their caption and **send nothing**,
  because the valves' actuation is not built yet.
- ⚠️ **Nav buttons now carry explicit targets.** TANK LEVELS used
  `instance_count = 0`, meaning "toggle between screen 0 and 1" — which only
  works when those are the only two screens.

**`main.c`: the bridge never registered the telemetry callback.** The role
chain is `#if PANEL_IS_BRIDGE … #elif !PANEL_HAS_CAN … #elif
PANEL_WANTS_TELEMETRY`, so the bridge branch never reached
`espnow_link_set_telem_rx_cb()`. Being the bridge grants no access to the
proxy's BLE data — it arrives as an ordinary broadcast — so both new screens
would have sat at `--` forever. The broadcast peer is registered for every
role, so the frames were already arriving with nowhere to go.

**`build_screen2_row()` gained an action row**, gated on there being any
action buttons. Six items across a 480 px portrait row would squash the
gauges to nothing. ⚠️ The gate matters: every secondary screen on the three
installed panels has `action_n == 0` and takes the identical path it always
did, which was verified by capture rather than by reading.

### Fixed — battery bank readout never updated off screen 2 (2026-08-28)

`battery_status_timer_cb()` swept `s_buttons_2[]` / `PANEL_BUTTON_COUNT_2`
only, silently assuming the bank readout lives on screen 2 — true while
`bedroom_remote` was the only panel with one. With the bank on `mid_coach`'s
screen 3 it built correctly and then never updated: `--` forever, nothing
logged. The shore and solar timers already swept `s_screens[]`; this one had
never been converted.

Caught because the simulator's battery screen stayed blank while shore
populated — same cache-then-repaint path, so it could not have been a timing
artifact.

Also: `PANEL_BTN_LOCAL_TOGGLE` labels now wrap instead of spilling past the
button edge. They carry the longest captions on any panel ("BLACK CLOSED")
and are the only ones whose text changes at runtime, so a caption that fits
in one phrasing can overflow in the other. Scoped to that one type —
`main_cabinet`'s 800 px grid still renders them on one line, unchanged.

### Added — Renogy MPPT solar monitoring (2026-08-28)

Issues #51–#53. The solar charge controller joins the batteries and the
Power Watchdog on the basement proxy's BLE links, broadcast to any panel
that wants it. **Confirmed on the coach 2026-08-28**: the proxy holds all
five BLE links at once and `main_cabinet` shows live PV watts/volts/amps,
battery volts and SOC, charge state and temperatures.

- **`components/renogy_solar`** (#52) — the controller has no radio of its
  own: the BT-1/BT-2 module is a transparent BLE-to-RS485 bridge, so this
  speaks plain **Modbus RTU**, not a vendor frame format. Protocol codec is
  pure C and host-tested (`host_test/`) like `rvc_protocol` and
  `jbd_bms_protocol`; the Bluedroid client is separate and never enters the
  simulator.
- ⚠️ **Discovery matches the module's EXACT advertised name**, not the
  `BT-TH-` prefix. In a campground a neighbouring rig's Renogy module
  advertises the same prefix, and connecting to it produces a perfectly
  healthy-looking link reporting somebody else's solar. Trailing whitespace
  is ignored — this coach's module pads its name to a fixed width.
- ⚠️ **A wrong Modbus device id produces silence, not an error.** The client
  therefore probes the known candidates (255 stand-alone, 16/17
  daisy-chained, 96/97 Communication-Hub) and logs whichever answers.
- **`components/ble_host` arbitrates the single GAP scan** (#51) — Bluedroid
  allows exactly one GAP callback per node, and both the Watchdog and the
  solar client discover by name. Clients register a matcher rather than
  scanning directly.
- **Solar telemetry over ESP-NOW** (#53). It fits the existing 16-byte
  envelope **exactly**, so the wire format did not change and older
  producers keep working. Broadcast even when unreachable, flagged offline,
  so a panel can tell "the controller dropped" from "the proxy is gone" —
  the battery contract, not the shore-power one.
- UI: `PANEL_BTN_SOLAR` readout on `main_cabinet` (its own SOLAR rail
  section, screen 4) and stacked under the battery bank on
  `bedroom_remote`. Temperatures are converted to °F **on the producer**, so
  one producer and several consumers cannot disagree about units.

### Fixed — LVGL heap exhausted on `main_cabinet` (2026-08-28)

`CONFIG_LV_MEM_SIZE_KILOBYTES` 64 → **128** in `sdkconfig.defaults`.

LVGL's pool is fixed at startup and cannot grow (`LV_MEM_POOL_EXPAND_SIZE`
is 0). `main_cabinet`'s four screens needed 78 KB just to build the UI and
peaked at 88 KB rendering, against a 64 KB cap. It still booted — much of
the cost is incurred lazily as each screen is first drawn — then wedged
after about seven nav-rail taps, with LVGL's renderer spinning on the failed
allocation instead of failing cleanly.

⚠️ **It presented as three unrelated faults.** `esp_lvgl_port` holds its lock
across all of `lv_timer_handler()`, so a stuck renderer also blocked the
ESP-NOW receive task and aged the battery and shore readouts out to blank,
while the task watchdog reported only that `taskLVGL` was pegging CPU 1.

⚠️ **The simulator could not catch this**: `sim/lv_conf.h` uses
`LV_STDLIB_CLIB`, an effectively unbounded allocator. Reproducing it needed
the sim temporarily switched to `LV_STDLIB_BUILTIN` with a matching
`LV_MEM_SIZE`. `bedroom_remote` measured 66,088 B peak — over the old cap
too — so it got the same change before being reflashed.

Measured budgets per device are recorded in
[docs/SYSTEM.md](docs/SYSTEM.md) → *Memory budget*.

### Added — MAIN CABINET panel on a Waveshare 7", side-nav UI (2026-08-23)

Issues #44–#48. A fourth panel (`main_cabinet`, index 3, source `0x83`),
and the first on a board other than the 4.3B.

- **New board: Waveshare ESP32-S3-Touch-LCD-7** (non-B), run **landscape**
  rather than rotated to portrait — which is what makes room for the rail.
  Verified on the real board: 16 MB flash / 8 MB PSRAM, same as the 4.3B, so
  `partitions.csv` and `sdkconfig.defaults` were unchanged despite the
  Waveshare wiki listing 8 MB for the product line.
- ⚠️ **CAN moves to GPIO20/19**, where the 4.3B has RS485, and those pins are
  shared with native USB behind CH422G EXIO5 (low = USB, high = CAN). The
  firmware raises it, so the board is flashed over UART. A board mismatch
  fails silently, so `BOARD` is **derived from `PANEL`** in the root
  `CMakeLists.txt` and validated by `tools/check_panels.py` against a new
  Board column in `panels/REGISTRY.md`. There is no `-DBOARD=` to forget.
- `components/board_4_3b` became **`components/board`** holding both boards
  behind one `board.h`; the CH422G driver split out into
  `components/ch422g`, shared by both.
- ⚠️ **Only the SOURCE selection is conditional in the board component;
  `REQUIRES` is constant.** IDF resolves the dependency graph in an early
  expansion pass that runs before the project's variables exist. A first
  attempt used two components that each registered empty unless selected;
  every `REQUIRES` silently evaluated to nothing and the build failed with
  "board.h: No such file" while the CMake looked correct.
- **Side-nav rail** (`PANEL_HAS_NAV_RAIL`), plus `PANEL_DEFAULT_SCREEN` and
  `PANEL_GRID_COLS`. Rail entries are ordinary `PANEL_BTN_SCREEN_SWITCH`
  defs and are matched to sections by target screen, so rail order is
  independent of screen index. `build_screen2_row()` was left untouched for
  the three installed panels rather than generalised.
- **`PANEL_BTN_LOCAL_TOGGLE`** — caption-flipping buttons that send
  nothing, for the grey/black dump valves and the gravity/macerator
  selector. Deliberately inert: the actuation isn't built, and they are
  coloured like any other on-state rather than with the warn colour, since
  an alarm colour would announce an open dump valve that doesn't exist.
- **`PANEL_BTN_LIGHT_MASTER`** — off sweeps every instance the state
  manager reports as on (reaching lights this panel has no button for); on
  applies the header's `PANEL_MASTER_ON[]` scene, because RV-C has no all-on
  command and **the G6's own LIGHT MASTER DGN has never been captured**.
  Direction is read fresh at tap time and the visual is primed at build
  time — without both, a tap in the first second after boot saw stale
  state and turned everything on while lights were already on.
- `panel_btn_def_t` gained `label_alt`; every panel header's button table
  moved to **designated initializers**, which ends the
  `-Wmissing-field-initializers` churn for any future field.
- **Three latent bugs fixed**, all of which only bite a CAN panel showing
  broadcast telemetry: the shore-power timer was created only
  `#if !PANEL_HAS_CAN`; the grey/black and battery scans looked only at
  `PANEL_BUTTONS_2`; and `idle_timer_cb` returned to screen 0 instead of
  the panel's default screen.
- `PANEL_WANTS_TELEMETRY` lets a CAN panel run ESP-NOW in the receive-only
  TELEMETRY role. `main_cabinet` needs it: the battery packs and the Power
  Watchdog are on the proxy's BLE links, which no CAN wiring reaches.
- Simulator sizes its window from the panel's **logical** resolution
  (landscape for a rail panel), and `--shot` gained
  `section:<LABEL>[,<LABEL>...]` for tapping a sequence — the only way to
  reach a control inside a section, since a hidden widget can't be
  hit-tested.

**Confirmed on the coach 2026-08-23.** RV-C CAN works on GPIO20/19, which
also confirms the EXIO5 USB/CAN mux polarity; the battery bank and shore
power arrive as ESP-NOW broadcasts from the proxy; Light Master on and off
behave as designed against real loads; and the display geometry and colours
are correct, confirming the RGB timings. Builds are clean for all four
panels and the proxy and the host tests pass.

Still open, by choice: whether the G6 has a real all-lights command on the
bus. The factory LIGHT MASTER rocker has never been sniffed, so the panel's
master stays synthesised until it is.

### Changed — battery BLE moved to the basement proxy (2026-08-23)

Issues #40–#42. The three JBD/Xiaoxiang packs are in the same basement bay
as the BLE proxy, so holding their links from a bedroom wall panel put a
steel bay door in the RF path and made one panel's radio carry three BLE
connections alongside ESP-NOW — for data any panel would eventually want.

- `bedroom_remote` no longer runs a BLE client at all. `PANEL_HAS_BLE_BATTERY`
  and its wiring were removed rather than left as an unselected option.
- The proxy now holds **four** BLE links (3 packs + the Power Watchdog) and
  broadcasts per-pack readings every 30 s.
- **Per-pack frames on the wire, not a pre-combined bank.** `jbd_bms_combine()`
  stays the single host-tested aggregator, and the panel's per-pack detail
  popup keeps real numbers. A configured-but-unreachable pack is broadcast
  flagged offline, so "this pack dropped" stays distinguishable from "the
  proxy is gone".
- New `components/ble_host`: shared Bluedroid bring-up plus GAP/GATTC
  callback fan-out. Bluedroid holds exactly one GAP and one GATTC callback
  per node and a second registration *replaces* the first without erroring,
  so two clients on one node would silently fight; GATTC app IDs are also one
  flat namespace, and both clients had been using 0.
- `jbd_bms_client.c`'s `try_connect()` now selects on
  `CONFIG_BT_BLE_50_FEATURES_SUPPORTED` — the classic ESP32 is BLE 4.2 and
  needs `esp_ble_gattc_open()`, not the S3's `esp_ble_gattc_enh_open()`.
- The battery telemetry struct is sized to fit the existing 16-byte union
  member, pinned by a `_Static_assert`, so `sizeof(espnow_telem_frame_t)`
  is unchanged and `mid_coach`'s tank broadcasts keep parsing on an updated
  panel without reflashing it.
- New `ui_on_battery_status()` entry point makes the UI source-agnostic; the
  simulator feeds the same path, so `sim/stubs/jbd_bms_client.h` is gone and
  `jbd_bms_combine()` runs for real in the sim.

Bench-verified at the coach 2026-08-23: all three packs and the Watchdog
connect from the proxy, and `bedroom_remote` shows the combined bank from
broadcasts alone.

### Fixed — battery current sign convention confirmed (2026-08-23)

Positive = charging, negative = discharging, observed in both directions on
real packs. This had stood as an assumption since the protocol work: the
committed regression frame carries a zero current field and so could never
settle it. The long-standing `TODO(bench)` is closed.

### Removed — OTA update feature (2026-08-16)

- **All OTA (over-the-air) update code has been removed.** Bench testing
  against the target network showed it is 5G-only with WPA3 + PMF
  (Protected Management Frames) required. The ESP32-S3's Wi-Fi radio is
  WPA2-only and cannot associate — authentication fails
  (reason=202/AUTH_FAIL) even with strong RSSI and correct credentials.
  This is a hardware/protocol incompatibility, not a code bug, and will
  not be worked around (e.g. by weakening PMF).
- Removed `components/ota_update/` in full (manifest parser + host test),
  the OTA rollback-confirmation code in `main/main.c`, and
  `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` from `sdkconfig.defaults`.
- Reverted `partitions.csv` from the dual-OTA layout (`otadata`/`ota_0`/
  `ota_1`) back to a single `factory` app partition, since the dual-slot
  layout only existed to support a future OTA path that will now never
  exist.
- **Decision: firmware updates are USB-only, permanently**, for both the
  Wi-Fi incompatibility above and security reasons (no network attack
  surface for firmware updates). See `CLAUDE.md` and
  `docs/FLASHING.md#firmware-updates-after-installation`.

### Changed

- **Panel nomenclature standardized (2026-08-16).** The living room panel
  was renamed from `living_room` to **`mid_coach`** (on-screen name stays
  "MID COACH") and the remote panel from `living_room_remote` to
  **`bedroom_remote`** (on-screen name now "BED REMOTE"). This covers the
  panel headers (`panels/mid_coach.h`, `panels/bedroom_remote.h`), build
  directories (`build_mid_coach`, `build_bedroom_remote`), all build
  configs, docs, registry, and memory files. No hardware assignments,
  button layouts, instances, indices, or source addresses changed.
- **New naming convention documented:** a panel whose ID ends in `_remote`
  is an **ESP-NOW device** (no RV-C CAN wiring) that reports to the Mid
  Coach bridge; a panel without `_remote` is **hardwired to the RV-C CAN
  bus**; `mid_coach` is the ESP-NOW router/bridge between the RV-C bus and
  all remotes. See `panels/REGISTRY.md`, `docs/FLASHING.md`, and
  `CLAUDE.md`.
- **Idle auto-dim timeout extended from 60 s to 5 min (300 000 ms)** —
  the 1-minute timeout proved too aggressive for normal use.
- **Diagnostic logging added to `idle_timer_cb`** — logs `inactive_ms` every
  second to confirm the inactivity counter is climbing correctly and to catch
  any phantom touch activity that would keep resetting it. Will be removed
  once the idle-dim path is verified on the 4.3B.

### Added — 4.3B bring-up (2026-08-08)

- **First successful flash to the Waveshare ESP32-S3-Touch-LCD-4.3B
  (Version B).** This is the actual in-wall
  deployment target (7–36 V DC input, TJA1051 CAN transceiver). Build
  `living_room` panel confirmed to flash and boot via `idf.py flash`.

### Fixed — G6 load-latchup / wrong RV-C command codes (2026-08-08, coach test)

First live-coach test showed loads responding ~1 s late, working exactly
once, then ignoring **all** panels (factory ones included) until the G6 was
power-cycled. Root causes, all in our TX frames — cross-checked against
rvc-proxy `dc_dimmer.pl`, CoachProxy `command_dc_dimmer.js`, and the
rvc2hass `rvc-spec.yml` (all proven against real coaches):

- **Command enum was misnumbered.** 17/18 were used as ramp up/down; the
  spec says 17 = ramp *brightness*, 18 = ramp *toggle*, 19/20 = ramp
  up/down (also lock/unlock are 33/34 and flash 49/50, not 21/22/33/34).
  Hold-to-dim therefore spammed "ramp brightness to 0xFF" ~10×/s — the
  suspected open ramp session that wedged the G6's dimmer engine for that
  load. Enum renumbered to the spec values.
- **Interlock byte (byte 5) sent as 0xFF.** Spec: bits 0-1 = interlock,
  `00` = none. All proven implementations send 0x00; we now do too.
- **ON/OFF sent level 0xFF ("no change").** Proven frames carry an explicit
  desired level (0xC8 = 100 %); taps now do the same.

**Confirmed fixed on the coach (2026-08-09)**, after a G6 power cycle:
tap on/off is responsive and repeatable, no further latchup observed.

### Changed — living room panel, second bring-up round (2026-08-08)

- **Portrait orientation**: display now runs rotated 90° CW via LVGL
  `sw_rotate` (touch coordinates transform automatically); verified on
  hardware. `full_refresh` must NOT be combined with `sw_rotate` on this
  esp_lvgl_port version — see the gotcha below.
- **Tap-to-toggle reliability**: dimmer buttons now send an explicit ON/OFF
  (not TOGGLE) and arm an ~800 ms confirm timer waiting for the
  `DC_DIMMER_STATUS_3` echo, resending once if it doesn't arrive. Visual
  state remains driven only by real status frames — an optimistic
  immediate-flip approach was tried and reverted for violating that
  invariant. RV-C has no command-ack DGN, so this status-echo-with-retry is
  the closest equivalent.
- **"ODS Sofa Sconce" button renamed to "Sofa Sconce"** in `panels/living_room.h`.
- Hold-to-dim (continuous ramp while held, matching standard RV-C behavior)
  was left as designed; `LV_OBJ_FLAG_PRESS_LOCK` restored to its LVGL
  default so small finger drift doesn't cancel the long-press.

### Fixed — hardware bring-up

- **White-blink display bug:** `avoid_tearing` (two PSRAM framebuffers) was
  enabled without `direct_mode`, so LVGL rendered partial-mode dirty regions
  into alternating framebuffers — visible as the UI alternating with a full
  white frame at the 500 ms CAN-health timer cadence and garbling on touch.
  One flag in `board_4_3b.c`; verified stable on hardware.
- Bring-up gotchas recorded in CLAUDE.md: the RESET-button/download-mode
  trap, 5 V supply sizing (undersized USB power mimics firmware bugs), the
  plain-4.3 vs 4.3B power/battery connector difference, and SpotPear pin
  evidence (plain 4.3: CAN = GPIO 19/20, RS-485 = 15/16) against the
  unverified TWAI 15/16 assignment.

### Added — project foundation

- ESP-IDF v5.5.5 project targeting ESP32-S3 (Waveshare ESP32-S3-Touch-LCD-4.3B),
  LVGL 9.5 via `esp_lvgl_port`, pinned by a committed `dependencies.lock`.
- FreeRTOS task architecture with explicit core pinning: `twai_rx` (prio 12),
  `twai_tx` (prio 11) and `state_manager` (prio 9) on core 0; the LVGL task on
  core 1. Touch handlers never call TWAI directly — they post to a TX queue.
- **Status-driven UI invariant:** button state changes only in response to
  `DC_DIMMER_STATUS_3` frames from the bus, never from locally sent commands.
  This is what keeps panels in sync with factory switches and the Firefly app.

### Added — RV-C protocol

- `rvc_protocol` component: 29-bit ID pack/unpack (priority 6, DGN bits 8–24,
  source address bits 0–7), `DC_DIMMER_COMMAND_2` (0x1FEDB) encode with the
  standard command enum, `DC_DIMMER_STATUS_3` (0x1FEDA) decode. Pure C with no
  ESP dependencies so it stays host-testable.
- Host unit tests covering ID round-trips, known-good frames, level clamping
  and short-frame handling. Pass under `-Wall -Wextra -Werror`.
- Sniffer mode (`CONFIG_FIREFLY_SNIFFER_MODE`) logging every received frame —
  raw ID, DGN, source address, and data bytes — for bench verification.

### Added — panels

- Two panel configurations selected at build time via `-DPANEL=`:
  `living_room` (replaces Entegra SW2-E8) and `ent_center` (replaces SW4-E1).
- Shared dimmer-button widget: tap to toggle, press-and-hold to ramp,
  brightness bar driven by the reported operating level. Multi-instance
  buttons send explicit on/off to every member so grouped loads can't drift.
- Dark night theme, CAN-health indicator, and idle auto-dim (initially 60 s,
  extended to 5 min — see Changed above) whose waking touch is absorbed
  rather than passed to the button underneath.
- `panels/REGISTRY.md` as the canonical `PANEL_INDEX` → source-address
  allocation record, `panels/TEMPLATE.h` for new panels, and
  `tools/check_panels.py` enforcing unique indices and registry sync.

### Added — OTA readiness

- Custom dual-OTA partition table (`partitions.csv`): two 4 MB app slots plus
  ~8 MB `storage`, on 16 MB flash. Reserved **before** panels are installed —
  changing the layout later would force USB reflashing of every wall-mounted
  panel.
- Bootloader rollback enabled. `app_main()` calls
  `esp_ota_mark_app_valid_cancel_rollback()` only after display, touch, UI and
  the RV-C tasks are up, so a bad OTA reverts itself on the next reset.
- Wi-Fi transport is **not implemented** — the layout exists so adding it later
  needs no repartitioning.

### Added — tooling

- PC simulator (`sim/`) compiling the real UI sources against the same LVGL the
  firmware uses, with a fake bus that echoes status frames. Mouse acts as
  touch; supports headless screenshots.
- GitHub Actions CI: validates the panel registry, runs host protocol tests,
  and builds every panel with a matrix derived from the registry, so new panels
  get coverage automatically. Uploads flashable artifacts.
- `README.md`, `docs/FLASHING.md` (per-device upload, OTA, adding a panel), and
  `CLAUDE.md` (architecture, DGN tables, pinout, gotchas).
- Licensed under the MIT License (Copyright (c) 2026 Garrett).

### Unverified — read before connecting to a live bus

- **TWAI TX/RX GPIO 15/16 has not been checked against the 4.3B schematic.**
  Wrong pins can disturb the coach's RV-C bus.
- The entire RV-C instance map came from factory switch legends, not from the
  bus. Confirm with a sniffer build.
- `SECURITY P+H` (instances 44/45) may be a different load type or a scene
  rather than plain dimmer instances.
- `PANEL LIGHTS` ("PL1") DGN is unknown; the button currently logs its press
  and cycles the local LCD backlight only.
- Source addresses `0x80`+ are assumed free — sniff for collisions first.
- RGB panel timings are from Waveshare's 4.3 demo; diff against the current
  4.3B release at bring-up.

### Known hardware limitation

- The 4.3B backlight is gated by CH422G EXIO2, which is on/off only — there is
  no PWM path. Intermediate dimming is emulated with a translucent LVGL
  overlay until a PWM-capable route is found.
