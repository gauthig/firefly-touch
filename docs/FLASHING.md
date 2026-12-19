# Flashing guide — which firmware goes on which panel

Every panel runs the **same codebase**. What makes a board "the mid coach
panel" is a single build-time parameter, `PANEL`, which selects a header from
`panels/`. That header decides the panel's on-screen name, its button grid and
RV-C instances, and its **RV-C source address** (a unique bus identity).

> ⚠️ **Read before flashing a board that will be connected to the coach.**
> The TWAI (CAN) TX/RX GPIO pins in `components/board_4_3b/include/board_4_3b.h`
> are **unverified** against the Waveshare 4.3B schematic. Verify them, and
> sniff the bus to confirm no source-address collision, before connecting a
> panel to a live RV-C bus.

## Device identity

**[`panels/REGISTRY.md`](../panels/REGISTRY.md) is the canonical list** of
every panel, its `PANEL_INDEX`, and its RV-C source address. It is not
duplicated here so the two can't drift apart.

The two **headless** nodes — the basement BLE proxy and the planned valve
controller — are not panels and have no index or source address. They are
separate ESP-IDF projects with their own sections below.

The build directory convention is `build_<PANEL>` — one per panel, so the
cached `PANEL` value can never be mismatched.

To see the current allocation at a glance:

```powershell
python tools/check_panels.py
```

```
  mid_coach        index 0   source addr 0x80   board 4_3b   "MID COACH"
  bedroom_remote   index 2   source addr 0x82†  board 4_3b   "BED REMOTE"
  main_cabinet     index 3   source addr 0x83   board lcd7b  "MAIN CABINET"
  hvac_panel       index 4   source addr 0x84†  board 4_3b   "HVAC"
  next free        index 5   source addr 0x85
```

⚠️ **The Board column is not cosmetic.** `4_3b` is the Waveshare 4.3B;
`lcd7b` is the 7B (1024×600), `lcd7` its 800×480 non-B predecessor (still in
the tree, no panel uses it). They put CAN on different pins from the 4.3B,
and a mismatch fails silently — the panel boots, lights up, and never sees
the bus. `BOARD` is
derived from `PANEL` by a mapping in the root `CMakeLists.txt`, so there is
no `-DBOARD=` to pass or forget; `tools/check_panels.py` checks that mapping
against the registry.

† `bedroom_remote` and `hvac_panel` have no CAN wiring (`PANEL_HAS_CAN 0`)
and never transmit on the bus — `bedroom_remote` relays button taps to
`mid_coach` over ESP-NOW (*ESP-NOW remote panel* below); `hvac_panel` holds
the EasyTouch thermostat BLE link and is the coach's thermostat bridge (see
[EASYTOUCH-THERMOSTAT.md](EASYTOUCH-THERMOSTAT.md)). Their indices are still
allocated here because the index doubles as the ESP-NOW node identity.

The source address is derived as `0x80 + PANEL_INDEX` in
`main/panel_config.h`. **Two panels must never share an index** — duplicate
source addresses on a CAN bus cause arbitration faults that show up as
intermittent dropped frames, not an obvious failure. CI runs the check above
on every push and fails on collisions.

## Firmware version

Every display panel shows its firmware version in the **status bar**, between
the panel name and the right-hand readout — e.g. `MID COACH   v1.00   Grey-Black OK`.
It is also on the first line of the boot log. Scheme (`main/firefly_version.h`):

- **MAJOR** is global — bump it for anything that must, or should, reach
  *every* device. A major bump makes every row in the table below stale.
- **MINOR** is per panel (`PANEL_VERSION_MINOR` in `panels/<name>.h`) — bump
  it for a fix that touches only that panel. **Devices are expected to sit on
  different minors.** That is the design, not drift.

## Current flash status

**`mid_coach` (v1.03), `bedroom_remote` (v1.02) and `main_cabinet` (v1.02)
moved to the gateway on 2026-12-18 (#115, #117).** `hvac_panel`
and the basement proxy are unplugged: the gateway holds all six BLE links (epic #98).

**Read this table to decide what to reflash**: if *Last validated* is behind
*Recommended*, that device is due. *Recommended* is what `main` builds today
(`FIREFLY_VERSION_MAJOR` . that panel's `PANEL_VERSION_MINOR`). Serial ports
and MACs are machine-specific — see *Local machine setup* below.

| Device | Board | Last validated | Recommended | Notes |
|---|---|---|---|---|
| `mid_coach` ("MID COACH") | 4.3B | **v1.03** (2026-12-18) | **v1.03** | ✅ up to date (#115). Battery / shore / solar now read from the gateway's DGNs on CAN; coach-verified, valves unchanged. Still the valve node's ESP-NOW peer until step E. USB-JTAG port, no console: boot confirmed via the gateway's counters. Lights / tanks+valves / battery+solar / shore |
| `hvac_panel` ("HVAC") | 4.3B | **v1.00** (2026-09-07) | **v1.00** | ⏸ unplugged since #98 step 2c: the gateway holds the thermostat link. Retired in step E |
| `main_cabinet` ("MAIN CABINET") | 7B `lcd7b` | **v1.02** (2026-12-18) | **v1.02** | ✅ up to date (#119). Home dashboard, floor-plan inside lights, outside lights, coloured tanks. 20 s boot clean, `LVGL heap: +192 KiB pool in PSRAM`, CAN heard on boot, ~158 KB internal heap free. Coach-verified. CAN-only since v1.01. Flash via the CH343 **UART** port (Windows may give it a number that clashes with a virtual port) |
| `bedroom_remote` ("BED REMOTE") | 4.3B | **v1.02** (2026-12-18) | **v1.02** | ✅ up to date (#115). Signed ESP-NOW only, bridged by the gateway; needs the local network key in its sdkconfig. Lights, thermostat (resend until confirmed, ALL COOL/AQUA/OFF row) and every readout coach-verified. Lights / battery+solar / shore / thermostat |
| Stool-room gateway | S3-RS485-CAN | **v1.2** (2026-12-18) | **v1.2** | Separate project (`gateway/`), own version (`GW_FW_*` in `gw_publish.h`). Six BLE links, CAN at `0x85`, signed ESP-NOW. v1.2 broadcasts thermostat zones right after each read |
| Basement BLE proxy | classic ESP32 | *unversioned* | *unversioned* | ⏸ unplugged since #98 step 2c: its links moved to the gateway. Separate project (`proxy/`), not on this scheme |
| Dump-valve node | S3-ETH-8DI-8RO | *unversioned* | *unversioned* | Separate project (`valves/`). Sensor build flashed 2026-10-16: both sense circuits verified on the real valves, boot clean. Panel control merged in PR #79 |

## Local machine setup

⚠️ **Real MAC addresses, ESP-NOW keys and account passwords are never
committed.** They live in two gitignored places:

1. **`build_<panel>/sdkconfig`** — the values the firmware is actually built
   with (peer MACs, PMK/LMK, `FIREFLY_EASYTOUCH_PASSWORD`, battery MACs).
   Edit these **in place**; regenerating one silently resets every secret to
   its placeholder and the link breaks with no error on either side.
2. **`DEVICES.local.md`** at the repo root — the human-readable registry of
   which physical board is which.

A fresh clone has neither. Recreate `DEVICES.local.md` with a section per
device holding:

- **name / on-screen name**, board type, serial port
- **MAC** — read it off the hardware: `esptool.py --port COMx read_mac`
- **RV-C source address** (`0x80 + PANEL_INDEX`) and role
- **ESP-NOW config** actually set in that panel's `sdkconfig`: peer MACs,
  channel, PMK/LMK
- **secrets** that panel needs (e.g. the Micro-Air account password)
- **version flashed** and the date it was validated
- **memory footprint** from the boot log (see the checklist below)
- **feature/menu inventory** — which screens and buttons that unit carries
- BLE peripheral addresses the node talks to

Then set each panel's `sdkconfig` values with
`idf.py -B build_<panel> -DPANEL=<panel> -D SDKCONFIG=build_<panel>/sdkconfig menuconfig`.

Until it is populated, ESP-NOW peers sit at the `AA:BB:CC:DD:EE:FF`
placeholder — which `configured_mac()` rejects, so the link simply never
comes up (by design, rather than talking to a stranger).

### The ESP-NOW network key — set your own, never commit it

Signed ESP-NOW frames (epic #98, `components/espnow_auth`) are authorised by
**one network key shared by every node of a coach**: the gateway, every
panel and the valve node. A node acts on any frame whose signature checks
out under that key, from any sender. That is what lets a new panel join
without the others being told about it, and it is also what keeps a
neighbouring rig running this same code from switching your lights.

⚠️ **The committed default (`TEST-ONLY-…`) is public and protects nothing.**
It exists so a fresh clone builds. A node running on it logs a red
`PUBLIC TEST key` warning every minute. **Anyone who uses this code must
generate their own key and set it locally**:

1. Generate 32 random bytes as 64 hex characters, once per coach:
   `python -c "import secrets; print(secrets.token_hex(32))"`
2. Record it in `DEVICES.local.md`.
3. Set it **in place** in each device's local sdkconfig
   (`gateway/sdkconfig`, `build_<panel>/sdkconfig`, `valves/sdkconfig`),
   either through menuconfig (*ESP-NOW → Network key*) or by editing the line
   `CONFIG_FIREFLY_ESPNOW_NET_KEY="..."`.
4. Rebuild and reflash. Every node must carry the **same** key; a node on a
   different one is silently ignored by the rest (its frames fail the check,
   and the gateway report's `bad-tag` counter rises).

Never put the key in `sdkconfig.defaults`, a `panels/sdkconfig.<panel>.defaults`
overlay, a doc or a commit message. CI's *No credentials in tracked files*
job fails on any tracked `NET_KEY` value other than the test default.

A string that is not exactly 64 hex characters is hashed into a key, so a
passphrase also works, but a generated key is stronger.

## Every time a device is connected — checklist

Run this whenever a board is plugged in to flash, test or monitor. It is what
keeps the table above and `docs/SYSTEM.md`'s memory tables honest.

1. **Identify the port** (Step 2 below) and confirm which device it is.
2. **Capture the MAC** — `esptool.py --port COMx read_mac` — and record it
   against the device name in `DEVICES.local.md`. Confirm it matches; a
   changed MAC means the board was swapped and every peer that points at it
   needs updating.
3. **Flash**, keeping the explicit `-DSDKCONFIG=build_<panel>/sdkconfig` for
   any panel that has secrets.
4. **Listen to the log for 15 seconds** and confirm it comes up: the version
   line, `display up`, `UI ready`, the bus/link lines, and **no** `E (`,
   abort, panic or `stack overflow`. A flash that is not watched boot is not
   a flash that worked — this is how the #73 CAN fault and the boot loop from
   a bad valve MAC were both caught.
5. **Capture the free flash** the flash step itself prints —
   `firefly_touch.bin binary size 0x… bytes. Smallest app partition is
   0x400000 bytes. 0x… bytes (NN%) free.` — into `DEVICES.local.md` and
   [SYSTEM.md](SYSTEM.md) → *Flash — application image vs. partition*. This
   is the number that says how much room a panel has left to grow.
6. **Capture the free RAM** from the boot log —
   `heap free after display init: internal … PSRAM …`, the `heap_init`
   regions, and the LVGL pool size — into `DEVICES.local.md` and
   [SYSTEM.md](SYSTEM.md) → *RAM — free at boot*. RAM, not flash, is the
   constraint that has actually bitten (see *LVGL heap* there).
7. **Capture the feature inventory** — which screens/menus that unit now
   carries — into `DEVICES.local.md`, and update [SYSTEM.md](SYSTEM.md)'s
   architecture diagram and device table if it changed.
8. **Update the version table** above: set *Last validated* for that device
   to the version just flashed and confirmed.

## Step 1 — Set up the environment

Once per terminal session:

```powershell
. C:\esp\esp-idf\export.ps1
```

## Step 2 — Identify the target board's serial port

Plug in **one** board at a time over USB-C and find its port:

```powershell
Get-CimInstance Win32_PnPEntity | Where-Object { $_.Name -match 'COM\d+' } | Select-Object Name
```

On Linux/macOS the device is typically `/dev/ttyACM0` or `/dev/cu.usbmodem*`.

Because all boards are physically identical, **label each panel's enclosure**
with its `PANEL` name as soon as it is flashed. There is no way to tell them
apart by looking at the hardware.

## Step 3 — Build and flash the correct panel

### Mid coach panel

```powershell
idf.py -B build_mid_coach -DPANEL=mid_coach -p COM5 flash monitor
```

### Bedroom remote panel (no CAN — see *ESP-NOW remote panel* below)

```powershell
idf.py -B build_bedroom_remote -DPANEL=bedroom_remote -p COM5 flash monitor
```

### HVAC panel (EasyTouch thermostat — no CAN)

```powershell
idf.py -B build_hvac_panel -DPANEL=hvac_panel "-DSDKCONFIG=build_hvac_panel/sdkconfig" -p COM5 flash monitor
```

⚠️ **Always keep the explicit `-DSDKCONFIG=`.** `build_hvac_panel/sdkconfig`
carries the Micro-Air account password (`CONFIG_FIREFLY_EASYTOUCH_PASSWORD`),
the zone names, and the ESP-NOW `RX_PEER_MAC_1/_2` (the panels it accepts
thermostat commands from). It also inherits `panels/sdkconfig.hvac_panel.defaults`
(committed, no secrets) which forces the BLE 4.2 host stack and the
Bluedroid + Wi-Fi + LVGL RAM trims — a fresh build dir picks those up
automatically, but never regenerate this file, and set the password by hand
(`idf.py menuconfig`) before the first flash. Flash and monitor over the
CH343 **UART** port. Full design + protocol: [EASYTOUCH-THERMOSTAT.md](EASYTOUCH-THERMOSTAT.md).

### Main cabinet panel (Waveshare 7B, 1024×600 landscape)

```powershell
idf.py -B build_main_cabinet -DPANEL=main_cabinet "-DSDKCONFIG=build_main_cabinet/sdkconfig" -p COM21 flash monitor
```

⚠️ **Flash and monitor this one over its UART port** (the CH343 bridge, e.g.
`USB-Enhanced-SERIAL CH343 (COM21)`), not its native USB port. On this board
CAN shares GPIO19/20 with USB D-/D+, and the firmware raises CH422G EXIO5 to
route them to the transceiver — which disables native USB the moment
`board_twai_init()` runs. It is not a brick risk (ROM download mode runs
before the app), but a native-USB session goes dead a second into boot.

The 7B matches the non-B 7" for the CAN pins and GT911 touch, but differs in
geometry (1024×600), pixel clock (21 MHz — the 7B panel's nominal is 30,
but the `avoid_tearing` + `full_refresh` buffer scheme here needs it lower),
the RGB porches, the IO expander
(register-addressed "IO_EXTENSION" at 0x24, not a CH422G —
`components/ws_io_expander`), **and it has an extra panel-enable pin**
(EXIO6 = LCD_VDD_EN — without it the panel stays black with the backlight
lit). All handled in `components/board/board_lcd7b.{c,h}`; the traps are
catalogued by `github.com/xtux77/waveshare-esp32s3-lcd7b-esphome`. Its `build_main_cabinet/sdkconfig` carries
no secrets (telemetry ESP-NOW role, placeholder peer/battery MACs), but it
does need `CONFIG_LV_FONT_MONTSERRAT_32=y` for the larger UI, so keep the
explicit `-DSDKCONFIG=` on every `idf.py` call rather than letting a
regenerate drop it.

A correct boot (COM21 / the CH343 **UART** port — the native USB port dies
once CAN inits, and it is *also* physically a different jack: use the one
labelled UART):

```
I (...) esp_psram: Found 8MB PSRAM device
I (...) ws_io_expander: IO_EXTENSION @0x24 initialized (outputs, all low)
I (...) GT911: TouchPad_ID:0x39,0x31,0x31           (="911", default addr 0x5D)
I (...) board_lcd7b: heap free after display init: internal 125803 B, PSRAM 4752576 B
I (...) board_lcd7b: display up: 1024x600 RGB565 landscape, GT911 touch, LVGL on core 1
I (...) ui: UI ready: MAIN CABINET (12 buttons, +2 on screen 2)
I (...) main: RV-C source addr 0x83
W (...) board_lcd7b: EXIO5 -> CAN: native USB port is now disabled, use UART
I (...) board_lcd7b: USB/CAN mux OK: EXIO5=1 (CAN)
I (...) board_lcd7b: TWAI up at 250 kbps on TX=20 RX=19
I (...) board_lcd7b: CAN after 1 s: heard=N ...   (N>0 on the coach; 0 on the bench)
I (...) espnow_link: ESP-NOW up (telemetry), broadcast only, channel 1
```

⚠️ **`USB/CAN mux OK: EXIO5=1` must appear.** The 7B's CH32V003 IO_EXTENSION
does not durably hold its direction register and swallows the first output
write after a mode write, so `board_twai_init()` re-asserts the mode and
writes the USB/CAN select twice, then reads it back. If the log instead says
`USB/CAN mux did NOT switch`, CAN is dead — the expander isn't taking the
write. The 7B's on-board DIP switch is CAN/RS485 **termination** only; leave
it OFF, the coach bus is already terminated at the ends.

Bench-verified 2026-09-05, CAN + all functions coach-verified 2026-09-07.
The 7B's display bring-up needed three fixes the non-B did not —
a different IO-expander driver, the extra `EXIO6 = LCD_VDD_EN` pin, and an
`avoid_tearing`+`full_refresh` RGB buffer scheme at 21 MHz. Details in
`CLAUDE.md` → *Hard-won during the 7B migration*.

The ESP-NOW line matters: this panel is CAN-connected but still listens to
the broadcast channel, because the battery packs and the Power Watchdog are
on BLE links held by the basement proxy. It has no unicast peer and no keys
— `FIREFLY_ESPNOW_PEER_MAC` is unused here and can stay at its
placeholder. `FIREFLY_ESPNOW_CHANNEL` **must** match every other node
(default 1).

Replace `COM5` with the port from step 2. Keep the `-B <dir>` and `-DPANEL=`
arguments **together and consistent** — `PANEL` is cached in the build
directory, so mixing them up silently reflashes the wrong panel. Using one
build directory per panel (as above) prevents this.

If you must reuse a build directory for a different panel, clean it first:

```powershell
idf.py -B build_mid_coach fullclean
```

## Step 4 — Verify the board got the right firmware

Watch the boot log (`idf.py monitor`, exit with `Ctrl+]`). The panel announces
its identity in the first lines:

```
I (312) main: firefly-touch panel 'MID COACH' (index 0)
I (534) board_4_3b: display up: 800x480 RGB565, GT911 touch, LVGL on core 1
I (536) main: RV-C source addr 0x80
I (541) board_4_3b: TWAI up at 250 kbps on TX=15 RX=16 (TODO: pins unverified...)
I (549) twai_tasks: RX/TX tasks running on core 0, source addr 0x80
I (551) espnow_link: ESP-NOW link up (bridge), peer XX:XX:XX:XX:XX:XX, channel 1
```

The `espnow_link` line appears on `mid_coach` (the bridge), on
`bedroom_remote`, and (telemetry-only) on `main_cabinet` and `hvac_panel`.
A pure CAN-only panel with no ESP-NOW role would not print it.

The panel name is also shown in the top-left of the status bar on screen — the
quickest way to confirm a mounted panel without a serial cable.

## ESP-NOW remote panel

`bedroom_remote` has no CAN wiring at all — it relays button taps to
`mid_coach` (its "bridge") over ESP-NOW, and `mid_coach` relays real
`DC_DIMMER_STATUS_3` changes back to it. See `CLAUDE.md` → *ESP-NOW
remote-panel bridge* and `components/espnow_link/` for the design. v1 is a
single fixed peer pair, configured entirely through Kconfig — no runtime
pairing.

**Naming convention:** any panel whose `PANEL` value ends in `_remote` is an
ESP-NOW device (no RV-C CAN wiring) that reports to the Mid Coach bridge.
Panels without `_remote` in the name are hardwired to the RV-C CAN bus.
`mid_coach` is the ESP-NOW router/bridge between the RV-C bus and all
remotes.

> ⚠️ **`sdkconfig` is shared at the repo root across every `-B build_<panel>`
> directory** — only `PANEL` (the C source selection) is cached per build
> dir; Kconfig settings are not. Since the peer MAC/PMK/LMK below must
> differ between `mid_coach` and `bedroom_remote`, **give each build
> its own sdkconfig file** with `-D SDKCONFIG=build_<panel>/sdkconfig` on
> every `idf.py` invocation for these two panels (configure, menuconfig,
> build, flash — all of it). Skipping this on even one command silently
> edits the shared root `sdkconfig` and the other panel's next build picks
> up whatever was last written there. A CAN-only panel that never touches
> ESP-NOW Kconfig doesn't need this.

**Before flashing either side:**

1. Read each board's factory MAC address (needs a build directory that
   already exists, e.g. after step 1's environment setup):

```powershell
idf.py -p COM5 read-mac
```

2. Give each panel its own sdkconfig, then configure the peer relationship —
   each panel's Kconfig points at the *other* panel's MAC:

```powershell
idf.py -B build_mid_coach -DPANEL=mid_coach -D SDKCONFIG=build_mid_coach/sdkconfig menuconfig
idf.py -B build_bedroom_remote -DPANEL=bedroom_remote -D SDKCONFIG=build_bedroom_remote/sdkconfig menuconfig
```

Navigate to *Firefly Touch Panel* → *ESP-NOW remote-panel link* on each and
set:

| Setting | On `mid_coach` | On `bedroom_remote` |
|---|---|---|
| `FIREFLY_ESPNOW_PEER_MAC` | `bedroom_remote`'s MAC | `mid_coach`'s MAC |
| `FIREFLY_ESPNOW_CHANNEL` | same value on both | same value on both |
| `FIREFLY_ESPNOW_PMK` | same value on both | same value on both |
| `FIREFLY_ESPNOW_LMK` | same value on both | same value on both |

**Change `FIREFLY_ESPNOW_PMK`/`FIREFLY_ESPNOW_LMK` from the placeholder
defaults before deploying** — these frames actuate real loads and ESP-NOW's
encryption is only as good as the key. Both are truncated/zero-padded to 16
bytes; keep them at 16 ASCII characters.

2b. **No panel connects to the batteries** — the basement proxy does, and
broadcasts the readings (see *Basement BLE proxy* below, and `CLAUDE.md` →
*Battery monitor*). `bedroom_remote` still has a *JBD-BMS battery monitor*
menu, but on a panel those MACs are **display labels only**: they name the
rows in the bank screen's tap-to-open per-pack detail popup. Set them to the
same three MACs the proxy uses if you want that popup labeled; leave them at
`00:00:00:00:00:00` and the rows just read `--` while still showing live
readings.

Keep `FIREFLY_BATTERY_POLL_INTERVAL_MS` in step with the proxy's, though —
the panel derives its "this pack has gone quiet" window from it (3×), so a
panel set well below the proxy's real interval will flicker packs offline
between broadcasts.

3. Build and flash both boards, keeping the same `-D SDKCONFIG=` flag used in
   step 2 (CMake caches it per build dir, so it's optional on later commands
   in the same dir, but pass it explicitly to be safe — same reasoning as
   always repeating `-DPANEL=`):

```powershell
idf.py -B build_mid_coach -DPANEL=mid_coach -D SDKCONFIG=build_mid_coach/sdkconfig -p COM5 flash
idf.py -B build_bedroom_remote -DPANEL=bedroom_remote -D SDKCONFIG=build_bedroom_remote/sdkconfig -p COM5 flash
```

4. Bench-verify before trusting it on the coach: tap a button on
   `bedroom_remote` and confirm the corresponding real load actuates and
   the remote panel's own button visually confirms (round-trip status echo);
   then toggle the same load from `mid_coach`'s hardware button or the
   factory switch and confirm the remote panel's display updates. With the
   proxy powered and in range, also open the **BATTERY** and **SHORE POWER**
   screens and confirm live readings — if they sit at `--`, the problem is
   on the broadcast side, so check the proxy's serial log rather than the
   panel's (the panel has no BLE to fail).

The simulator can preview `bedroom_remote`'s layout, including the fake
battery-bank screen (`cd sim; .\build.ps1 -Panel bedroom_remote -Run`),
but cannot exercise the real ESP-NOW link — no radio in a PC build.

## Basement BLE proxy

A **separate ESP-IDF project** (`proxy/`) on a **classic ESP32**, not an
ESP32-S3 — different target, different sdkconfig, and a genuinely different
BLE API in places (see `CLAUDE.md` → *Chip portability trap*). It holds every
BLE link in the coach: the three Vatrer/JBD battery packs, the Hughes
Power Watchdog and the Renogy MPPT solar charge controller, all of which sit
in the same bay it does. It has no display and no CAN wiring; it only
broadcasts.

It uses a CP210x USB bridge, so it auto-resets — **no BOOT/RESET button
dance needed**, unlike the panels.

```powershell
idf.py -C proxy -B proxy/build set-target esp32     # first time only
idf.py -C proxy -B proxy/build menuconfig           # Firefly BLE Proxy
idf.py -C proxy -B proxy/build -p COM4 flash monitor
```

Under *Firefly BLE Proxy*, set:

| Setting | Value |
|---|---|
| `FIREFLY_ESPNOW_CHANNEL` | **must match every panel** (default 1) |
| `FIREFLY_BATTERY_1_MAC` / `_2_MAC` / `_3_MAC` | each pack's BLE MAC |
| `FIREFLY_BATTERY_POLL_INTERVAL_MS` | 30000 (floor is 20000 — see below) |
| `FIREFLY_WD_ENABLED` | `y` |
| `FIREFLY_SOLAR_ENABLED` | `y` |
| `FIREFLY_SOLAR_NAME` | the module's **exact** advertised name, e.g. `BT-TH-B00E7B91` |
| `FIREFLY_SOLAR_MAC` | optional; leave at `00:00:00:00:00:00` to discover by name |
| `FIREFLY_SOLAR_DEVICE_ID` | 255 for a stand-alone controller |
| `FIREFLY_SOLAR_POLL_INTERVAL_MS` | 30000 |

⚠️ **Match the solar module's exact name, not the `BT-TH-` prefix.** In a
campground a neighbouring rig's Renogy module advertises the same prefix, and
connecting to it yields a perfectly healthy-looking link reporting somebody
else's solar. Trailing whitespace is ignored on purpose — this coach's module
pads its name with four trailing spaces. Leaving the name empty falls back to
prefix matching, which is for first bring-up only.

A wrong `FIREFLY_SOLAR_DEVICE_ID` produces **silence, not an error**, so the
client probes the other known addresses (16/17 daisy-chained, 96/97 for
Communication-Hub wiring) and logs whichever answers. Set it to that value
afterwards to skip the probing on later boots.

Find a pack's MAC with a phone BLE scanner (e.g. nRF Connect) — look for the
Xiaoxiang/JBD module's advertised name. A slot left at `00:00:00:00:00:00`
is skipped entirely: never connected to, never broadcast, and never counted
toward the panel's "N of M" pack indicator.

The 20 s floor on the poll interval is enforced, not merely advised: JBD BMS
units are widely reported to misbehave when polled harder than that.

The proxy needs no peer MAC and no keys — it broadcasts, and ESP-NOW cannot
encrypt broadcast frames at all. That is acceptable only because everything
it sends is read-only telemetry; commands stay on the encrypted unicast link.

Verify from its serial log: it prints one battery line per configured pack,
one Watchdog line and one solar line roughly every 30 s. `battery N: offline`
means that pack is configured but not answering — the panel will show it that
way too, and `solar: offline` reads the same.

⚠️ On the bench, away from the coach, **every one of those reads offline** and
the battery packs' connect attempts time out at ~30 s each with `status 133` /
`reason 0x100`. That is expected, not a fault. A bench boot can prove the image
boots, every GATTC app registers, ESP-NOW comes up on the right channel and the
shared scan starts — nothing more. Real readings need the coach.

## Valve node

A Waveshare **ESP32-S3-ETH-8DI-8RO** in the basement bay driving the two
DrainMaster dump valves. Like the proxy it is a separate ESP-IDF project
(`valves/`), headless, with its own `sdkconfig`. Sensor-driven position and
panel control were **hardware-verified 2026-10-16** (PR #79). Full build
spec: [DRAINMASTER-VALVES.md](DRAINMASTER-VALVES.md).

```powershell
idf.py -C valves -B valves/build set-target esp32s3      # once
idf.py -C valves -B valves/build build
idf.py -C valves -B valves/build -p COM5 flash monitor
```

- It is an **ESP32-S3**, unlike the classic-ESP32 proxy — the BLE
  chip-portability guard is irrelevant here (there is no BLE at all).
- Its USB is the **native USB-Serial/JTAG** port, which carries the app
  console. The board runs from its own 12 V in the bay; **unplug the USB
  when you are done** — `mid_coach` is inside the RV and the laptop reaches
  one of them at a time, and the ESP-NOW link between them keeps working.
- `FIREFLY_ESPNOW_CHANNEL` **must** match every other node (default 1).
- Unlike the proxy's telemetry role, this node has **one real unicast peer,
  `mid_coach`**: `valves/sdkconfig` carries `FIREFLY_ESPNOW_PEER_MAC` =
  `mid_coach`'s MAC and `FIREFLY_ESPNOW_LMK`, and `build_mid_coach/sdkconfig`
  carries the node's MAC in `FIREFLY_ESPNOW_VALVE_PEER_MAC` with a matching
  `FIREFLY_ESPNOW_VALVE_LMK`. Use a clean **16-character** key on both — longer
  strings are silently truncated, so ends that differ only after byte 16 still
  match. Never regenerate either file; re-apply by hand if you must.
- Sense settings (`valves/sdkconfig`, in place): `FIREFLY_VALVE_SENSE_ENABLED=y`,
  `FIREFLY_VALVE_DI_ACTIVE_LOW=y` (the board's DI reads 0 when a valve is fully
  closed), `FIREFLY_VALVE_SENSE_TEST` off.
- ⚠️ **Sense-circuit work uses the read-only build.** Set
  `CONFIG_FIREFLY_VALVE_SENSE_TEST=y`: it logs DI1/DI2 plus an eight-pin scan on
  every change and **drops every drive command**, so no relay can fire. Start the
  serial capture *before* touching a wire, open the port with DTR/RTS held low
  (see CLAUDE.md), and read pin numbers against DI1 = GPIO4, DI2 = GPIO5.
- ⚠️ **Do not flash a drive-capable build with a valve connected until the
  interlock and watchdog tests have passed** — see
  [DRAINMASTER-VALVES.md](DRAINMASTER-VALVES.md#10-bring-up-order).

## If the board will not enter download mode

The ESP32-S3 usually auto-resets into the bootloader. If flashing fails to
start:

1. Hold **BOOT**, tap **RESET**, release **BOOT** — the board enumerates in
   download mode.
2. Flash again. After flashing, tap **RESET** to run the firmware.
3. If the port disappears mid-flash, lower the baud rate:
   `idf.py -p COM5 -b 115200 flash`

## Manual flash with esptool (recovery / no IDF environment)

Artifacts land in the build directory. From the repo root, after a build:

```powershell
python -m esptool --chip esp32s3 -b 460800 --before default_reset --after hard_reset write_flash --flash_mode dio --flash_size 16MB --flash_freq 80m 0x0 build_mid_coach\bootloader\bootloader.bin 0x8000 build_mid_coach\partition_table\partition-table.bin 0x10000 build_mid_coach\firefly_touch.bin
```

Note the offset: the app lives at **`0x10000`**. Easier and less
error-prone — let the build directory supply them:

```powershell
cd build_mid_coach
python -m esptool --chip esp32s3 -b 460800 --before default_reset --after hard_reset write_flash "@flash_args"
```

Full chip erase (clears NVS and any stored state):

```powershell
idf.py -p COM5 erase-flash
```

## Firmware updates after installation

Panels are mounted **inside walls**, so an update means physically removing
one and reflashing over USB per the steps above. There is no OTA path: a
Wi-Fi STA + `esp_https_ota` transport was built as a **test** and
bench-tested (see [CLAUDE.md](../CLAUDE.md) → *OTA / Wi-Fi update path*), and
the owner decided not to pursue OTA. (It also could not have joined the target
network, which requires WPA3 + PMF, while the ESP32-S3's Wi-Fi radio is
WPA2-only.) Updates stay USB-only by design — `partitions.csv` is a single
`factory` app partition, and there is no Wi-Fi/OTA code in the firmware.

## Bench / sniffer builds

To verify the RV-C instance map or capture the factory PANEL LIGHTS frames,
enable sniffer mode — it logs **every** frame seen on the bus:

```powershell
idf.py -B build_mid_coach -DPANEL=mid_coach menuconfig
```

Navigate to *Firefly Touch Panel* → *RV-C sniffer mode*, enable, save, then
rebuild and flash. Output looks like:

```
I (10423) twai_tasks: RX id=0x19FEDA44 dgn=0x1FEDA sa=0x44 dlc=8 data=19 FF 64 FC FF 00 FC FF
```

`dgn=0x1FEDA` is `DC_DIMMER_STATUS_3`; the first data byte (`0x19` = 25) is the
RV-C instance. This is how the instance table in [CLAUDE.md](../CLAUDE.md) gets
confirmed against the real coach. Disable sniffer mode for production builds —
it is very chatty on a live bus.

## Adding a new panel

First decide which case you are in — this determines the source address, and
getting it wrong puts two nodes on the bus at the same address:

**A. Updating an existing panel** (new buttons, renamed labels, changed
instances). Edit that panel's existing header and **keep its current
`PANEL_INDEX`**. Nothing else below applies; `REGISTRY.md` needs no new row.

**B. Adding a genuinely new panel.** Continue:

1. Take the **next free index** from
   [`panels/REGISTRY.md`](../panels/REGISTRY.md).
2. Copy the template:

```powershell
Copy-Item panels\TEMPLATE.h panels\galley.h
```

3. Edit `panels/galley.h`: set `PANEL_NAME`, set `PANEL_INDEX` to the index
   from step 1, delete the `#error` line, and fill in `PANEL_BUTTONS[]` —
   label, type (`PANEL_BTN_DIMMER`, `PANEL_BTN_SWITCH`), and RV-C
   instances. The grid is 2 columns × 4 rows in reading order; backlight is
   automatic (see CLAUDE.md's UI section) so there's no manual
   lights/brightness button to wire up.
4. Add a row to `panels/REGISTRY.md` and bump its **Next free index** line.
5. Validate before building:

```powershell
python tools/check_panels.py
```

6. Preview the layout without hardware:

```powershell
cd sim; .\build.ps1 -Panel galley -Run
```

7. Build and flash:

```powershell
idf.py -B build_galley -DPANEL=galley -p COM5 flash monitor
```

8. Add the new loads to the instance table in [CLAUDE.md](../CLAUDE.md).

No C code changes are required. The build fails fast if `panels/<name>.h`
doesn't exist, and CI fails if the registry and headers disagree.

## Preview a panel layout before flashing

The PC simulator renders any panel header without hardware:

```powershell
cd sim
.\build.ps1 -Panel galley -Run
```
