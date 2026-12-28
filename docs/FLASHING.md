# Flashing guide: which firmware goes on which device

All the panels run the **same code**. What makes a board "the mid coach panel" is one build
setting, `PANEL`, which picks a header from `panels/`. That header sets the name on screen, the
buttons and lights, and the panel's **address on the RV-C bus**. The gateway and the dump-valve
node are separate projects with their own sections below.

> ⚠️ **On a coach other than this one**, first confirm the light numbers and that no other device
> uses the address, with a [sniffer build](#bench--sniffer-builds). Both were checked on this
> coach only.

> ⚠️ **For a real coach, build from source with your own network key.** The zips in GitHub
> releases contain the public test key.

## Device identity

**[`panels/REGISTRY.md`](../panels/REGISTRY.md) lists every device**, its index and its bus
address. To print the current list and check it:

```powershell
python tools/check_panels.py
```

```
  mid_coach        index 0   source addr 0x80   board 4_3b   "MID COACH"
  bedroom_remote   index 2   source addr 0x82   board 4_3b   "BEDROOM"
  main_cabinet     index 3   source addr 0x83   board lcd7b  "MAIN CABINET"
  gateway          index 5   source addr 0x85   headless

  next free      index 6   source addr 0x86
```

A panel's address is `0x80 + PANEL_INDEX`. **Two devices must never share one**: the result is
frames lost now and then, not an obvious failure. CI runs the check on every push.

`bedroom_remote` isn't wired to the bus, so it never uses its address.

⚠️ **The board matters.** The 4.3B and the 7-inch boards put CAN on different pins. With the wrong
one the panel boots, lights up and never sees the bus. The root `CMakeLists.txt` picks the board
from `PANEL`, so there is nothing to set.

Each panel builds in its own directory, `build_<PANEL>`.

## Firmware version

Every display panel shows its firmware version in the **status bar**, between
the panel name and the tank readout — e.g. `MID COACH v2.05`.
It is also on the first line of the boot log. Scheme (`main/firefly_version.h`):

- **MAJOR** is global — bump it for anything that must, or should, reach
  *every* device. A major bump makes every row in the table below stale.
- **MINOR** is per panel (`PANEL_VERSION_MINOR` in `panels/<name>.h`) — bump
  it for a fix that touches only that panel. **Devices are expected to sit on
  different minors.** That is the design, not drift.

## Current flash status

**Optional reflashes (merged 2026-12-23 before a hardware check, by the owner's choice).** The #124
cleanup only removed unused code, so the devices below keep working on their confirmed builds. Flash
the new ones with the next real change, one at a time with the checklist. `main_cabinet` v2.06, with
its light screens turned to match where it hangs (#136), is flashed and confirmed. The valve node
needs nothing.

**This table says what to reflash.** If *Last validated* is behind *Recommended*, the device is
due. *Recommended* is what `main` builds. Ports and MAC addresses differ per computer; see *Local
machine setup* below.

| Device | Board | Last validated | Recommended | Notes |
|---|---|---|---|---|
| `mid_coach` ("MID COACH") | 4.3B | **v2.08** (2026-12-27, #140 branch) | **v2.08** | ✅ Owner checked the screen. USB-flashed: the #124 cleanup (no change in behaviour) and the two-slot flash layout. Clean boot, no errors in 30 s, CAN up at 0x80; internal RAM 183 KB free after the display. Takes no remote updates until #140 step 5 (one more USB flash) |
| `bedroom_remote` ("BEDROOM") | 4.3B | **v2.20** (2026-12-28, #140 branch, over the air) | **v2.20** | ✅ v2.20 sent from hub v2.08 over the **encrypted** path: 211 s in all, verified, image name checked, confirmed; owner checked the buttons and the version on screen. Slow for the first ~25% (~58% pieces resent), then fast, ending ~40%: the transfer started a few minutes after the panel's USB flash, the open "just started" slowdown. ✅ v2.19 USB-flashed (review fixes): ✅ v2.19 USB-flashed (review fixes: encrypted update pieces, last answer and IMAGE_OK retried, image named `bedroom_remote-2.19`, kept only after a signed frame is heard): clean boot, no errors or warnings in 45 s, display up with 140 KB internal RAM free, radio power save off, remote updates on (spare slot ota_1). ✅ v2.18 sent from hub v2.07 to the panel on the bedroom wall: 162 s in all, ~27% pieces resent, confirmed. ✅ v2.17 sent from the hub over the air: 175 s in all, verified, restarted, confirmed itself; panel log: 0 refused sends in the whole transfer. The cause of the slow updates (2026-12-28): every piece arrived, but the panel answered every piece, duplicates included, and once a few answers were lost its radio send queue stayed full (`ESP_ERR_ESPNOW_NO_MEM` on ~85% of answers), so the hub kept resending. v2.15 (USB) holds only the newest answer and sends it at most every 20 ms, and turns radio power save off (it was "min modem" by default). Still open: transfers that start within ~2 min of the panel starting run slow until then (seen twice; a bright screen ruled out). v2.14: ESP-NOW restarts itself after 30 s of failed sends (#145). v2.12: 159 s on the bench. v2.11 added per-2 s transfer counters and a replay table per receive task. v2.07: ✅ Owner checked the screen; USB-flashed onto the two-slot layout, internal RAM 141 KB free after the display. Needs the coach's network key in its sdkconfig |
| `main_cabinet` ("MAIN CABINET") | 7B `lcd7b` | **v2.06** (2026-12-24) | **v2.06** | ✅ Confirmed on the coach: turned light screens (#136) match the room, clean boot, no CAN errors. Flash through the **UART** port |
| Stool-room gateway | S3-RS485-CAN | **v2.12** (2026-12-28, USB) | **v2.12** (not on `main` yet) | ✅ v2.12 USB-flashed (review fixes: encrypted update pieces, health-based confirm, at most 3 stuck restarts an hour; image named `gateway-2.12`): clean boot, CAN normal with the G6 heard at 1 s, 6 of 6 Bluetooth links by 60 s, ESP-NOW 0 send failures, 30 signed frames heard in 30 s, valve node restarted and answered. Internal RAM 86 KB free, **minimum 51 KB** (was 62 KB on v2.08: watch it). ✅ v2.11 sent from the hub over the air: 191 s in all, confirmed. v2.11 (#145): after ~16 h every ESP-NOW broadcast failed and the bedroom panel lost lights and thermostat until a restart; now a run of failed sends is logged, ESP-NOW restarts after 30 s and the gateway after 60 s, and the 30 s report shows send health. v2.12 adds the held update answers (only matters for its own updates) and keeps radio power save on, which Bluetooth needs. v2.09 sent from the hub over the air: about 60 s to transfer, restarted, confirmed itself and reported back (178 s in all). v2.10 only adds the separate update-frame queue (no change in behaviour). v2.08, USB-flashed onto the two-slot layout: clean boot, 6 of 6 Bluetooth links by 90 s, CAN 0 errors, ESP-NOW 0 failures, valve node restarted and answered, cargo auto-off armed (instance 43, 240 min), remote updates on (spare slot ota_1). Internal RAM 95 KB free, 62 KB minimum (was ~109/76 KB): the larger radio buffers. Still to test: cargo lights going off (#109) and an update from the hub. Next updates can come through the hub. v2.05: clean boot on the coach, 6 of 6 Bluetooth links, no CAN errors; restarted the valve node 17 s after its own start (#137). Own version in `gateway/main/gw_publish.h` |
| Dump-valve node | S3-ETH-8DI-8RO | 2026-12-20 | *unversioned* | ✅ Current: the #124 cleanup changes nothing it does, so no reflash is needed. The 2026-12-20 build was confirmed on the coach: both valves open and close from `mid_coach` and `main_cabinet`, and follow the wall switches |

| Services hub (#140, in development) | S3-RS485-CAN | **v2.08** (2026-12-28, USB) | **v2.08** (not on `main` yet) | ✅ v2.08 USB-flashed (review fixes: encrypted update pieces, refused piece resent at once, waits for the restart report, self-confirm only after 30 s with a node heard; image named `hub-2.08`): clean boot from ota_0, update network up on channel 1, 73 signed frames heard and 0 send failures in 30 s; internal RAM 193 KB free (min 161 KB). A hub updated over the air with no other node powered now rolls back. ✅ v2.07 installed over the air, then sent bedroom v2.18 in 162 s. v2.07 backs off: each resend without progress waits twice as long (60 ms up to 480 ms) and gives up after 8 s without progress. ✅ v2.06 installed over the air (radio power save off). v2.05 keeps resending for ~8 s without progress (was ~3 s, which failed to the bedroom panel on the wall) and reports pieces sent, shown as "pieces resent" by `remote_flash.py`. v2.04 (never installed) added the separate update-frame queue. v2.03: ✅ v2.03 installed over its own `fireflyupdate` network with `tools/remote_flash.py hub`: signed manifest accepted, written to the second slot, restarted, confirmed itself (boot record: ota_1 VALID, still there after a restart). Don't hold its USB port open during an update: reopening it reset the board once. v2.02: update network ON at power-up for 30 min, `net on`/`net off` over USB confirmed, SSID `fireflyupdate`. v2.01 first flash: clean boot, radio up on channel 1, hearing the coach's signed frames (about 3 a second, 0 send failures); internal heap 210 KB free (minimum 178 KB), PSRAM 8.1 MB. Over-the-air self-update not yet tried. Native USB; hold the board's BOOT button 2 s for the update network |
## Local machine setup

⚠️ **Real MAC addresses, ESP-NOW keys and account passwords are never
committed.** They live in two gitignored places:

1. **`build_<panel>/sdkconfig`, `gateway/sdkconfig` and `valves/sdkconfig`** hold the
   values the firmware is built with: the network key, device addresses and the
   thermostat password. Edit them **in place**. Regenerating one resets every
   secret to its placeholder, and the link breaks with no error on either side.
2. **`DEVICES.local.md`** at the repo root — the human-readable registry of
   which physical board is which.

A fresh clone has neither. Recreate `DEVICES.local.md` with a section per
device holding:

- **name / on-screen name**, board type, serial port
- **MAC** — read it off the hardware: `esptool.py --port COMx read_mac`
- **RV-C source address** (`0x80 + PANEL_INDEX`) and role
- **radio settings** in that device's `sdkconfig`: channel and network key
- **secrets** it needs (the gateway: the Micro-Air account password)
- **version flashed** and the date it was validated
- **memory footprint** from the boot log (see the checklist below)
- **feature/menu inventory** — which screens and buttons that unit carries
- BLE peripheral addresses the node talks to

Then set each panel's `sdkconfig` values with
`idf.py -B build_<panel> "-DPANEL=<panel>" "-DSDKCONFIG=build_<panel>/sdkconfig" menuconfig`.

Peer addresses left at the `AA:BB:CC:DD:EE:FF` placeholder are refused, so that
link stays down instead of talking to a stranger.

### The ESP-NOW network key: set your own, never commit it

Signed ESP-NOW frames (epic #98, `components/espnow_auth`) are authorised by
**one network key shared by the coach's wireless devices**: the gateway,
`bedroom_remote` and the valve node. A node acts on any frame whose signature checks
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

### Back up your secrets, and how to get them back

⚠️ **GitHub has never had your secrets, by design.** If you delete your local copy and
clone again, delete a `build_<panel>/` folder (each holds that panel's `sdkconfig`), or
run anything that clears untracked files (`git clean -x`), the secrets are **gone**. A
build from that copy silently uses the public TEST key and cannot talk to the coach,
and every remote update is refused. Nothing warns you at build time.

**So keep a copy of each secret in a password manager**, outside this folder and this
laptop:

| Secret | Where it lives locally | Password-manager entry |
|---|---|---|
| ESP-NOW network key | `hub/sdkconfig`, `gateway/sdkconfig`, `valves/sdkconfig`, `build_bedroom_remote/sdkconfig`, `DEVICES.local.md` | "firefly-touch network key" (64 hex characters) |
| Hub update-network (Wi-Fi) password | `hub/sdkconfig`, `DEVICES.local.md` | "fireflyupdate Wi-Fi" (name `fireflyupdate`) |
| EasyTouch (Micro-Air) account password | `gateway/sdkconfig` | your Micro-Air account entry |

Device and Bluetooth addresses are not secret and can always be read again (`read_mac`,
the gateway's boot log), but a copy of `DEVICES.local.md` as a secure note saves time.

**After a fresh clone,** restore before building: put the key and passwords back into
each `sdkconfig` **in place** (menuconfig or by editing the `CONFIG_...` line), and
rebuild `DEVICES.local.md`. `tools/remote_flash.py` stops with a message if it finds only
the TEST key.

**If the network key is lost,** try these in order:

1. **The password manager.**
2. **OneDrive's history**, if the repo folder is under OneDrive: the deleted files are in
   the OneDrive recycle bin, and *Version history* on `DEVICES.local.md` has older copies.
3. **Read it back from a device over USB.** The boards don't encrypt their flash
   (SECURITY.md, weakness 3), so the key can be read out of any radio device's firmware.
   Plug in the gateway (or the hub, or `bedroom_remote`), then:

   ```
   python -m esptool --chip esp32s3 --port COM4 read_flash 0x0 0x820000 dump.bin
   python tools/find_key.py dump.bin
   ```

   It prints the key (about 3 minutes for the read). Put it in the password manager,
   then **delete `dump.bin`**: it holds every secret that device knows.
4. **Last resort: a new key.** Generate one (above) and USB-flash **every** radio
   device with it: gateway, hub, `bedroom_remote` and the valve node, which means
   opening the bay. Until each one has it, the ones on the old key ignore the others.

**If the hub's Wi-Fi password is lost:** the password manager or `DEVICES.local.md`
first. Otherwise set a new one in `hub/sdkconfig` (*Firefly services hub → Update
network password*, 8–63 characters) and USB-flash the hub. Only the hub needs it,
and it can't be changed remotely, because you can't join the network without it.

**If the EasyTouch password is lost:** reset it in the Micro-Air app, then set it in
`gateway/sdkconfig` and reflash the gateway.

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

The 4.3B panels look identical, so **label each one** with its `PANEL` name as soon
as it is flashed.

## Step 3 — Build and flash the correct panel

Replace the port with the one from step 2. Keep the `-B`, `-DPANEL=` and `-DSDKCONFIG=` arguments
together, with the same panel name in all three, and keep the quotes.

```powershell
idf.py -B build_mid_coach "-DPANEL=mid_coach" "-DSDKCONFIG=build_mid_coach/sdkconfig" -p COM5 flash monitor
```

```powershell
idf.py -B build_bedroom_remote "-DPANEL=bedroom_remote" "-DSDKCONFIG=build_bedroom_remote/sdkconfig" -p COM5 flash monitor
```

```powershell
idf.py -B build_main_cabinet "-DPANEL=main_cabinet" "-DSDKCONFIG=build_main_cabinet/sdkconfig" -p COM5 flash monitor
```

> ⚠️ **Without `-DSDKCONFIG=`, the build uses one `sdkconfig` in the repository root** that all
> panels share, with placeholder keys. The panel then flashes fine and its radio link is dead.

A new build directory also picks up that panel's committed settings from
`panels/sdkconfig.<panel>.defaults`. Those hold no secrets.

### Notes for `main_cabinet` (Waveshare 7B)

⚠️ **Flash and monitor it through the UART connector** (the CH343 bridge), not the native USB one.
CAN shares GPIO19/20 with native USB on this board, so native USB goes dead about a second into
boot. This can't brick the panel: download mode runs before the app.

The 7B matches the non-B 7" for the CAN pins and GT911 touch, but differs in
geometry (1024×600), pixel clock (21 MHz — the 7B panel's nominal is 30,
but the `avoid_tearing` + `full_refresh` buffer scheme here needs it lower),
the RGB porches, the IO expander
(register-addressed "IO_EXTENSION" at 0x24, not a CH422G —
`components/ws_io_expander`), **and it has an extra panel-enable pin**
(EXIO6 = LCD_VDD_EN — without it the panel stays black with the backlight
lit). All handled in `components/board/board_lcd7b.{c,h}`; the traps are
catalogued by `github.com/xtux77/waveshare-esp32s3-lcd7b-esphome`.

Lines to look for in a correct boot:

```
esp_psram: Found 8MB PSRAM device
ws_io_expander: IO_EXTENSION @0x24 initialized (outputs, all low)
GT911: TouchPad_ID:0x39,0x31,0x31
board_lcd7b: LVGL heap: +192 KiB pool in PSRAM
board_lcd7b: display up: 1024x600 RGB565 landscape, GT911 touch, LVGL on core 1
main: RV-C source addr 0x83
board_lcd7b: USB/CAN mux OK: EXIO5=1 (CAN)
board_lcd7b: CAN after 1 s: heard=N ...        (N above 0 on the coach, 0 at a desk)
```

There is no ESP-NOW line: this panel doesn't use its radio.

⚠️ **`USB/CAN mux OK: EXIO5=1` must appear.** The 7B's CH32V003 IO_EXTENSION
does not durably hold its direction register and swallows the first output
write after a mode write, so `board_twai_init()` re-asserts the mode and
writes the USB/CAN select twice, then reads it back. If the log instead says
`USB/CAN mux did NOT switch`, CAN is dead — the expander isn't taking the
write. The 7B's on-board DIP switch is CAN/RS485 **termination** only; leave
it OFF, the coach bus is already terminated at the ends.

The display start-up needed three fixes the older 7-inch board did not; see `CLAUDE.md` →
*Hard-won during the 7B migration*.

## Step 4 — Verify the board got the right firmware

Watch the boot log (`idf.py monitor`, exit with `Ctrl+]`). The panel announces
its identity in the first lines:

```
main: firefly-touch panel 'MID COACH' (index 0) v2.05
board_4_3b: display up: 800x480 RGB565, GT911 touch, LVGL on core 1
main: RV-C source addr 0x80
twai_tasks: RX/TX tasks running on core 0, source addr 0x80
```

`mid_coach` and `bedroom_remote` also log an `espnow_link` line. On `bedroom_remote` check that it
says the key is **local**, not TEST. `mid_coach` logs only to its UART connector, so on the USB one
you see nothing; its light status on another panel shows it is alive.

The panel name is also shown in the top-left of the status bar on screen — the
quickest way to confirm a mounted panel without a serial cable.

## Gateway

The box in the stool room: a Waveshare **ESP32-S3-RS485-CAN** with an external antenna. It holds all
six Bluetooth links, publishes their readings on the bus at address `0x85`, and connects
`bedroom_remote` to the coach. It is its own project with its own `gateway/sdkconfig`.

```powershell
idf.py -C gateway -B gateway/build -p COM4 flash monitor
```

⚠️ **Never regenerate `gateway/sdkconfig`.** It holds every secret below. On a fresh clone, run
`idf.py -C gateway -B gateway/build menuconfig` and set:

| Setting | Value |
|---|---|
| `FIREFLY_ESPNOW_NET_KEY` | the coach's network key, same as on `bedroom_remote` |
| `FIREFLY_ESPNOW_CHANNEL` | the same on every wireless device (default 1) |
| `FIREFLY_BATTERY_1_MAC` … `_3_MAC` | each battery's Bluetooth address. A slot left at zeros is skipped and not counted in "N of M" |
| `FIREFLY_BATTERY_POLL_INTERVAL_MS` | 30000. At least 20000: these batteries misbehave when asked more often |
| `FIREFLY_WD_MAC` | the shore-power monitor's address. Set it: a neighbour's monitor has a matching name and can be the stronger signal |
| `FIREFLY_SOLAR_NAME` | the solar module's **exact** name. Left empty, it can connect to a neighbour's and show their solar |
| `FIREFLY_SOLAR_DEVICE_ID` | 255 for a stand-alone controller. A wrong value gives silence, not an error; the log says which id answered |
| `FIREFLY_EASYTOUCH_PASSWORD` | the Micro-Air account password |

Find Bluetooth addresses with a phone scanner such as nRF Connect.

**Check it from the log.** Every 30 s it prints a report. On the coach expect all six links up, CAN
frames counting with 0 errors, signed frames going out, and no rejected frames (`bad-tag`). At a
desk all six read offline; that is normal.

## Wireless panel

`bedroom_remote` has no CAN wiring. It sends light and thermostat commands to the gateway, and gets
every light status and reading back, all in signed messages.

- A panel whose name ends in `_remote` is wireless. All others are wired to the bus.
- **It needs two settings only:** the coach's network key and the same channel as the gateway. No
  device has to be told another's address, so another wireless panel needs nothing but the key.
- **If lights don't respond**, look at the gateway's report while tapping. `bad-tag` counting up
  means the keys differ. Nothing arriving at all means the channel differs or it is out of range.

To test: switch a light from the panel, then at the wall, and check that the panel follows. Change a
thermostat zone and see the amber value turn white.

## Retired devices

`hvac_panel` (the thermostat panel) and the basement Bluetooth proxy were replaced by the gateway and
their code removed (#124). ⚠️ **Never power one of them beside the gateway**: the Bluetooth devices
accept one connection each. Going back means the whole older set, from tag `v1.02`.

## Valve node

A Waveshare **ESP32-S3-ETH-8DI-8RO** in the basement bay driving the two
DrainMaster dump valves. Like the gateway it is a separate ESP-IDF project
(`valves/`), headless, with its own `sdkconfig`. Sensor-driven position and
panel control were **hardware-verified 2026-10-16** (PR #79). Full build
spec: [DRAINMASTER-VALVES.md](DRAINMASTER-VALVES.md).

```powershell
idf.py -C valves -B valves/build set-target esp32s3      # once
idf.py -C valves -B valves/build build
idf.py -C valves -B valves/build -p COM5 flash monitor
```

- It has no Bluetooth and no CAN, only ESP-NOW.
- Its USB is the **native USB-Serial/JTAG** port, which carries the app
  console. The board runs from its own 12 V in the bay; **unplug the USB
  when you are done** — `mid_coach` is inside the RV and the laptop reaches
  one of them at a time, and the ESP-NOW link between them keeps working.
- `FIREFLY_ESPNOW_CHANNEL` **must** match the gateway's (default 1).
- It speaks **signed messages only** and takes commands from the gateway. It needs the coach's
  network key in `valves/sdkconfig` (`FIREFLY_ESPNOW_NET_KEY`). Never regenerate that file.
- The gateway's log says `first report from a valve node` when the link works.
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

**Today:** USB, per the steps above. Panels are mounted inside walls, so that
means taking one down.

**Coming (#140):** updates without a cable, through the services hub. Turn on
its `fireflyupdate` Wi-Fi network, join it from the laptop, and run
`python tools/remote_flash.py <device>`. The network turns on in four ways
(owner's decision 2026-12-27):

1. **Power-cycle the hub:** on for 30 minutes after it starts, then off.
2. **USB cable** at the hub: `python tools/remote_flash.py --usb COM9 "net on"`
   (also `"net off"` and `"reboot"`).
3. **`main_cabinet`:** hold UPDATE NETWORK (#140 step 5, not built yet).
4. **The Android app** (#142, later).

It goes off 15 minutes after the last upload or an hour after it was turned
on (30 minutes after a power-up). The laptop has no internet while it is on
that network. Each device needs one last USB flash to
the two-slot layout first. See [CLAUDE.md](../CLAUDE.md) → *Remote updates* and
issue #140 for the stages; until they land, use USB.

## Bench / sniffer builds

To see what is on the bus, for example to confirm a light's number, enable
sniffer mode — it logs **every** frame seen on the bus:

```powershell
idf.py -B build_mid_coach "-DPANEL=mid_coach" "-DSDKCONFIG=build_mid_coach/sdkconfig" menuconfig
```

Navigate to *Firefly Touch Panel* → *RV-C sniffer mode*, enable, save, then
rebuild and flash. Output looks like:

```
I (10423) twai_tasks: RX id=0x19FEDA44 dgn=0x1FEDA sa=0x44 dlc=8 data=19 FF 64 FC FF 00 FC FF
```

`dgn=0x1FEDA` is `DC_DIMMER_STATUS_3`; the first data byte (`0x19` = 25) is the
RV-C instance. Record confirmed ones in [instance_map.yaml](instance_map.yaml). Disable sniffer mode for production builds —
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
   instances. The grid is 2 columns, up to 6 rows, in reading order.
   `panels/mid_coach.h` is the example for a wired panel with tabs,
   `panels/bedroom_remote.h` for a wireless one.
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
idf.py -B build_galley "-DPANEL=galley" "-DSDKCONFIG=build_galley/sdkconfig" -p COM5 flash monitor
```

8. Any light not yet in `main/ui/coach_lights.c` has to go there too, so the all-lights
   button covers it. Record it in [instance_map.yaml](instance_map.yaml).

A wireless panel also needs the network key (see above). The build fails fast if `panels/<name>.h`
doesn't exist, and CI fails if the registry and headers disagree.

## Preview a panel layout before flashing

The PC simulator renders any panel header without hardware:

```powershell
cd sim
.\build.ps1 -Panel galley -Run
```
