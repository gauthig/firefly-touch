# firefly-touch

Touchscreen wall panels for a 2019 Entegra Aspire 44W with a Firefly Integrations G6A
multiplex system, on the coach's RV-C bus (CAN 2.0B, 250 kbps, 29-bit extended IDs).

**Architecture v2 (epic #98, firmware 2.x).** The RV-C bus is the shared state.
Three ESP-IDF projects are in use:

| Node | Project | Board | Links |
|---|---|---|---|
| `mid_coach`, `main_cabinet` | root, `-DPANEL=` | 4.3B / 7B | RV-C CAN; both turn their radio on for remote updates only (#140 step 5) |
| `bedroom_remote` | root, `-DPANEL=` | 4.3B | signed ESP-NOW to the gateway, no CAN |
| **gateway** (stool room) | `gateway/` | ESP32-S3-RS485-CAN | CAN (`0x85`), all six BLE devices, ESP-NOW |
| **valve node** (basement) | `valves/` | ESP32-S3-ETH-8DI-8RO | ESP-NOW only |
| **services hub** (#140, #142) | `hub/` | ESP32-S3-RS485-CAN | its own WPA2 update network, ESP-NOW, Bluetooth LE for the phone app (NimBLE); CAN `0x86` from v2.12 (#152) |

**Retired in v2 and removed from the tree** (#124): `hvac_panel`, which held the thermostat
link, and `proxy/`, the basement BLE proxy. Tag `v2.00` still has their code.

**Open work is in the GitHub issues**, each with its plan: #123 valve did not open once,
#125 light instances, #127 publishing, #128 lost frames, #129 library updates, #109 cargo
lights (gateway auto-off coded, instance 43 unconfirmed), #136 turn the `main_cabinet` floor plans round.

Panel boards are all ESP32-S3-WROOM-1 with 16 MB flash / 8 MB octal PSRAM, GT911 touch
on I2C, an IO expander, TJA1051 CAN transceiver and 7-36 V input:

- Waveshare **ESP32-S3-Touch-LCD-4.3B**: 4.3" 800x480, run rotated to portrait. (`board_4_3b`)
- Waveshare **ESP32-S3-Touch-LCD-7B**: 7" 1024x600, landscape. `main_cabinet`.
  (`board_lcd7b`, `BOARD_LCD7B`; issue #66)
- The 7B's IO expander is **not** a CH422G (see `components/ws_io_expander`).

⚠️ **The 4.3B and 7-inch boards put CAN on different pins** (4.3B: GPIO15/16;
7"/7B: GPIO20/19, where the 4.3B has RS485) and a mismatch fails *silently* —
the panel boots, lights up, and never sees the bus. `BOARD` is therefore
**derived from `PANEL`** by a mapping in the root `CMakeLists.txt`; there is
no `-DBOARD=` to forget. `tools/check_panels.py` cross-checks it against
`panels/REGISTRY.md`'s Board column.

Docs for humans, and **the set to keep in sync when things change** — this
file plus:

| Doc | Covers |
|---|---|
| [README.md](README.md) | overview, toolchain install |
| [docs/FLASHING.md](docs/FLASHING.md) | per-device upload, version table, the device-connect checklist, adding a panel |
| [docs/SYSTEM.md](docs/SYSTEM.md) | architecture diagram, equipment tables, memory budgets |
| [docs/SCREENS.md](docs/SCREENS.md) | simulator captures of every panel screen |
| [CHANGELOG.md](CHANGELOG.md) | one section per release, newest first |
| [SECURITY.md](SECURITY.md) | how each link is protected, known weaknesses, upstream advisories |
| [docs/RVC-CUSTOM-DGNS.md](docs/RVC-CUSTOM-DGNS.md) | the gateway's own messages on the bus |
| [docs/AGENTS.md](docs/AGENTS.md) | the specialist agents: what to type and when |

⚠️ A change that **adds a node, moves a subsystem between nodes, or changes
what a screen shows** is not done until that sweep is done — including the
`docs/SYSTEM.md` mermaid diagram and equipment table. A screen change also means
retaking the images in `docs/images/` and republishing the browser simulator
([sim/web/README.md](sim/web/README.md)). Ask nobody; it is part of the work.

## Build / flash / monitor

Requires ESP-IDF **v5.3+**; developed and verified against **v5.5.5** with
LVGL 9.5.0, esp_lvgl_port 2.8.0, esp_lcd_touch_gt911 1.2.0 (pinned in the
committed `dependencies.lock`).

**Activate the environment first in every new shell** — `idf.py` is not on the
global PATH:

```
. C:\esp\esp-idf\export.ps1
```

```
idf.py -B build_mid_coach "-DPANEL=mid_coach" "-DSDKCONFIG=build_mid_coach/sdkconfig" build
idf.py -B build_mid_coach "-DPANEL=mid_coach" "-DSDKCONFIG=build_mid_coach/sdkconfig" -p COM5 flash monitor
idf.py -C gateway -B gateway/build build
idf.py -C valves  -B valves/build  build
```

⚠️ **Always pass `-DSDKCONFIG=` for a panel.** Only `PANEL` is cached per build directory;
without the argument all panels share one root `sdkconfig`.

**Secrets come from `secrets.local.defaults`** (#148, gitignored, repo root). Every project
includes `tools/firefly_secrets.cmake` before `project()`: a new sdkconfig takes the file's
values, an existing one has those settings overwritten from it (`tools/apply_secrets.py`,
names only in the log), and a local build without the file stops. CI passes
`-DFIREFLY_ALLOW_TEST_KEY=ON`. So build folders are disposable, but a **non-secret** hand
edit in an sdkconfig is still lost on regeneration: put those in the committed
`sdkconfig.defaults` / `panels/sdkconfig.<panel>.defaults`. Never set a secret through
menuconfig; the next configure puts the file's value back.

Use one build dir per panel (PANEL is cached; switching values in a shared
build dir requires `fullclean`). Valid PANEL values = basenames of headers in
`panels/`. Panel identity: `PANEL_INDEX` → RV-C source address `0x80 + index`;
see `panels/REGISTRY.md`. Never reuse an index.

## Firmware version + the device-connect checklist

Every display panel shows its version in the status bar between the panel
name and the tank readout (`MID COACH v2.05`) and on
the first line of the boot log. `main/firefly_version.h`:
**MAJOR** is global (bump ⇒ every device is stale); **MINOR** is per panel
(`PANEL_VERSION_MINOR` in `panels/<name>.h`) — devices are *expected* to sit
on different minors. Rendered `v%u.%02u` via `snprintf`.

[docs/FLASHING.md](docs/FLASHING.md) → *Current flash status* is the
authority on what needs reflashing: a **Last validated** column (what is
actually on that unit) beside a **Recommended** column (what `main` builds).
⚠️ **Bump the version and update that table in the same commit as the change.**

⚠️ **Every time a device is connected** to flash, test or monitor, run the
checklist in [docs/FLASHING.md](docs/FLASHING.md) → *Every time a device is
connected*: capture the MAC, flash, **listen to the log for 15 seconds** and
confirm a clean boot, capture the memory footprint and feature inventory, and
update the version table. A flash nobody watched boot is not a flash that
worked.

⚠️ **Credentials never enter a committed file.** Device MACs, the ESP-NOW
network key, BLE peer addresses, the EasyTouch account password and the hub's
Wi-Fi name and password live only in the gitignored `secrets.local.defaults`
(the build input) and `DEVICES.local.md` (the registry) — see *Local machine
setup* in the flashing guide. `secrets.example.defaults` is the committed
template with public placeholders. A fresh clone has neither local file, so the
owner keeps **both in a password manager**; recovery steps are in the flashing
guide's *Back up your secrets*. Never print the key or a password. Committed docs name devices by
role. Run `git grep -nEi "([0-9a-f]{2}:){5}[0-9a-f]{2}"` before a docs commit;
it should return only `AA:BB:CC:DD:EE:FF` placeholders.

Sniffer mode (log every RV-C frame — how the instance map gets verified):
`idf.py menuconfig` → *Firefly Touch Panel* → *RV-C sniffer mode*, or add
`CONFIG_FIREFLY_SNIFFER_MODE=y` to `sdkconfig.defaults` for a bench build.

**Bus survey + custom-DGN probe** (issue #96, diagnostic only, off by default):
`CONFIG_FIREFLY_BUS_SURVEY` / `CONFIG_FIREFLY_BUS_PROBE` on a `mid_coach` build record what is
on the bus over time and, on serial command only, transmit synthetic frames in a candidate
custom DGN block to see whether the G6 tolerates them. Build it from a *copy* of
`build_mid_coach/sdkconfig`, capture with `tools/survey_capture.ps1` (works over the USB port
too: the build polls the USB-Serial/JTAG RX FIFO for commands), and read
[docs/BUS-SURVEY.md](docs/BUS-SURVEY.md) first.

Host unit tests (pure-C protocol code, any host compiler):

```
cd components/rvc_protocol/host_test
gcc -Wall -Wextra -I../include ../rvc_protocol.c test_rvc.c -o test_rvc && ./test_rvc
```

## Simulators (see the screens without hardware)

Both build the **real UI sources** (`main/ui/`, `ui_common`, the protocol codecs, the panel
headers) with the firmware's LVGL version from `managed_components/`, so run one `idf.py
build` on a fresh clone first.

- **Browser** (`sim/web/`): all three panels in one page sharing a pretend coach, with the
  real LVGL pool sizes. Live at <https://gauthig.github.io/firefly-touch/>. `python
  sim/web/build.py`, then commit `sim/build_web/index.html` to `gh-pages` by hand (#127).
  Scan the page for credentials before publishing.
- **Desktop** (`sim/`): a native Windows exe. ESP headers are shadowed by `sim/stubs/`;
  `sim_stubs.c` fakes the bus and the readings through the same `ui_on_*()` entry points.

```
cd sim
.\build.ps1 -Panel main_cabinet -Run                       # interactive; -Panel defaults to mid_coach
.\build.ps1 -Shot p.bmp -Section "TANKS,@1500"              # headless: tap sequence, @ms = wait
```

Environment variables that pick the faked readings are listed in
[docs/SCREENS.md](docs/SCREENS.md) → *Taking these captures again*. Needs the WinLibs gcc,
cmake/ninja from ESP-IDF, and SDL2 in `sim/third_party/` (gitignored).

- ⚠️ **The window is the firmware's LOGICAL resolution** (`PANEL_LOGICAL_W/H`): 480x800 for
  the 4.3B, 1024x600 for the 7B. All layout sizes itself off
  `lv_display_get_*_resolution()`. Don't "fix" it to the physical size.
- `--shot` renders the whole display, not `lv_snapshot_take()` of one screen: a snapshot
  misses everything on `lv_layer_top()` (dim overlay, popups).
- `section:` taps match **clickable** parents only; card titles repeat tile names.

## Architecture

One codebase, many panels: `panels/<name>.h` defines `PANEL_NAME`, `PANEL_INDEX`, the
buttons and the feature flags; every flag and its default is documented in
`main/panel_config.h`. RV-C source address = `0x80 + PANEL_INDEX`.

### Task map

| Task           | Core | Prio | Role |
|----------------|------|------|------|
| `twai_rx`      | 0    | 12   | blocks on `twai_receive`, stamps bus liveness, sniffer logging, decodes `DC_DIMMER_STATUS_3`, posts to status queue |
| `twai_tx`      | 0    | 11   | drains TX queue → `twai_transmit`; checks the controller every second (`can_recovery`). Nothing else ever blocks on the bus |
| `dgn_rx`       | 0    | 8    | (`PANEL_DGN_RX`) converts the gateway's custom DGNs (`main/dgn_rx.c`, host-tested `main/dgn_convert.c`) and calls `ui_on_battery_status()` / `_shore_power()` / `_solar_status()` / `_hvac_status()` / `_valve_status()` |
| `espnow_rx`    | 0    | 10   | (panels with ESP-NOW) checks signatures, calls the registered callbacks |
| `state_mgr`    | 0    | 9    | owns instance→{level,on} table; on change calls `ui_on_status()` under the LVGL lock, and the registered ESP-NOW status sink if any |
| LVGL (port)    | 1    | 4    | rendering + touch; callbacks only enqueue via `main/bridge_tx.c` |

`main/bridge_tx.c` is the one place the UI sends through. It resolves at build time to CAN
(`twai_enqueue_*`) or ESP-NOW (`espnow_link_send_*`), so `ui.c` never branches on role. A CAN
panel sends thermostat changes as `0FFCA` and valve commands as `0FFCE`.

**Invariant:** icon/button visual state is driven ONLY by status frames from
the bus (or, on a remote panel, status relayed from the bridge's bus) —
never by locally sent commands. That keeps panels in sync with the factory
switches and the Firefly app. The one exception is the thermostat, where a pending
change shows in amber until a status confirms it.

Data flow (CAN-connected panel): touch → `ui_dimmer_button` event →
`panel_send_cb` → `bridge_enqueue_dimmer_cmd()` → `twai_enqueue_dimmer_cmd()`
→ TX queue → `twai_tx` → bus …then… bus → `twai_rx` → status queue →
`state_mgr` → `ui_on_status()` → widget. On `bedroom_remote` both directions go
through the gateway as signed ESP-NOW frames.

### Components

- `components/rvc_protocol` — pure C (no ESP deps): 29-bit ID pack/unpack,
  DGN encode/decode. Host-testable (`host_test/`).
- `components/firefly_dgn` — pure C codec for this coach's **own** DGN block
  `0FFC0`–`0FFCF` (climate, batteries, bank, shore lines, solar, valves, gateway
  heartbeat), the single implementation of the layouts in
  [docs/RVC-CUSTOM-DGNS.md](docs/RVC-CUSTOM-DGNS.md). Floats in engineering units
  with `NAN` = not available; rounds to the nearest step and saturates, never
  wraps. Command decoders reject anything not exact. Host-tested (`host_test/`,
  `-lm`). Produced by `gateway/main/gw_publish.c`, read by `main/dgn_rx.c`.
- `components/can_recovery` — pure C schedule for restarting a CAN controller that went bus-off.
- `components/fw_update` — pure C rules for remote updates (#140): the signed 64-byte manifest, the
  device's accept check, the in-order piece transfer over a lossy radio, the frame layouts, and the
  hub's update-network window. `tools/remote_flash.py` signs the same manifest; a host test pins the
  two together byte for byte. Update frames are ESP-NOW types 10–13, plus 14/15 for `main_cabinet` turning the hub's network on or off
  and the hub reporting it (`main/ui/update_net.c`, pure C), and 16/17 for `main_cabinet` opening the hub's
  Bluetooth pairing window and the hub reporting it with the passkey encrypted (`main/ui/phone_pair.c`, pure C, #154); all received only where
  `CONFIG_FIREFLY_ESPNOW_FW_FRAMES` is on (hub, gateway, `bedroom_remote`, `mid_coach`, `main_cabinet`), so other nodes keep small radio buffers.
- `components/phone_link` — pure C rules for the phone app's Bluetooth link to the hub (#142, #154): the
  session handshake (app secret, challenge and answer), the status and command messages, and the light
  catalog (checked against `coach_lights.c` by its host test). Used by `hub/main/hub_ble.c`, which pairs
  only inside the window `main_cabinet` opens (LE Secure Connections, passkey shown on `main_cabinet`,
  at most 6 bonds). `tools/phone_test.py` (bleak) is the laptop stand-in for the app. The hub streams
  nothing to a signed-in app until it sends **SYNC** (`0x26`): Windows and Android keep a link and its
  subscription across app runs, so a subscribe is no "ready" signal. Status is paced (2 per 20 ms tick,
  never below 6 free NimBLE buffers, 24 buffers) so the phone's own writes always find one.
- `android/` — the Firefly app (#155), Kotlin + Jetpack Compose, API 26+, sideloaded. `logic/` and
  `proto/` are plain Kotlin and unit-tested (`gradlew testDebugUnitTest`, CI job *Android app*):
  `PhoneLink.kt` and `FireflyDgn.kt` are ports checked against the C headers and host-test vectors,
  `ClimateLogic.kt` / `ValveTap.kt` / `TankWarn.kt` port the panels' rules, `CoachControl.kt` holds the
  gestures, pending taps and the valve latch. `ble/BleHub.kt` is the only Android-Bluetooth code.
  ⚠️ On Android 17 a `RECEIVER_NOT_EXPORTED` receiver never hears `ACTION_BOND_STATE_CHANGED`; the bond
  wait uses an exported receiver **and** polls `bondState`. ⚠️ **Dump valves are view-only on the phone**
  (owner, 2027-01-01): no valve command path exists in the app or the hub. Build with the JDK at
  `C:\Program Files\Android\openjdk\jdk-21.0.8` (`JAVA_HOME`).
- `components/fw_receiver` — the device side (#140 step 3): takes an offer from the hub, writes the
  pieces to the spare slot on its own task, checks the SHA-256, switches slots and restarts. The new
  image keeps itself (`fw_receiver_watch()`) after 30 s once it has verified a signed frame from another node and passed
  the device's own check (gateway and the CAN panels: the G6 heard on CAN); if not by 90 s, or on a reset first, it rolls back
  (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`, proven on `mid_coach` 2026-12-28 and `main_cabinet` 2027-01-01). Either way it reports to the hub, a rollback at once. Builds to
  stubs without `FW_FRAMES`. ⚠️ Gateway and panels now use the two-slot `partitions.csv` (app at
  0x20000): the first flash onto it must be by USB, and `nvs` stays at 0x9000.
- `components/valve_relay` — pure C rules for getting a valve command over a lossy radio (see *Dump-valve node*).
- `components/light_timer` — pure C rule for turning off a light left on too long. The gateway's `gw_cargo.c`
  feeds it the cargo lights' status (#109): counted from the G6's status frames, OFF after
  `CONFIG_FIREFLY_GW_CARGO_AUTO_OFF_MIN` (default 240, 0 = never), 3 tries 2 s apart, then a fresh count.
- `components/espnow_auth` — pure C signing, checking and replay protection for
  ESP-NOW frames (own SHA-256/HMAC, checked against the published vectors).
- `components/board` — board bring-up: RGB timings, GT911, esp_lvgl_port
  glue, TWAI init. One component, one board compiled: `board_4_3b.c`,
  or `board_lcd7b.c` (the 7B, `BOARD=lcd7b`), chosen by `BOARD`, all
  behind `include/board.h` so `main/` and `sim/` never name a board. RGB
  timing / pin values follow the vendor demos — **merge points are marked in
  each file; diff against the current Waveshare demo (or Espressif's
  `ESP32_Display_Panel` board definition) when bringing up hardware, don't
  invent timings.**
  ⚠️ Only the SOURCE selection is conditional in its `CMakeLists.txt`;
  `REQUIRES` is a constant list. IDF resolves the dependency graph in an
  *early expansion* pass that runs before the project's variables exist, so
  anything conditional on `BOARD` there evaluates with `BOARD` unset. An
  earlier attempt used two components that each registered empty unless
  selected; every `REQUIRES` silently became nothing and the build failed
  with "board.h: No such file" while the CMake looked correct.
- `components/ch422g` — minimal CH422G IO-expander driver for the 4.3B
  (`board_4_3b`). Register-less: a data byte per
  fixed address, 0x24 (WR_SET) / 0x38 (WR_IO).
- `components/ws_io_expander` — the 7B's IO expander (`board_lcd7b`). ⚠️
  **The 7B is NOT a CH422G** despite the vendor wiki's wording. It is
  Waveshare's register-addressed "IO_EXTENSION" at 0x24 only: 2-byte
  `{reg,val}` writes (`0x02` mode / `0x03` output / `0x05` PWM), and it has a
  real backlight PWM the CH422G lacks. Confirmed by I2C scan of the board:
  0x24 + GT911@0x5D answer, 0x23/0x38 do not. Same EXIO pin map as the
  CH422G (IO1 TP_RST, IO2 backlight, IO3 LCD_RST, IO5 USB/CAN).
- `components/ui_common` — theme (`ui_theme`), shared button widget
  (`ui_dimmer_button`: lights, nav tiles, floor-plan fixtures), the tank gauge
  (`ui_tank_wave`),
  panel-config types (`panel_def.h`), and `ui_metrics.h` — every pixel
  size / font, with a `UI_METRICS_LARGE` variant. Buttons show label text
  only (no icon glyph); background swaps dark blue -> light blue between
  off/on (see *UI* section below).
  ⚠️ `UI_METRICS_LARGE` is a compile define injected by
  `components/ui_common/CMakeLists.txt` when `BOARD == lcd7b` (and by
  `sim/CMakeLists.txt` when `PANEL == main_cabinet`) — **not** a `PANEL_*`
  macro, because `ui_common/*` only ever include `panel_def.h`, never
  `panel_config.h` or a panel header.
- `components/espnow_link` — ESP-NOW transport, signed frames only (see *ESP-NOW* below).
  No dependency on `main/`; mirrors the command/status structs as its own.
- `components/valve_control` — dump-valve relay logic for the `valves/` node.
  Same pure-C / ESP-client split as `rvc_protocol` and `jbd_bms`:
  `valve_control.c` is ESP-free and host-tested (`host_test/`), while
  `valve_control_driver.c` holds the TCA9554 I²C writes, the DI sense reads
  and the independent watchdog timer.
  ⚠️ **`valve_mask_is_safe()` is safety-critical, not a nicety.** The
  four-relay H-bridge can tie one motor wire to +12 V and ground at the same
  time, shorting the house battery across it. The earlier two-DPDT design was
  short-proof *by construction*; this one is short-proof only because that
  function refuses the mask. Never relax it, and never drive relays on a path
  that bypasses it. Linked by the `valves/` project only — no panel builds it.
- `components/jbd_bms` — Xiaoxiang/JBD Smart BMS protocol codec
  (`jbd_bms_protocol.c`, pure C, host-testable like `rvc_protocol`) plus a
  Bluedroid GATT-client (`jbd_bms_client.c`) for up to 3 fixed battery
  peripherals (see *Battery monitor* below). The **client** runs on the gateway; a
  panel links the component only for `jbd_bms_protocol.h` and `jbd_bms_combine()`.
- `components/ble_host` — shared Bluedroid bring-up + GAP/GATTC callback
  fan-out, so one node can run all four BLE clients at once. Bluedroid is single-tenant in three places and every one
  of them fails **silently**: the stack init calls are one-shot, the GAP and
  GATTC callback registrations hold exactly one function pointer each (a
  second registration *replaces* the first rather than erroring), and GATTC
  app IDs are one flat namespace per node. `ble_host.h` owns the first two
  and records the app-ID allocation for the third. Any new BLE client goes
  through it — never call `esp_ble_gap_register_callback()` /
  `esp_ble_gattc_register_callback()` directly.
  As of issue #51 it also **arbitrates the single GAP scan**: there is one
  scan per node, and both the Watchdog and the solar controller discover by
  advertised name. Clients register a matcher
  (`ble_host_scan_add_matcher()`) plus a found-callback and ask for scanning
  with `ble_host_scan_want()`; nobody calls `esp_ble_gap_start_scanning()`
  directly. The found-callback fires once scanning has actually **stopped**,
  which is what makes it safe to open a connection from it. Matchers receive
  the advertiser's address as well as its name (issue #105), so a client can
  reject a same-named neighbour inside the scan.
  As of issue #105 it also **arbitrates connection attempts**: the controller
  runs one LE connect at a time, and clients that each opened their own links
  collided whenever their reconnects coincided (every 30 s for the EasyTouch's
  poll-and-release). Every client connects with `ble_host_open()`, which
  issues the open now or queues it, frees the controller on the peer's
  `ESP_GATTC_OPEN_EVT` (or a 35 s safety timer), and owns the BLE 4.2/5.0
  open-API choice that used to be copied into each client. ⚠️ Never call
  `esp_ble_gattc_open()` / `esp_ble_gattc_enh_open()` directly; a client that
  gives up on a connect calls `ble_host_open_cancel()` so a queued open
  doesn't fire later.
  ⚠️ **The Watchdog's name test matches neighbours.** A neighbouring rig's
  Power Watchdog is heard from the stool room — more often than ours — so the
  gateway pins its unit with `CONFIG_FIREFLY_WD_MAC` (local sdkconfig only;
  empty = accept any unit with the right name).
  **Gateway radio budget (#98 step 2c, coach-verified 2026-12-17):** one S3
  held all six links plus ESP-NOW broadcasts, including 20 frames/s of
  synthetic load, for an hour with 0 drops and 0 send failures. WiFi costs
  ~120 KB of internal RAM there (v2.04: ~109 KB left, minimum ~76 KB), so a
  RAM-hungry addition to `gateway/` should go to PSRAM.
- `components/renogy_solar` — Renogy MPPT charge controller (issue #52).
  Same pure-C-codec / ESP-client split as `jbd_bms`:
  `renogy_solar_protocol.c` is host-testable (`host_test/`) and
  `renogy_solar_client.c` is Bluedroid-only.
  ⚠️ **The controller has no radio.** The BT-1/BT-2 module is a transparent
  BLE-to-RS485 bridge, so this speaks plain **Modbus RTU** — not a vendor
  frame format like JBD's or the Watchdog's. Don't go looking for one.
  ⚠️ **Name matching is EXACT, not a prefix** (the opposite of
  `hughes_wd_name_matches()`, and deliberately so). A neighbouring rig's
  Renogy module advertises the same `BT-TH-` prefix, and connecting to it
  gives a perfectly healthy-looking link reporting somebody else's solar.
  Trailing whitespace is ignored because the module pads its advertised name
  to a fixed width (this coach's sends four trailing spaces). An empty name
  falls back to prefix matching, for first bring-up only.
  ⚠️ **A wrong Modbus device id produces SILENCE, not an error**, so the
  client probes the known candidates (255 stand-alone, 16/17 daisy-chained,
  96/97 Communication-Hub) and logs whichever answers. Pin it afterwards.

## ESP-NOW

**Naming:** a panel whose ID ends in `_remote` is wireless and reaches the coach through the
gateway. Any other panel is wired to the bus. The headless nodes are not panels and have no
`PANEL_INDEX`.

**Signed frames, one network key** (`components/espnow_auth`, used by the gateway,
`bedroom_remote` and the valve node). Every frame is a broadcast with an HMAC-SHA256 tag over the sender's MAC, a
counter and the payload. Any sender with the key is accepted, so a new panel needs only the key;
there is no pairing, no peer list and no station ID.
Frames are signed, **not encrypted**. Commands are accepted only from a sender heard in the last
30 s, which stops replays; every node sends a HELLO every 3 s for that. A node with
no key neither sends nor listens.

- `CONFIG_FIREFLY_ESPNOW_NET_KEY` is set only in local sdkconfigs. The committed
  `TEST-ONLY-…` default is public; CI fails on any other tracked value. Never print the key.
- ⚠️ Broadcasts get **no radio-level retry**, and the gateway misses frames while its radio is
  busy with BLE. Anything that must arrive has to be resent until confirmed (the thermostat
  does, every 5 s). A lost frame is not logged anywhere yet (#128).

The old unsigned frames (PMK/LMK, peer MACs) were removed in #124; nothing accepts them any more.

⚠️ **All nodes must share one channel** (`FIREFLY_ESPNOW_CHANNEL`, default 1). A mismatch is
invisible, exactly like a wrong key.

Scaled integers on the wire, not floats. Telemetry receipt does not count towards
`espnow_link_healthy()`.

## Battery monitor (JBD-BMS via BLE)

**The links live on the gateway**: a Bluedroid GATT client (`components/jbd_bms`) for up to 3
Vatrer 300AH packs with Xiaoxiang/JBD BMS boards, at fixed MACs from Kconfig.

⚠️ **Per-pack frames go on the wire as well as the bank.** Both the gateway and the panels use
the same `jbd_bms_combine()`, so the rules exist once. A configured pack that doesn't answer is
published as offline: that is how a panel tells "this pack dropped" from "the gateway is gone".

**The three packs are wired in PARALLEL, so screens show ONE bank** (one voltage, current, power,
SOC and time), with the packs listed below it.

⚠️ **There is no BMS-side aggregation to read instead — don't go looking for
one.** A JBD BLE module is a UART bridge to a single BMS's serial port;
register `0x03` returns only that pack's own data and it knows nothing of its
siblings. Vendor displays that plug into one battery and show the whole bank
are using the packs' **RS485 inter-pack daisy-chain**, a different physical
bus nothing in this project is wired into. The three-BLE-connection
architecture is therefore correct. Bluedroid rather than NimBLE per explicit
project decision — each battery
is its own GATTC "app" (`esp_ble_gattc_app_register()`, app_id == battery
slot index), connected directly by known address (no scan needed, the MAC
is already fixed).

- `CONFIG_FIREFLY_BATTERY_1_MAC`/`_2_MAC`/`_3_MAC` (`gateway/sdkconfig`)
  — each battery's BLE MAC. The placeholder `00:00:00:00:00:00` means
  "unconfigured": that slot is never connected to and never counts toward
  the bank's "N of M" indicator.
- `CONFIG_FIREFLY_BATTERY_POLL_INTERVAL_MS` — **default 30000, range floor
  20000**. JBD BMS units are widely reported to misbehave when polled more
  often than ~every 20 s, so the floor enforces that rather than merely
  documenting it. `jbd_bms_client.c` **derives** its `JBD_HEALTHY_WINDOW_MS`
  staleness window from this (`3 x`) — it was a hardcoded 15000, which
  silently became *shorter* than the poll interval when the default moved to
  30 s, making every pack read as permanently offline between polls. Don't
  re-hardcode it.
- `components/jbd_bms/jbd_bms_protocol.c` — pure C frame codec (request
  builder, `0x03` "basic info" response parser, NTC temperature decode,
  hours-remaining estimator, `jbd_bms_power_w()`, `jbd_bms_c_to_f()`, and
  the `jbd_bms_combine()` bank aggregator), host-testable exactly like
  `rvc_protocol` (`components/jbd_bms/host_test/test_jbd_bms.c`).

  **Byte layout and checksum scope are now VERIFIED**, not assumed. A real
  published JBD response frame is committed as the regression vector
  `k_jbd_doc_frame` in the host test; its own trailing checksum (`0xFBFF`)
  reproduces exactly under `jbd_checksum()`, which is what confirms the
  documented checksum scope (status + len + payload). Layout:

  | offset | field |
  |--------|-------|
  | 0-1 | total voltage, 0.01 V |
  | 2-3 | current, 0.01 A, signed |
  | 4-5 / 6-7 | residual / full capacity, 0.01 Ah |
  | 8-9 | cycle count |
  | 19 | RSOC (used directly, not recomputed from capacities) |
  | 20 | FET status |
  | 21 | cell/string count |
  | **22** | **NTC probe count** |
  | **23+** | **NTC raw values, uint16 BE; `°C = (raw − 2731)/10`** |

  Cross-checks that pin the offsets: 58.88 V ÷ 15 cells = 3.92 V/cell, and
  the frame's 27-byte payload is exactly 23 + 2×2, i.e. the two probes byte
  22 declares. ⚠️ Some secondary sources put the NTC *count* at offset 21 —
  that frame rules it out (15 probes would need a 53-byte payload). Short
  payloads that stop at the RSOC byte still parse; they just report
  `temp_count == 0` and the UI shows "--".

  **CURRENT SIGN CONVENTION: verified 2026-08-23.** Positive = charging,
  negative = discharging, confirmed on the real packs with both directions
  observed. This sat as an assumption for a long time because the captured
  regression frame carries a zero current field and so cannot settle it —
  only a live pack could. Settled now; don't reopen it without a
  contradicting capture.
- ⚠️ **`0x77` is the end marker and also an ordinary data byte** (#113): a frame is complete by
  its length byte, never at the first `0x77`. Ending there made a healthy pack read offline.
- **Watts is not in the protocol** — there is no power field. It is always
  derived. `jbd_bms_combine()` sums per-pack V×I rather than computing
  mean_V × sum_I: identical while the packs agree, but it stays correct if
  one pack reads a different voltage or drops out.
- **Bank aggregation rules** (`jbd_bms_combine()`, pure C, host-tested):
  voltage = mean (packs are hard-tied, so averaging just cancels per-BMS
  shunt/ADC offset); current, power, residual Ah and full Ah = sums; SOC =
  capacity-weighted mean of each BMS's own RSOC (`Σ(soc·full_ah)/Σ(full_ah)`
  — a plain mean for equal packs, but stays right if a pack is replaced with
  a different capacity); time-remaining computed from the **aggregate
  totals**, not averaged from per-pack estimates. Callers pass a **packed
  array of live packs only**, so a pack dropping off BLE shrinks the bank
  rather than dragging the averages toward zero.
- `components/jbd_bms/jbd_bms_client.c` — one connect/discover-service
  (`0xFF00`)/discover-characteristics (notify `0xFF01`, write
  `0xFF02`)/subscribe (register-for-notify + write the CCCD)/poll state
  machine per configured slot, modeled directly on Espressif's Bluedroid
  `gatt_client` example
  (`examples/bluetooth/bluedroid/ble/gatt_client/main/gattc_demo.c`).
  Service/characteristic UUIDs and `BLE_ADDR_TYPE_PUBLIC`
  (`JBD_BMS_ADDR_TYPE` in the file) are **bench-verified 2026-08-20**: all
  3 real batteries connect, subscribe, and stay connected against them —
  no need to try `BLE_ADDR_TYPE_RANDOM`. Polls every
  `CONFIG_FIREFLY_BATTERY_POLL_INTERVAL_MS` once subscribed;
  `jbd_bms_get_status()`/`jbd_bms_healthy()` mirror
  `state_manager_get_tank()`'s valid/invalid contract, and
  `jbd_bms_slot_configured()` separates "configured but offline" from
  "never configured". See *Development notes & gotchas* below for the
  Bluedroid virtual-connection bug that had to be fixed to get all 3
  connecting instead of just the first.

  GATTC app IDs are `BLE_HOST_APP_ID_BATTERY_BASE + slot` and must stay distinct from the
  other clients'.
- UI: `ui_on_battery_status()` only caches; one 1 Hz timer in `ui.c` decides staleness,
  combines the fresh packs and paints. A value derived from the poll interval (3x) decides when
  a pack is stale, so keep `FIREFLY_BATTERY_POLL_INTERVAL_MS` equal on panels and gateway.

## EasyTouch RV thermostat (issue #72)

Micro-Air EasyTouch RV (a **355**, 3 zones). **The gateway holds its one BLE link**
(`components/easytouch`: pure-C JSON codec plus a Bluedroid client). Protocol and captures:
[docs/EASYTOUCH-THERMOSTAT.md](docs/EASYTOUCH-THERMOSTAT.md).

- **Path:** panel → `bridge_enqueue_hvac_change()` → `0FFCA` on CAN, or a signed `HVAC_CMD` →
  gateway → `easytouch_client_submit_change()`. Status returns as `0FFC0`/`0FFC1` or signed
  telemetry. No command ack: the next status is the confirmation.
- **The client polls and releases** (connect, `Matched` auth, send queued changes, Get Status,
  disconnect) every 30 s, so the phone app stays usable. `submit_change()` reconnects ~1.2 s
  later, not at once, to dodge the HCI-0x3e "failed to establish" retry.
- **Tap rules are `main/ui/climate_logic.c`** (pure C, host-tested): setpoint taps collect for
  0.65 s, the pending value shows in amber, the change is resent every 5 s and forgotten after
  25 s. Every command is an absolute "set X to Y", so repeats are harmless.
- **Zone off is `mode:0`.** Never send a `power` key: that is system-wide.
- **Mode numbers** (captured): 0 off, 1 fan, 2 cool, **4 Aqua-Hot**, **7 electric heat**, 11
  auto. `current_mode`: 0 idle, 2 cooling, 4 heating. Panels no longer offer Auto (owner's
  choice) but still show it.
- ⚠️ **The real thermostat pretty-prints its JSON** (TAB after `:`, newline between entries).
  `k_real_status_355` in the host test is the captured frame.
- ⚠️ **BLE 4.2 host needed.** `ble_host`'s scan uses the legacy GAP API, which is not linked
  when `BT_BLE_50_FEATURES_SUPPORTED` is on ("undefined reference to
  esp_ble_gap_set_scan_params"). Set in `gateway/sdkconfig.defaults`.
- ⚠️ **LVGL task stack.** Deep screens overflow the default 8 KiB LVGL stack now and then; it
  looks like "the screen blinks and jumps to the first screen" (a watchdog reboot).
  `components/board/CMakeLists.txt` gives 24 KiB to `bedroom_remote` (PSRAM) and
  `main_cabinet` (internal, which renders faster). A new panel with a thermostat must be added
  there (#75 was this omission).
- `CONFIG_FIREFLY_EASYTOUCH_PASSWORD` lives in `secrets.local.defaults` only.

## Shore power and solar

The gateway holds the Hughes Power Watchdog and Renogy solar links too. Each headless project lists shared components
**individually** in `EXTRA_COMPONENT_DIRS`: pointing at `components/` would drag in LVGL.

### `components/hughes_watchdog` — Gen 1 Power Watchdog

Service `0xFFE0`, notify characteristic `0xFFE2`. **No init command and no
polling** — it streams ~1 Hz once subscribed, and there is no way to slow it
down (so the JBD-style poll-interval concern does not transfer). 40-byte
packets arrive as two 20-byte notifications needing reassembly. A 50 A unit
sends one packet **per line**, tagged at offsets 37-39 (`00 00 00` = L1,
`01 01 01` = L2); a 30 A unit only ever sends L1.

| offset | field |
|--------|-------|
| 0-2 | header `01 03 20` |
| 3-6 / 7-10 / 11-14 / 15-18 | volts / amps / watts / kWh, BE int32 ÷ 10000 |
| 19 | error code (0=OK, 1-9=E1-E9, 11/12=F1/F2) |
| 31-34 | frequency, BE int32 ÷ 100 |
| 37-39 | line ID |

⚠️ **Name matching is a SUBSTRING, not a prefix.** This coach's unit
advertises as **`APMD1CB0DE309`** — leading `A`. Every public integration
prefix-matches `PMD`/`PWS`/`PMS` and would fail to detect it. Don't
"simplify" `hughes_wd_name_matches()` back to a prefix test.

⚠️ **Gen 1 cannot be commanded to switch power, and this is settled.** The
ASCII strings (`relayOn`, `reset`, `setTime`, `backLight`) are known from
the official Android app, but the wire framing is not: writes to `0xfff5`,
`0x1003` and `0x1005`, with and without CRLF, are accepted at the GATT layer
and ignored by the device. TechBlueprints' Gen 1 handler is receive-only for
the same reason. Only **Gen 2** (EPOW models, `WD_V5`/`WD_E5`/`WD_V6`/`WD_E6`,
`$yw@` framing) has a working relay command (`SetOpen`, cmd `0x0B`). The
client here is receive-only by design, not by omission.

⚠️ **Chip portability trap.** `esp_ble_gattc_enh_open()` is the BLE 5.0 path
the S3 needs; the classic ESP32 is BLE 4.2 and wants `esp_ble_gattc_open()`.
Both `hughes_wd_client.c` and `jbd_bms_client.c` select on
`CONFIG_BT_BLE_50_FEATURES_SUPPORTED` in their `try_connect()`. Any new
client on this node needs the same guard.

⚠️ **Several BLE clients share one Bluedroid.** `components/ble_host` owns the stack and the
single GAP/GATTC callback slots. Every client must also filter registration events by its own
`app_id`, or whichever registered last captures the other's `gattc_if`.

Shore readings go stale after 20 s of silence. A 30 A pedestal reports one line, and line 2 is
then hidden, not shown as zero.

## Dump-valve node (`valves/`)

A Waveshare **ESP32-S3-ETH-8DI-8RO** relay board in the basement bay that drives the two
DrainMaster Premium dump valves. Separate ESP-IDF project, headless. Wiring and control rules:
[docs/DRAINMASTER-VALVES.md](docs/DRAINMASTER-VALVES.md).

| Part | State |
|---|---|
| Relay interlock, 2 s watchdog, sense circuits, sensed position | ✅ verified on both valves 2026-10-16 |
| Control through the gateway (`0FFCE`, #124) | ✅ both valves from both wired panels, 2026-12-20 |
| OPEN did nothing once, 2026-12-13 | #123; the 50-day clock fault (#131) fits but is not proven |

⚠️ **Check `git branch -a` and `gh pr list` before concluding a feature is
missing.** An earlier version of this section said "no firmware written and no
GitHub issue opened", which was wrong, and a session offered to rebuild work
that was sitting unmerged on `feature/64-*`.

**How the panel behaves (v2).** One button per valve that offers the opposite of the sensed
state. Rules in `main/ui/valve_tap.c` (pure C, host-tested), drawn by `ui_valve_card.c`: OPEN
takes two taps (second one 0.4–5 s after the first), CLOSE takes one, unknown or stale offers
CLOSE (the safe direction, and the only way to retry a close that never reached the sensor). The
valve node deliberately does **not** filter commands: not sending CLOSE to a closed valve is the
panel's job, and an OPEN must never be suppressed, because the reed leaves its stop early in the
stroke.

**The reported position follows the sensor** (`valve_sense_task`), so a valve moved
with the wall rocker shows on the panel too. Not closed is shown as OPEN (red); a
CLOSE that never reaches the sensor latches UNKNOWN until the valve is seen closed.
`FIREFLY_VALVE_SENSE_TEST` is a read-only build that logs DI1/DI2 plus an 8-pin
scan and drops every drive command — use it for any sense-circuit work.

It is a board of its own so that no other device hanging can leave a valve motor energised.

The facts most likely to be re-derived the hard way:

- ⚠️ **The `-8DO` sibling board is NOT relays.** "8DO" is eight Darlington
  *transistor sinks*, 500 mA, sink-only — it cannot reverse polarity and
  cannot drive the motor. `-8RO` is the relay one. The listing photos are
  identical; only the part number distinguishes them.
- ⚠️ **Relays are behind a TCA9554PWR at I²C `0x20`** (EXIO1–8), not direct
  GPIO. I²C is GPIO41/42, shared with the RTC. DI 1–8 are GPIO4–11.
- ⚠️ **Four relays per valve, NC contacts unwired, all 8 channels consumed.**
  A Form-C NC is connected at rest; using it would park a motor wire at
  ground and short the factory wall rocker when someone pressed it. Unwired
  NC is what makes the rest state a true float, which is the property the
  whole parallel-with-the-rocker design rests on. An earlier two-DPDT design
  was short-proof *by construction*; this one is not, so a **firmware
  interlock refusing "one wire on both rails" is mandatory**.
- ⚠️ **WHITE positive opens** — measured, and the opposite of what the
  DrainMaster harness labels imply. Those labels are wire names, not polarity.
- ⚠️ **The MAG reed senses FULLY CLOSED, not open**, and nothing has an
  end-of-travel cutout. Close is closed-loop; open is a timed run under a
  hard **2 s** ceiling enforced by an independent timer, never a
  `vTaskDelay` inside the drive routine.
- ⚠️ **Do not land the reed pair on a digital input directly.** The DI optos
  want milliamps, which lights DrainMaster's own indicator LED when it should
  be dark. Sense is a 100 kΩ/100 kΩ divider + 100 nF → a transistor sinking the
  DI. **Built with a 2N3904 NPN** (a 2N7000 also works). Verified: the wall
  switch LED is fully dark closed and full red open, so the divider is fine.
- ⚠️ **The board's DI is ACTIVE-LOW**, measured on the real valves: `raw=0` =
  fully closed (transistor on), `raw=1` = not closed. The docs had assumed
  the opposite. `CONFIG_FIREFLY_VALVE_DI_ACTIVE_LOW` (default on) applies it.
- ⚠️ **DI1 (GPIO4) floated LOW with its terminal empty** and looked like a dead
  input for hours: the driver had the pull-ups off and that channel has no
  working external one. `valve_control_driver.c` enables the internal pull-ups.
  A pin that reads 0 with its opto LED off is a floating pin, not a dead one.
- ⚠️ **TO-92 orientation: turning the part round swaps C and E.** Flat face
  toward you, legs down = E-B-C left to right, so in a breadboard column the
  top leg is E with the flat face LEFT and C with it RIGHT. Both sense
  transistors sit flat-face-LEFT, E in row 5, C in row 7. The black half of the
  breadboard diagram was once drawn flat-face-right with E still on top, which
  is impossible; built that way the part is reversed and, with the sensor
  signal removed, reads base ≈ 0.6 V / collector ≈ 7 V (the E-B junction
  breaks down like a Zener) while holding the DI on. Healthy: ≈ 0 V / 10–12 V.
- ⚠️ **The magnet test does nothing with the valve CLOSED** — its own magnet
  already holds the reed. Use the wall rocker, or pull the GREEN wire, to
  make the sensor leave closed.
- **The valve node's USB is plugged in only at the bench.** It is outside the
  RV on its own 12 V, `mid_coach` is inside, and the laptop can reach one at a
  time. ESP-NOW is the real link between them, so verifying one from the
  other's USB is a genuine range test.

**The radio side** (#124): signed frames with the gateway only, `ESPNOW_FRAME_VALVE_CMD` = 5 / `_STATUS` = 6.
`gateway/main/gw_valve.c` takes `0FFCE`, publishes `0FFCD`; the rules are `components/valve_relay` (pure C):
repeat every 150 ms for 1.5 s until a status carries the command's id, the node acts on an id once, a newer
command replaces an older one.

- **Restart** (#137): types 8 / 9. After each start of its own the gateway asks the node to restart until it answers
  "just started"; the node refuses while a valve is in use. Rules: `valve_restart_*` in `components/valve_relay`.
- ⚠️ **NO STATUS is not OFFLINE.** The gateway publishes a silent node as offline only if it has ever heard one
  (NVS `gw_valve`/`known`), so panels read NO STATUS if none was ever heard.
- Wireless panels hear positions from the node or from the gateway's copy. One that gets valve buttons must send
  `VALVE_CMD` itself and must **not** be relayed: the node would get the command twice, with two ids.

## RV-C protocol

| DGN | Name | Direction | Use |
|-----|------|-----------|-----|
| `0x1FEDB` | DC_DIMMER_COMMAND_2 | TX | instance, group(0xFF), level 0–200 (0.5 % steps), command, duration |
| `0x1FEDA` | DC_DIMMER_STATUS_3  | RX | instance, operating level, load status (derived from level > 0) |
| `0x1FFB7` | TANK_STATUS | RX | broadcast by the Garnet SeeLevel II 709-RVC (source addr `0xAF` here, not the `0x48` in public docs; 3 sensors); instance, relative level, resolution, absolute level (L), tank size (L) — see *Tank sensors* below |

29-bit ID: priority (default 6) bits 26–28, DGN bits 8–24, source address
bits 0–7. Commands used: 0 set-level, 2 on, 3 off, 4 stop, 5 toggle,
**19/20** ramp up/down (full enum in `rvc_protocol.h`). ⚠️ The enum was
misnumbered before 2026-08-08 (17/18 as ramp up/down — actually "ramp
brightness"/"ramp toggle"); spamming 17 during hold-to-dim wedged the G6A's
dimmer engine for that load until the G6 was power-cycled. Command codes are
now cross-checked against rvc-proxy and rvc2hass (both proven on real
coaches) — don't renumber without a captured factory frame. Byte 5
(interlock) must be **0x00**, never 0xFF. ON/OFF taps carry an explicit
level of 200 (100 %), matching the proven frame
`[inst FF C8 cmd FF 00 FF FF]`.

Dimmer button behavior: tap = toggle (multi-instance buttons send explicit
ON/OFF to all members so they can't desync; shown ON if **any** member is
on), press-and-hold = ramp (direction alternates per hold, re-sent while
held, STOP on release).

### Tank sensors (SeeLevel II 709-RVC)

This coach has a Garnet SeeLevel II 709-RVC tank monitor with 3 sensors
(Fresh, Grey, Black) on the RV-C bus. It broadcasts read-only
`TANK_STATUS` (`0x1FFB7`) — a **different DGN from the dimmer loads
above**, decoded on its own path (`twai_tasks.c` → a dedicated tank table in
`state_manager.c`, never the dimmer table). The gateway relays it to `bedroom_remote`.

**Byte layout and instance mapping bus-confirmed 2026-08-15** via sniffer
mode on `mid_coach`: instance 0 = fresh, 1 = black, 2 = gray (matches
the public research). **Percent formula corrected against real captured
frames** — public sources (Garnet/Victron docs,
`linuxkidd/coachproxy-os`'s `rvc-spec.yml`) describe it as
`relative_level / resolution`, but that's wrong for this unit: resolution
is the SeeLevel's total capacitive-sensor-segment count for that tank's
strip (varies per instance — 32 vs 28 on this coach), not a
percent-per-count divisor, so plain integer division always truncated to
0. Correct formula: `percent = relative_level * 100 / resolution`. Full
detail and the three captured frames (also used as
`host_test/test_rvc.c` regression vectors) are in
[docs/instance_map.yaml](docs/instance_map.yaml) → `tank_dgn`.

**Known limitation, accepted 2026-08-15: displayed percent won't exactly
match the SeeLevel unit's own front-panel digits.** Compared directly on
the bench: Fresh panel 12% vs SeeLevel 9%, Grey 67% vs 68% (near-exact),
Black 10% vs 14%. Likely cause: the SeeLevel's own display applies
per-tank shape compensation (correcting the raw "N of M segments wet"
ratio for non-rectangular tank geometry) that isn't exposed over RV-C —
`TANK_STATUS` appears to carry the raw, uncompensated ratio. Reverse-
engineering that curve isn't practical from the bus alone. See
[docs/instance_map.yaml](docs/instance_map.yaml) → `tank_sensors` for the
full comparison and reasoning.

## Instance map

[docs/instance_map.yaml](docs/instance_map.yaml) is the full table, with what is confirmed on the
bus. `main/ui/coach_lights.c` lists every light, inside first; the *N on* count and the all-lights buttons use the inside part,
and a host test checks it against `PANEL_PLAN_LIGHTS` in `panels/main_cabinet.h`. ⚠️ A button must
drive every instance of its fixture: the bathroom is 13 **and** 14 (#93). Unconfirmed instances
and the unassigned stool-room accent (23): #125.

- **Note A:** hitch/patio, factory legend "P45, H44, 45". A switch (on/off) on
  instances 44+45 (main_cabinet's outside screen); the P/H prefixes may indicate a different
  load type or a scene. Unconfirmed (#125).
- **Note B:** PL1 is the factory switch-panel backlight — probably not a
  DC_DIMMER instance. Never implemented as a real DGN (the old manual
  PANEL LIGHTS button only ever drove the panel's own LCD locally, never a
  CAN frame — see the *Automatic backlight* note in the UI section, which
  replaced that button with automatic idle dim/off). Capture factory
  frames in sniffer mode to implement the real DGN if PL1 is ever wanted.
  Lead: on Spyder-based coaches panel backlights use
  `GENERIC_INDICATOR_COMMAND` (status `0x1FED7`) with group = panel ID and
  function 0 = set brightness (per CoachProxy's Tiffin notes) — Firefly may
  do the same.

## Board pinout (Waveshare 4.3B)

I2C: SDA 8 / SCL 9 (GT911 @0x5D + CH422G). Touch INT: GPIO4. RGB: DE 5,
VSYNC 3, HSYNC 46, PCLK 7, data B3–B7/G2–G7/R3–R7 =
14,38,18,17,10 / 39,0,45,48,47,21 / 1,2,42,41,40. CH422G EXIO: 1 = TP_RST,
2 = backlight enable (on/off only), 3 = LCD_RST.

### Open pin/protocol TODOs (all marked in code)

1. **TWAI TX/RX = GPIO15/16, empirically confirmed correct** — the
   2026-08-08/09 coach test had commands reaching the G6 and toggling a real
   load, which only works if these pins drive the actual TJA1051 transceiver
   (`board_4_3b.h`). Settled; in daily use.
2. Source addresses: the 2026-11 survey found no collision on this coach. Sniff first on
   another one.
3. `DC_DIMMER_COMMAND_2` byte 1 (group) sent as 0xFF — compare against
   captured factory switch frames (`rvc_protocol.c`). Byte 5 (interlock) is
   resolved: must be 0x00 (0xFF suspected in the 2026-08-08 G6 load-latchup;
   all proven implementations send 0x00).
4. `DC_DIMMER_STATUS_3` bytes 3–6 semantics unverified across RV-C revisions
   (`rvc_protocol.c`); `load_on` is derived from level > 0.
5. GT911 may sit at 0x14 instead of 0x5D depending on INT strap at reset
   (`board_4_3b.c`).
6. Backlight is on/off only via CH422G; dimming is emulated with an LVGL
   overlay. Probe for a PWM-capable backlight route (`board_4_3b.h`, `ui.c`).
7. RGB timings copied from the Waveshare 4.3 demo — diff against the current
   4.3B demo release at hardware bring-up (`board_4_3b.c`).

## UI

**`main/ui/`**: `ui.c` owns the data, staleness rules and timers; the other files lay out and
paint and never parse frames.

| File | What |
|---|---|
| `ui_dashboard.c`, `ui_plan.c`, `ui_sections.c` | `main_cabinet`: home, floor plans, climate / power / solar. `ui_sections.c` also holds rules shared with the 4.3" panels |
| `ui_tabs.c` | the 4.3" panels (`PANEL_HAS_TAB_BAR`): lights, tanks, climate, power, and the live tab bar |
| `ui_valve_card.c` + `valve_tap.c` | dump-valve button; rules in pure C |
| `climate_logic.c`, `coach_lights.c` | thermostat taps; the coach's lights, inside and outside. Pure C |
| `ui_kit.h` | colours and small building blocks. Use these for anything new |

Approved mockups: `docs/mockups/` (they predate the single valve button). The owner approves a
mockup before a redesign is coded.

- **Screens are all built up front** as sibling containers in `s_screens[]`, so status updates
  keep hidden ones right. `PANEL_BTN_SCREEN_SWITCH` names its target in `instances[0]`.
- ⚠️ **An update timer must sweep `s_screens[]`, never one screen's button array.** A readout
  that moves to another screen otherwise builds fine, shows `--` forever and logs nothing.
- ⚠️ **No `%f` in LVGL formatters**: LVGL's built-in printf prints "f" on hardware, while the
  simulator looks right. Format with `snprintf` first.
- **Header, top right:** the fuller of grey and black with its percentage, orange from 80 %, red
  with a blinking dot from 89 %; an open valve takes its place. From 89 %, panels that show tanks
  don't dim.
- **Backlight:** 120 s idle dims to 50 % (a tap still works); 300 s turns it off, and the first
  touch only wakes it. After that the panel is back on `PANEL_DEFAULT_SCREEN`. Not yet confirmed
  on the 7B, where the backlight line also controls the panel's DISP pin (#126).
- **Lights tab** (`PANEL_HAS_LIGHT_SWEEP`): counts every inside light. Off/on goes out one
  load at a time, 100 ms apart. Never send a burst to the G6.
- **Buttons** show label text only. Lit background is the on-state; `PANEL_NIGHT_LIGHTS`
  (bedroom) uses an amber outline instead.

**Display orientation: portrait (90° CW).** `lvgl_init()` in `board_4_3b.c`
sets `.sw_rotate = true` and calls `lv_display_set_rotation(disp,
LV_DISPLAY_ROTATION_90)`; LVGL applies the inverse transform to GT911 touch
coordinates automatically, no touch-driver flags needed. The button grid
sizes itself off `lv_display_get_vertical_resolution()` (logical, i.e.
post-rotation) rather than `BOARD_LCD_V_RES` so it fills correctly regardless
of rotation — see `main/ui/ui.c` `build_screen()`. **Do not set
`.flags.full_refresh` together with `sw_rotate`**: in this esp_lvgl_port
version, `full_refresh` (like `direct_mode`) waits on `disp_ctx->trans_sem`,
which is only allocated when `avoid_tearing = true` — and `avoid_tearing`
can't be combined with `sw_rotate` on RGB panels (it hands LVGL the physical
PSRAM framebuffers, leaving no room for rotation). That combination asserts
on the very first flush (`assert failed: xQueueSemaphoreTake`, right after
"display up" in the boot log) — hit and fixed during the portrait-mode
bring-up; verified stable on hardware without it. Partial-render mode (the
default when both flags are unset) doesn't touch `trans_sem`, and `bb_mode`
already covers tear-free RGB output without `avoid_tearing`'s scheme.

**Tap-to-toggle command confirmation.** RV-C has no command-ack DGN, so a
tap sends the dimmer command once, then arms an ~800 ms LVGL timer
(`ui_dimmer_button.c`) waiting for the `DC_DIMMER_STATUS_3` that reflects the
new state; if it doesn't arrive in time the command is resent once (bounded
retry). **The button's visual state is still driven only by real status
frames** — the confirm timer never touches `ctx->on[]`/`ctx->levels[]`
itself, it only decides whether to resend. Don't reintroduce an optimistic
local flip on tap; that was tried and reverted because it breaks the
status-driven-UI invariant above (a panel could show a state that disagrees
with the real load if the resend also gets lost). Hold-to-dim uses continuous
`RAMP_UP`/`RAMP_DOWN` while held (not a stepped percentage cycle) — this
matches the standard RV-C dimmer pattern and how Firefly's own switches
behave; `LV_OBJ_FLAG_PRESS_LOCK` must stay enabled (LVGL's default — don't
remove it) or small finger drift cancels the long-press before it fires.

## Home dashboard + floor-plan screens (main_cabinet, #119, #121)

Screen 0 is a colourful
**home dashboard** (`PANEL_HAS_HOME_DASHBOARD`, `main/ui/ui_dashboard.c`):
tanks, battery ring + bank/shore/solar, climate zones, and `PANEL_BUTTONS[]` as
a row of colour tiles (MASTER + one nav tile per section). Every other screen
gets a status-bar **HOME** button. Screens: 0 home, 1 POWER, 2 TANKS, 3 SOLAR,
4 CLIMATE, 5 inside lights, 6 outside lights. Approved mockup:
`docs/mockups/main_cabinet_redesign.html` (layout drawn from photos of other
coaches and the 44W floor plan — keep its colour language if extending it).

- **Plan screens** (`PANEL_PLAN_SCREEN_COUNT`, `main/ui/ui_plan.c`) are pure
  panel data: `PANEL_PLAN_RECTS[]` (backdrop), `PANEL_PLAN_LIGHTS[]` (one
  `panel_btn_def_t` per load) and `PANEL_PLAN_ITEMS[]` (one widget per
  *fixture*, pointing at a light by index, with a shape: dot / bar / diamond /
  card). Every fixture is a normal `ui_dimmer_button`
  (`ui_dimmer_button_set_fixture()` restyles it), so tap, hold-to-ramp, the
  confirm/resend timer and the status-driven display are unchanged. Plan
  screens are appended to `s_screens[]`, so status sweeps reach them. Coordinates were
  converted from the mockup's SVG by a throwaway script; edit the header
  directly now.
- **Tanks screen** is `ui_tanks_build()`: per-tank colours, warn levels on GREY/BLACK, and
  the shared valve cards.
- ⚠️ **LVGL heap.** These screens peak at ~205 KiB (simulator, builtin
  allocator, 128 KiB + 192 KiB pools, flat across repeated navigation). The
  128 KiB internal pool alone hangs at boot. `board_lcd7b.c` adds a **192 KiB
  PSRAM pool** with `lv_mem_add_pool()` (`BOARD_LVGL_PSRAM_POOL_KB`,
  `components/board/CMakeLists.txt`); TLSF accepts it only because
  `CONFIG_LV_MEM_POOL_EXPAND_SIZE_KILOBYTES=192`
  (`panels/sdkconfig.main_cabinet.defaults`, and edited in place in
  `build_main_cabinet/sdkconfig`). A `_Static_assert` ties the two. Adding
  more plan fixtures: re-measure the same way (*Development notes & gotchas* below,
  simulator OOM recipe, plus an `lv_mem_add_pool()` after `lv_init()`).
- The simulator's `section:` tap only matches **clickable** parents now —
  the dashboard has card titles ("TANKS", "CLIMATE") identical to its tiles.

## All lights (#132)

**All lights = INSIDE lights, on every panel** (owner's decision 2026-12-19): MASTER and ALL LIGHTS on
`main_cabinet`, the lights tab on the 4.3" panels, and the *N on* count. The list is
`main/ui/coach_lights.c`; awnings, porch, under-slide, cargo, hitch/patio and motion are left out.

- `light_sweep_start()` in `ui.c` sends one explicit ON (100 %) or OFF every 100 ms, then one recheck
  pass. The direction comes from a fresh read; with no light heard yet it is OFF.
- **The factory LIGHT MASTER rocker's group frames are no longer sent.** They are documented in
  [docs/instance_map.yaml](docs/instance_map.yaml) → `light_master`. The encoder still passes
  `RVC_LEVEL_RESTORE` (251) unclamped, and `host_test/test_rvc.c` still checks both frames.

## Missing data (#133)

- `link_ok()` in `ui.c`: a wired panel needs the G6's frames (`0x8F`, 5 s); `bedroom_remote` needs anything
  from the gateway in 60 s. Lights then read "--" (`ui_dimmer_button_set_stale()`), never their last state.
- Header order: valve not closed, NO CONNECTION, tank ≥ 89 %, VALVE CTRL OFFLINE, tanks.
- `valve_seen_t` in `valve_tap.c`: `not_closed` latches until the valve is seen closed, through any silence.
  The gateway's "node lost" shows OFFLINE at once; a node never heard is NO STATUS.

## Bus recovery and quiet start (#134)

- `components/can_recovery` (pure C, host-tested): bus-off retries at 1, 2, 5, 10, 30 s, then every 60 s
  without end. Called at least once a second by both TX tasks. ⚠️ A quiet bus is never a fault.
- The gateway transmits nothing until it has heard the G6 (`gw_can.c` `enqueue()`), because the main
  switch powers everything at once.
- ⚠️ 32-bit milliseconds wrap after 49.7 days: compare `now - start < window`, never `now < deadline`.

## Panels & source-address allocation

`panels/REGISTRY.md` is the **canonical allocation record** for `PANEL_INDEX` and the
headless CAN nodes. Next free index: 7. Indices must stay below 15.
Source address = `0x80 + PANEL_INDEX` (`main/panel_config.h`); duplicates put
two nodes at the same CAN address and produce intermittent frame loss rather
than an obvious failure.

**Always resolve this before touching `panels/`:**

- **A — updating an existing panel** (buttons, labels, instances): edit that
  panel's header, **keep its `PANEL_INDEX`**, no registry change.
- **B — adding a new panel**: take *Next free index* from `REGISTRY.md`, copy
  `panels/TEMPLATE.h`, add a registry row, bump *Next free index*.

Validate either way with `python tools/check_panels.py` — it fails on
duplicate indices, headers missing from the registry, stale registry rows, and
a wrong *Next free index*. CI runs it on every push and derives its build
matrix from it, so a new panel gets build coverage automatically.

`panels/TEMPLATE.h` carries an `#error` guard so it can never be flashed as-is.

## Remote updates — reversed 2026-12-26: through the services hub (#140)

**Owner's decision 2026-12-26, replacing the one below:** firmware updates go through a new
node, the services hub (`hub/`), so the busy gateway is not involved. The laptop joins the
hub's own WPA2 network (`fireflyupdate`), which is **off by default**. It turns on in four
ways (2026-12-27): for 30 min after the hub powers up, `net on` over its USB cable, holding
the UPDATES chip beside the version on `main_cabinet`'s home screen (built 2027-01-01), and later the Android app (#142, stage 4). The cased board's buttons
cannot be reached. It goes off 15 min after the last upload or 60 min after it was turned on. Every image carries a manifest signed with the
network key, and each device checks it and the image's SHA-256 before switching; a new
image that does not confirm itself is rolled back. The coach's own Wi-Fi is never joined,
so the WPA3 problem below does not arise. The plan, staging and test plan are in #140; until
its steps land, devices are still USB-flashed.

### Earlier decision (2026-08-16, restated 2026-10-16): USB only — superseded

Wi-Fi OTA (issues #15–#18) was a **test**: a working Wi-Fi STA +
`esp_https_ota` transport (issue #16, PR #20) was built and bench-tested, then
removed. **Owner's decision, final (restated 2026-10-16): OTA is not being
pursued.** For the record, the test also found that the target network is
5G-only with WPA3 + PMF required, which the ESP32-S3's Wi-Fi radio (WPA2-only)
cannot associate to — auth fails with `reason=202` (AUTH_FAIL) despite strong
RSSI and correct credentials — so it could not have worked on this network
without weakening its security, which was never on the table.

**Decision: no networked update path at all.** Firmware updates are
USB-flashed only — see
[docs/FLASHING.md](docs/FLASHING.md). `components/ota_update/` (manifest
parser + transport), the OTA Kconfig menu, `PANEL_HAS_OTA` panel guards, the
dual-OTA partition layout, and bootloader rollback were all removed
accordingly; `partitions.csv` is back to a single `factory` app partition.
That decision was revisited with the owner on 2026-12-26 (above).

## Specialist agents

`gui-ux-expert` and `software-systems-architect` (`.claude/agents/`) are read-only reviewers.
Start them only when the owner asks, and follow [docs/SPECIALIST-REVIEWS.md](docs/SPECIALIST-REVIEWS.md):
separate analysis first, then exchange findings, then report agreement **and** remaining
disagreement. Their advice is not approval: nothing changes until the owner says so.

## Conventions / decisions

- ESP-IDF style C; 4-space indent; `s_` prefix for file-static state.
- Protocol logic stays ESP-free in `rvc_protocol` so it remains host-testable.
- New status DGNs get decoded in `twai_rx_task` and flow through the state
  manager — widgets never parse frames.
- Adding a panel = one header in `panels/` + a build flag. No C changes.
  Resolve the A/B question above first; procedure in
  [docs/FLASHING.md](docs/FLASHING.md#adding-a-new-panel).
- Licensed under the MIT License (Copyright (c) 2026 Garrett). Don't add
  code that can't be released that way — no vendored GPL sources, no
  proprietary vendor blobs.
- Decision log: this file, section above. Bench findings (verified pins,
  captured DGNs, instance corrections) should update the tables here and the
  matching TODO comments in code.
- **Development workflow (as of 2026-08-16):** every code change to this
  repo, any size, gets a GitHub issue first (`enhancement` label for new
  capability, `bug` for a defect), scoped to one reviewable piece of work
  — see the issues behind [docs/SPEC-panel-v2.md](docs/SPEC-panel-v2.md)
  or the MID COACH header/tank-wave rework (issues #8–#11, one branch,
  one PR) for examples. Work happens on a branch named/tagged to the
  issue number(s) (`feature/<issue#>[-<issue#>...]-<slug>`, e.g.
  `feature/8-11-tank-header-wave-ui`; multiple issues can share one
  branch when solved together). Implementation gets verified (host tests
  + simulator, build where applicable), **then the actual device is
  flashed and the user is asked to test on real hardware — do not claim
  a fix/feature works, or report success, until the user explicitly
  confirms it on hardware.** Only after that confirmation: commit, open
  a PR that references/closes its issue(s), get CI green, merge the PR
  to `main`, close the issue(s). No direct push to `main`.
  **Exceptions** (no issue/branch/PR/CI needed, safe to edit and commit
  — or just answer — directly): `.md` file updates (README, docs/*.md,
  etc.), memory-file updates (this file and `CLAUDE.local.md`), and
  general questions about the code that don't change anything.

## CI (`.github/workflows/build.yml`) — two lanes

- **Fast lane, always runs** (~20 s total): `lint` (ruff + cppcheck over
  **every** component), `panels` (`check_panels.py`, and it emits the build
  matrix), `host-tests` (15 pure-C suites under `-Werror`), and `secrets`.
- **Heavy lane, ~3–5 min per job**: the three panel builds, `gateway`
  and `valves`. Gated on the `changes` job, which skips them for a push that is
  **docs-only** (`*.md` / `docs/`) or a **merge commit** (its PR already
  built that tree). A **direct** push to `main` still builds — the workflow
  allows small corrections without a PR, and those have never been built.

**Why the builds are not redundant with your local ones**, before anyone
proposes deleting them: CI builds from a **fresh sdkconfig**, builds **all three**
panels and **both** headless projects. Local builds use each
panel's hand-edited `build_<panel>/sdkconfig` (with the real secrets) and
usually only the panel about to be flashed. A real CI failure once was a BLE-4.2
link error that was invisible locally *because* the local sdkconfig already had
the fix.

⚠️ **A green run on a docs-only push did NOT build the firmware.** Check
which jobs actually ran before treating green as "the code still compiles".
The `changes` job fails safe — a tag, a workflow edit, or an unusable diff
base all build everything — so the risk is misreading the result, not
missing a build.

Adding a component means adding it to the cppcheck list; adding a panel needs
no workflow change (the matrix comes from the registry).

## Repo hygiene — what belongs in git

Three separate ESP-IDF projects live beside the panel app and follow the same
rules: `gateway/` and `valves/`.

Committed: C/H sources, `CMakeLists.txt`, `idf_component.yml`,
`dependencies.lock` (pins component versions — do **not** delete it),
`sdkconfig.defaults`, `panels/sdkconfig.<panel>.defaults` (per-panel overlay,
layered on by the root `CMakeLists.txt`; hold no secrets — those go in
`secrets.local.defaults`), `secrets.example.defaults` (the template),
`partitions.csv`, `Kconfig.projbuild`, `panels/*.h`,
`panels/REGISTRY.md`, `tools/`, `.github/workflows/`, `.gitattributes`,
`LICENSE`, `sim/` **source**, docs and `docs/images/*.png`. The only permitted
IDE file is `.vscode/extensions.json` (recommends the ESP-IDF extension).

Never committed: `secrets.local.defaults` (any `*.local.defaults`), `build*/`, `managed_components/`, `sdkconfig` (generated from
defaults), `sim/third_party/` (SDL2), `sim/build*/`, any compiled artifact
(`*.exe/.o/.a/.bin/.elf`), IDE folders, toolchains. The `.gitignore` covers
these; verify a change with `git add -A --dry-run` before committing.

Machine-specific notes go in `CLAUDE.local.md` (gitignored), never in this
file.

⚠️ `components/board_4_3b` was renamed to **`components/board`** (holding
both boards) and the CH422G driver split out into `components/ch422g`. Both
are committed sources like any other component.

## Development notes & gotchas

Hard-won during setup — check here before re-debugging:

- **PowerShell does not expand `$var` in arguments starting with `-`.**
  `cmake -DPANEL=$Panel` passes the literal string `$Panel`. Quote the whole
  argument: `cmake "-DPANEL=$Panel"`. This silently produced a "panel not
  found" error deep in a rebuild, not at configure time.
- **Windows PowerShell 5.1 refuses to source `export.ps1`** ("not digitally
  signed", `UnauthorizedAccess`) — its default execution policy blocks
  unsigned scripts. PowerShell 7 (`pwsh`) runs it fine, which is why this
  only shows up when a command is run by hand in a 5.1 window. Either use
  `pwsh`, or `Set-ExecutionPolicy -Scope Process -Bypass` in that window
  only (session-scoped, reverts on close — don't loosen CurrentUser or
  LocalMachine for this).
- **`. C:\esp\esp-idf\export.ps1` is per-shell.** Any script that calls
  `idf.py`, `cmake`, or `ninja` must source it first (or check
  `Get-Command cmake` and source on demand, as `sim/build.ps1` does).
- **Suppressing script output hides real failures.** Piping cmake through
  `Select-Object -Last N` swallowed a configure error and surfaced it later as
  a confusing ninja failure. Check `$LASTEXITCODE` after each step.
- **The GT911 config macro is `ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG()`** — with
  `I2C` in the name. `ESP_LCD_TOUCH_IO_GT911_CONFIG()` does not exist and
  fails as "invalid initializer". Backup address constant is
  `ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP` (0x14).
- **LVGL's default 64 KB internal heap is too small for `lv_snapshot_take()`**
  on an 800×480 screen. The simulator's `lv_conf.h` sets
  `LV_USE_STDLIB_MALLOC = LV_STDLIB_CLIB`; the firmware keeps LVGL's allocator.
- ⚠️ **That same 64 KB pool is a hard ceiling on how much UI a panel can
  carry, and overrunning it does not fail cleanly** (2026-08-28).
  `LV_MEM_POOL_EXPAND_SIZE` is 0, so the pool cannot grow; when it fills,
  LVGL's renderer spins on the failed allocation. `main_cabinet`'s four
  screens needed 78 KB to build the UI and peaked at 88 KB rendering — it
  booted anyway (much of the cost is lazy, incurred as each screen is first
  drawn) and then wedged after ~7 screen changes.
  **It presented as three unrelated faults**: `esp_lvgl_port` holds its lock
  across all of `lv_timer_handler()`, so the stuck renderer also blocked the
  ESP-NOW rx task and blanked the battery/shore readouts, while the task
  watchdog only reported `taskLVGL` pegging CPU 1. If a panel ever freezes
  needing a manual reboot, suspect this first.
  `sdkconfig.defaults` now sets `CONFIG_LV_MEM_SIZE_KILOBYTES=128`.
  ⚠️ **IDF applies `sdkconfig.defaults` only when an `sdkconfig` does not yet
  exist**, so every existing `build_<panel>/sdkconfig` must be edited **in
  place** as well as the defaults (or regenerated: secrets come back from
  `secrets.local.defaults`). Per-device budgets:
  [docs/SYSTEM.md](docs/SYSTEM.md) → *Memory budget*.
- ⚠️ **The simulator cannot reproduce that class of bug by default**, because
  its allocator is unbounded CLIB. To reproduce one, temporarily set
  `sim/lv_conf.h` to `LV_STDLIB_BUILTIN` with a matching `LV_MEM_SIZE` plus
  `LV_USE_LOG 1` / `LV_LOG_PRINTF 1`, and replay the steps with
  `--shot out.bmp "section:A,B,C,..."` — the comma-separated form is a tap
  **sequence**, which is what reproduces a cumulative failure. Failure shows
  as `lv_realloc: couldn't reallocate memory` then a hang. A
  `lv_mem_monitor()` print per tap separates a leak (growing `used`) from a
  too-large baseline (flat `used`). Revert both files afterwards — they are
  committed sources, not scratch.
- **The simulator needs `managed_components/` populated**, so run one
  `idf.py build` on a fresh clone before building `sim/`.
- Long ESP-IDF operations (clone, `install.ps1`, first build) take many
  minutes — run them in the background rather than blocking on a timeout.
- **Capturing a serial log can reset the board.** Opening a PowerShell
  `SerialPort` with DTR/RTS at their defaults toggles the reset lines and can
  drop an S3 into ROM download mode. Set `DtrEnable=$false; RtsEnable=$false`
  before `Open()`, and for a clean reset hold DTR low and pulse RTS once.
  Start the capture **before** asking someone to touch hardware, make it long
  (5+ minutes — people take two to start), and have them name each wire they
  touch: the log only shows pin numbers.
- This `esptool` takes underscore subcommands (`read_mac`, `chip_id`,
  `flash_id`), not hyphenated ones.

Hard-won during the 7B migration (2026-09-05, `main_cabinet` on COM21,
issue #66). The best 7B reference by far is
`github.com/xtux77/waveshare-esp32s3-lcd7b-esphome` (`docs/hardware.md` +
`panel.yaml`) — bench-verified, and it names every trap the vendor wiki
hides. Several things bit, in order:

- ⚠️ **The 7B's IO expander is NOT a CH422G**, despite the wiki calling the
  whole family "CH422G". First flash aborted in `board_display_init` →
  `ch422g_init` (NACK on the CH422G's 0x38). An I2C scan showed only 0x24
  and the GT911 at 0x5D. The 7B has Waveshare's register-addressed
  "IO_EXTENSION" (2-byte `{reg,val}` to 0x24, and a real backlight PWM the
  CH422G lacks). Fix: `components/ws_io_expander`, used by `board_lcd7b.c`
  in place of `components/ch422g`. **Scan the bus on any new board in this
  family — don't trust the wiki or a web-search summary.**
- ⚠️ **The IO_EXTENSION (a CH32V003 running Waveshare firmware) does NOT
  durably hold its MODE/direction register, and it swallows the first
  OUTPUT-register write after any MODE write** (issue #73, cost a full
  debugging session). This kept the 7B's CAN bus dead: `MODE=0xFF` set at
  boot was gone by `board_twai_init()` time, so EXIO5 (the USB/CAN mux
  select) had reverted to an input and stayed at 0 = USB. `board_twai_init()`
  now re-asserts `MODE=0xFF`, writes the mux level **twice**, and reads EXIO5
  back to confirm. Any EXIO written late in boot needs the same. Display /
  touch / backlight escape it only because those writes land right after
  init. `ws_io_expander_write_mode()` / `_read_io()` exist for this. Our
  driver is byte-identical to Waveshare's `04_CAN` example and ESPHome's
  `waveshare_io_ch32v003` — the bug is the chip. The 7B's DIP switch is
  RS485/CAN **termination** only (leave OFF — Firefly manual, bus already
  terminated).
- ⚠️ **The 7B has a SECOND panel-enable pin: EXIO6 = LCD_VDD_EN** (VCOM
  supply), which the non-B lacks. Second flash: firmware booted clean but
  **screen stayed black with the backlight lit**. It must be driven HIGH
  before the RGB panel comes up. `board_display_init` now does this.
- ⚠️ **The RGB timings from the NicoEFI "7B demo" repo are wrong** — that
  fork still carries 800x480 porch values. The panel is the same as
  ESPHome's WAVESHARE-5-1024X600: hsync pw/bp/fp = 30/145/170, vsync
  2/23/12, pclk inverted.
- ⚠️ **RGB buffer mode + pixel clock took real bench iteration.** Every
  scheme from partial + bounce up through `avoid_tearing` +
  `direct_mode` flickered on the 1024x600 panel — `direct_mode` kept static
  content solid but every widget that redrew (1 Hz readouts, the tank-wave
  animation) blinked, because the two alternating buffers briefly disagree
  in the redrawn region. **What works: `avoid_tearing` + `full_refresh`**
  (whole frame re-rendered every refresh, buffers never disagree) **at 21
  MHz pclk** (higher clocks + full_refresh = the render can't stay ahead of
  the scanout → whole-panel shake). `CONFIG_LCD_RGB_RESTART_IN_VSYNC=y` made
  it *worse* (visible horizontal wobble) — left off. Bigger CPU caches
  (`DATA_CACHE_64KB`) to buy PSRAM bandwidth **blew the internal-RAM budget**
  → WiFi malloc failure → boot loop; do not. 21 MHz ≈ 24 Hz refresh, which
  is fine for this UI.
- ⚠️ **The tank-wave animation is OFF on the 7B** (`UI_TANK_WAVE_ANIMATE 0`).
  Its ~100 ms self-redraws each force a full-frame render+swap under
  `full_refresh`, and three of them occasionally overran a frame → a
  periodic full-screen blink on the TANK screen only. The static water
  shape stays; only the motion is gone.
- `avoid_tearing` hands the RGB panel's two framebuffers to LVGL as its draw
  buffers, so NO separate LVGL draw buffers are allocated — PSRAM free after
  display init is ~4.75 MiB (vs ~2.16 with the partial-render path).
- Backlight EXIO2 also gates the panel's DISP line, so `board_backlight_set_
  percent(0)` on the 7B standbys the panel (xtux77 trap #5); the UI's black
  idle overlay covers it, but re-verify the 300 s idle-off stage on hardware.

Hard-won during first hardware bring-up (2026-08-05, bench board = plain
ESP32-S3-Touch-LCD-4.3, **not** the B):

- **`direct_mode = true` is mandatory with `avoid_tearing`** in the
  esp_lvgl_port display config (`board_4_3b.c`). Without it LVGL runs in
  partial mode and each swap can present a framebuffer holding only the last
  dirty region — on hardware: UI alternating with a full white frame at the
  cadence of the 500 ms CAN-health timer, garbling on touch. The steady blink
  *rate matching an LVGL timer* is the signature.
- **Never use the RESET button while a serial port is open** — the chip lands
  in ROM download mode (`boot:0x0 DOWNLOAD`) every time, both DTR polarities,
  app running or idle. Recovery/boot = power cycle (which has worked every
  time) or esptool's own reset during a flash. Manual download-mode entry:
  hold BOOT, tap RESET, release BOOT.
- **Undersized 5 V supply mimics firmware bugs.** The plain 4.3 is spec'd
  5 V / 450 mA via USB-C only. On a weak port/dock: dim backlight, white
  flashes under load, USB "device descriptor request failed", chip that won't
  enumerate. Bench with a 2 A wall charger in the USB port + UART cable
  (direct to PC, not a dock) for logs/flash.
- **The plain 4.3 variant has no wide DC input.** Its `- +` HY2.0 connector is
  the 3.7 V lithium **battery** header (CS8501 charger) — 12 V there destroys
  the board. Only the 4.3B takes 7–36 V. Check the variant before wiring
  bench power.
- **Console capture:** app logs go to UART0 (the `UART` USB-C port, CH343).
  The `USB` port (native USB-Serial-JTAG) drops and re-enumerates on every
  reboot and misses early boot — prefer the UART port for bring-up logging.
- **SpotPear docs for the plain 4.3 map CAN to GPIO 19/20 and RS-485 to
  GPIO 15/16**, the other way round from the 4.3B. On the 4.3B, CAN on 15/16 is
  confirmed on the coach.

Hard-won during battery-status BLE bring-up (2026-08-19/20). These apply to whichever node
runs the BLE clients, today the gateway:

- **Regenerating `sdkconfig` wipes anything not in `sdkconfig.defaults`.**
  Since #148 the secrets come back from `secrets.local.defaults`; this was
  the history behind that. Deleting
  the root `sdkconfig` (or a per-panel `build_<panel>/sdkconfig`) to pick up
  a `sdkconfig.defaults` change — done here to switch the BLE host stack —
  silently reset a radio setting on `bedroom_remote` and broke its
  link with no error on either side. If you must
  regenerate a panel's sdkconfig, re-apply every real MAC/key by hand
  afterward (`idf.py -p COMx read-mac` to recover a board's own address if
  it isn't recorded anywhere) — don't assume Kconfig values survive.
- **`esp_ble_gattc_open()` requires `BT_BLE_42_FEATURES_SUPPORTED`, which is
  off by default on ESP32-S3** (`BT_BLE_50_FEATURES_SUPPORTED` is the
  default host-stack choice instead) — linking against it fails with
  `undefined reference to esp_ble_gattc_open`. Use
  `esp_ble_gattc_enh_open()` with an `esp_ble_gatt_creat_conn_params_t`
  instead (see `jbd_bms_client.c`'s `try_connect()`), the BLE 5.0-
  compatible direct-connect path.
- **Bluedroid delivers `ESP_GATTC_CONNECT_EVT`/`OPEN_EVT`/`DISCONNECT_EVT`
  to every registered GATTC app, not just the one that initiated the
  connection** ("virtual connection" — documented Bluedroid behavior, hit
  here with 3 independent battery apps). Without checking
  `p->connect.remote_bda` (etc.) against the specific slot's own intended
  address, batteries 2 and 3 silently "accepted" battery 1's connection
  the moment it came up, got stuck in `SLOT_CONNECTING` forever (no real
  connection behind it, so discovery never progressed), and — combined
  with the one-connect-attempt-at-a-time serialization
  `jbd_bms_client.c`'s `jbd_bms_task` needs (the BLE controller can only
  have one LE connection attempt in flight; starting a second before the
  first resolves fails outright with `L2CAP - LE - cannot start new
  connection`) — permanently starved every battery after the first from
  ever getting a real connection attempt. Fix: every GATTC event handler
  in `on_gattc_event()` first checks the event's `remote_bda` against
  `slot->bda` and ignores the event entirely if they don't match.
