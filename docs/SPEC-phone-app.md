# Spec: Android phone app over Bluetooth, through the services hub

Issue #142 (epic). Status: **approved by the owner 2027-01-01**; questions in §13 answered.
**Built:** stages 0–3 (#151, #152, #154, #155), confirmed on the coach 2027-01-01. **Changed
while building:** the hub streams only after the app's SYNC (§5.3); **dump valves are view-only on
the phone** for now (owner, 2027-01-01), so §5.4's command path is not built. Stages 4–5 remain.

## 1. Goals

1. An Android app that does what the panels do: lights (tap and dim), tanks, dump valves,
   climate, battery / shore / solar.
2. The phone talks **Bluetooth Low Energy** to the **services hub**, so it stays on its own
   Wi-Fi and internet.
3. **Only phones you approve can connect**, and only the Firefly app on them. No PIN to type (owner, 2027-01-01).
4. **Firmware updates move to Bluetooth as well**, so the laptop keeps its internet during an
   update. The `fireflyupdate` Wi-Fi network is removed once Bluetooth updates are proven.
5. Nothing coach-specific is compiled into the app: the hub tells it what lights exist. That keeps
   it usable by other owners (#141).

## 2. Non-goals (for this epic)

- iPhone. The protocol does not rule it out, but only Android is built and tested.
- Control from outside the coach (internet, cloud). Range is Bluetooth range.
- Running in the background, notifications, widgets. The app works while it is open.
- Weather and the hub joining an internet Wi-Fi (#143, #144). See §10.
- Changes to the gateway. It keeps its six Bluetooth links and does no new work.
- The valve node's own updates (#140 step 4). Still USB, when the weather allows.

## 3. Decisions (owner, 2027-01-01)

| # | Decision |
|---|---|
| D1 | Bluetooth LE between phone and coach, not Wi-Fi |
| D2 | The services hub is the Bluetooth end, and it joins the RV-C bus at `0x86` (index 6, already in `panels/REGISTRY.md`). One CAN cable in the stool room |
| D3 | A phone can pair only while a window is open on `main_cabinet` (**ADD PHONE**), not "first to connect" |
| D4 | ~~The app asks for a PIN every time it opens~~ **Dropped 2027-01-01**: pairing already limits the hub to approved phones. An app secret, never typed, keeps other apps on a paired phone out; a fingerprint/face check on opening is an optional app setting, off by default (§5.1) |
| D5 | The app has everything the panels have, **including opening the dump valves** |
| D6 | Updates go over Bluetooth, alongside Wi-Fi first; Wi-Fi is removed after 2-3 good updates |
| D7 | NimBLE on the hub (§6.1) |
| D8 | #143 closed: the phone passes the time, and later the weather, to the hub over Bluetooth (§10) |
| D9 | Tested on a Samsung Galaxy Z Fold 8: a cover-screen layout, and more on the unfolded screen; every phone size supported (§8) |

## 4. Architecture

```mermaid
graph LR
    PHONE["Android app"] <-.->|"BLE, bonded + app secret"| HUB
    LAP["Laptop<br/>remote_flash.py"] <-.->|"BLE, bonded<br/>signed images"| HUB
    HUB["<b>services hub</b> · 0x86<br/>CAN + BLE + ESP-NOW"] ===|"RV-C: lights, tanks,<br/>0FFC0-0FFCF, 0FFCA, 0FFCE"| BUS["RV-C bus<br/>(G6, gateway, panels)"]
    HUB <-.->|"ESP-NOW signed:<br/>update pieces, window state,<br/>pairing passkey"| MAIN["main_cabinet"]
    HUB <-.->|"ESP-NOW signed:<br/>update pieces"| OTHERS["gateway, mid_coach,<br/>bedroom_remote"]
```

**The hub becomes a CAN panel without a screen.** On the bus it hears exactly what `mid_coach`
hears: light status (`DC_DIMMER_STATUS_3`), tanks (`TANK_STATUS`), and the gateway's block
`0FFC0`-`0FFCF` (battery, shore, solar, climate, valves, gateway heartbeat). It sends what the
wired panels send: `DC_DIMMER_COMMAND_2`, `0FFCA` (thermostat), `0FFCE` (valve). The gateway
does not know the phone exists.

Consequences:
- If the gateway stops, the app still controls lights and shows tanks, like the wired panels.
- The **status-driven rule holds for the app**: a light shows what the bus reports, never what
  the phone just sent.
- The hub follows the bus rules already in CLAUDE.md: it transmits nothing until it has heard the
  G6 (quiet start, #134), uses `can_recovery` for bus-off, and never sends a burst (the all-lights
  sweep stays one load per 100 ms).

## 5. The Bluetooth link

### 5.1 Security

Three layers, each with one job:

1. **Bonding with Secure Connections (LESC), passkey entry.** The hub has no screen, so it
   sends the 6-digit passkey to `main_cabinet` over signed ESP-NOW and the panel shows it. You
   type it into Android's own pairing dialog. That proves the phone is talking to *this* hub (no
   man in the middle) and gives the link its encryption key. Once bonded, the phone reconnects
   with no dialog.
2. **Pairing only inside the ADD PHONE window.** Outside it the hub refuses new pairings
   outright; only bonded devices can connect. The window is 2 minutes and pairs one device.
3. **The app secret, never typed** (replaces the PIN, owner 2027-01-01). On Android a pairing
   belongs to the whole phone, so any app with Bluetooth permission could use it. In the first
   10 minutes after pairing, the Firefly app sends the hub a random 32-byte secret, kept in the
   Android Keystore. On every connect the hub sends a random challenge and the app answers with
   `HMAC-SHA256(secret, challenge)`; commands are refused until the answer is right. A bond with
   no secret after 10 minutes is useless until paired again. No lockout is needed: the secret is
   256 random bits, and a wrong answer ends the connection.
4. **Optional, on the phone only:** a Settings switch (off by default) that asks for the phone's
   fingerprint, face or screen lock when the app opens, for a phone left unlocked in someone's
   hand. The hub is not involved.

Roles, stored with each bond:
- **phone**: control and status, needs the app secret.
- **laptop**: updates only, **no secret**. Every image is already signed with the network key,
  which is the real check, so `remote_flash.py` can run unattended.

Up to **6 bonds** (for example 4 phones, 2 laptops). **FORGET PHONES** on `main_cabinet` erases
every bond and secret; each device has to pair again.

What this does not protect against: someone with the hub in their hands can read its flash
(flash encryption is off on every device today; SECURITY.md already says so). A phone that is
stolen *unlocked, with the app open* can be used until the app closes.

### 5.2 GATT service

One custom 128-bit service. Four characteristics, all needing an encrypted, bonded link:

| Characteristic | Properties | Carries |
|---|---|---|
| `session` | write, indicate | setting the app secret, the challenge and answer |
| `command` | write (with response) | commands from the app (§5.3) |
| `status` | notify | state stream from the hub (§5.3) |
| `update` | write without response, indicate | image upload: offer, pieces, result (§7) |

MTU requested: 247. LE 2M PHY and data length extension on, when the phone supports them.
Transmit power: **+9 dBm** to start, **changed at will from the app** (Settings: Normal +9 dBm / Strong
+20 dBm), stored on the hub and applied at once (`POWER` command, §5.3). Owner's choice 2027-01-01 after the range walk (#151): at +20 dBm the phone read -43 dBm in the bedroom, -55 in the cab and
-64 outside, so +9 still leaves a solid link and carries about a third as far beyond the coach.

### 5.3 Messages

Binary, little-endian. Each message is a 1-byte type plus a payload. **Where a reading already
has a bus layout, the message carries those same 8 bytes**: the hub forwards what it hears, and
the app decodes with a Kotlin port of `firefly_dgn`, checked against the **same test vectors**
as the C host tests. So one layout exists, and the app cannot drift from the panels.

From the hub (`status`):

| Type | Payload |
|---|---|
| `CATALOG` | the lights: instance(s), name, inside/outside, dimmable. Sent once per connection, built into the hub from `main/ui/coach_lights.c` |
| `LIGHT` | instance, level, on |
| `TANK` | the `TANK_STATUS` 8 bytes |
| `DGN` | DGN number (low byte) + its 8 bytes, for every `0FFC0`-`0FFCF` frame |
| `LINK` | G6 heard, gateway heard, hub version, update window state |
| `VALVE_ARMED` | valve, token, valid-from / valid-until (§5.4) |

On connect, after the app's answer, the hub sends `CATALOG` and then a snapshot of everything it holds,
then changes as they happen (at most 20 messages a second; the bus pace is well below that).

From the app (`command`):

| Type | Payload | Hub does |
|---|---|---|
| `DIMMER` | instance, command (on/off/set/ramp up/ramp down/stop), level | `DC_DIMMER_COMMAND_2`, the same frame the panels send |
| `SWEEP` | on or off | the inside-lights sweep, one load per 100 ms, as `light_sweep_start()` |
| `HVAC` | the `0FFCA` payload | forwards it to the bus |
| `VALVE_OPEN_ARM` / `VALVE_OPEN_CONFIRM` / `VALVE_CLOSE` | valve, token | §5.4 |
| `TIME` | Unix time, UTC offset | sets the hub's clock (for later timers) |
| `SYNC` (0x26) | none | "subscribed and listening": the hub sends the light catalog and everything it holds, then changes. Sent after every sign-in; the hub streams nothing before it (an OS may keep a subscription from an earlier run without writing it again; found with Windows, #154) |
| `POWER` | dBm (3, 6, 9, 12, 15, 18 or 20) | the hub's Bluetooth power, stored and applied at once; the app offers +9 and +20 |

### 5.4 Dump valves on the phone

The panels' rules (`main/ui/valve_tap.c`) are enforced **on the hub**, so a buggy or modified app
cannot skip them:

- **CLOSE**: one tap, always allowed, including when the position is unknown or stale.
- **OPEN**: only when the valve is sensed **closed**, and only in two steps. `VALVE_OPEN_ARM`
  returns a one-time token valid from 0.4 s to 5 s later; `VALVE_OPEN_CONFIRM` with that token
  sends `0FFCE` OPEN. A late, early or reused token is refused.
- The app shows the sensed position only, like the panels. An open valve, or "NO CONNECTION",
  goes at the top of every screen.

The valve node's interlock and 2 s cut-off are unchanged; the phone adds nothing below the
gateway.

## 6. Hub changes

### 6.1 Bluetooth stack: NimBLE (decided)

**NimBLE on the hub.** The hub is a peripheral with one or two connections,
which is what NimBLE is built for, and it needs less RAM than Bluedroid. CLAUDE.md's "Bluedroid,
not NimBLE" decision was made for the gateway's *clients* (`ble_host`, the battery, Watchdog,
solar and thermostat links). The hub shares none of that code, so the two don't conflict.

### 6.2 New and changed code

| Where | What |
|---|---|
| `hub/main/hub_can.c` | CAN tasks at `0x86`, built from `gateway/main/gw_can.c`: quiet start, `can_recovery`, light and tank tables, our DGN block |
| `hub/main/hub_ble.c` | GATT service, bonding, pairing window, app-secret check, roles |
| `components/phone_link/` | **pure C, host-tested**: message encode/decode, the app-secret challenge rule, valve arm-token rule, upload offsets. Emits the test-vector file the Kotlin tests read |
| `hub/main/hub_send.c` | unchanged: relays an image from the hub's spare slot, whichever way it arrived |
| `hub/main/hub_web.c` | removed in stage 5, with the Wi-Fi access point |
| `main/ui/ui_update_net.c` | the UPDATES card gains **ADD PHONE** (shows the passkey while pairing) and **FORGET PHONES** (hold 2 s) |
| `components/fw_update` | frames for the pairing window and the passkey (ESP-NOW types 16, 17) |
| `tools/remote_flash.py` | BLE transport (Python `bleak`) beside HTTP; HTTP removed in stage 5 |
| `android/` | the app (§8) |

Memory: the hub's free internal RAM, lowest RAM and PSRAM are measured before and after each
stage and recorded in `docs/SYSTEM.md`. No figure is assumed here.

## 7. Updates over Bluetooth

- **Same trust as today.** The image and its signed 64-byte manifest are unchanged. The hub
  checks the signature before writing anything, and the device checks it again and rolls back a
  bad image by itself.
- **Order:** the laptop uploads the whole image into the hub's spare slot, the hub checks its
  SHA-256, the Bluetooth upload ends, and only then does the hub relay it over ESP-NOW. The two
  radios never run a transfer at the same time.
- **Resume:** pieces carry their offset; after a dropped link `remote_flash.py` reconnects and
  carries on from the last acknowledged offset.
- **The UPDATES window stays.** The hub accepts an upload only while UPDATES is on, turned on as
  today (`main_cabinet`, USB `net on`, power-up). Only the transport changes, so the chip's wording
  becomes "UPDATES ON" for Bluetooth as well.
- **Speed:** unknown until measured. My estimate for the laptop-to-hub leg is 20-50 KB/s, so
  30-75 s for a 1.5 MB image, added before the existing 80-260 s relay. Stage 4 measures it.
- **Wi-Fi removal** (stage 5) happens only after 2-3 real updates over Bluetooth. USB stays as
  the recovery path for every device throughout.

## 8. The Android app

- **Kotlin, Jetpack Compose**, in `android/`, MIT-licensed like the rest. Installed from an APK
  (sideloaded, not the Play Store). Android 8.0 (API 26) and newer, with Android 12's
  `BLUETOOTH_SCAN` / `BLUETOOTH_CONNECT` permissions.
- **Layouts by width, not by device** (Compose `WindowSizeClass`), so any phone works:
  - **Compact** (a normal phone, the Fold's cover screen): the 4.3" panels' layout, one section
    at a time with a tab bar.
  - **Medium / expanded** (the Fold unfolded, tablets): the `main_cabinet` idea. A home view with
    tanks, battery, shore, solar and the three climate zones at once, and the chosen section
    (lights, climate...) beside it in a second pane, with the floor-plan lights where they fit.
  - **Folding and unfolding keeps the screen you were on** and the connection; only the layout
    changes. A half-folded (tabletop) posture splits at the hinge (Jetpack WindowManager).
  - Graphics are Compose drawing (the tank fill, the battery ring, the floor plan as vectors).
    No game engine is needed; Godot is not used.
- **Screens**, following the 4.3" panels' tabs and colours: Lights (inside / outside, tap and hold
  to dim, ALL LIGHTS), Tanks with the valve buttons, Climate (three zones, same tap rules as
  `climate_logic.c`, pending value in amber), Power (bank, packs, shore, solar), and a small
  Settings page (hub and gateway versions, link state, Bluetooth power Normal +9 / Strong +20 dBm,
  ask for fingerprint on opening (off by default), forget this coach).
- **Missing data** reads "--", never a remembered value, and a lost link says NO CONNECTION, as
  on the panels (#133).
- **Build:** Gradle, with a CI job for unit tests and a debug APK (new lane; the heavy lane
  stays as is).

## 9. Stages

Each stage is its own issue, branch and PR; the coach works after every one.

| Stage | What | Proves |
|---|---|---|
| **0** | Range test: a hub build that only advertises, and a BLE scanner app on your phone walked round the coach | the stool room reaches the bedroom, the cab and outside |
| **1** | Hub on CAN at `0x86`, listening only; then transmitting a test command | no address clash, G6 traffic unchanged, the hub's tables match `mid_coach` |
| **2** | `phone_link` + hub Bluetooth service: pairing window, passkey on `main_cabinet`, app secret, lights and readings. Tested with a generic BLE app (nRF Connect) before any Android code | security and messages, without the app |
| **3** | Android app v1: lights, tanks, valves, climate, power (valves view-only, owner's choice) | the whole loop on your phone |
| **4** | Updates over Bluetooth beside Wi-Fi; `remote_flash.py --ble` | speed, resume, same trust |
| **5** | Remove the Wi-Fi access point and `hub_web.c`; docs sweep | one radio protocol for updates |

## 10. #143 (hub joins internet Wi-Fi): closed

An internet Wi-Fi connection on the hub would move its radio off the shared ESP-NOW channel 1,
which breaks every signed link (CLAUDE.md, *All nodes must share one channel*). With the phone
connected, the phone can pass the time (`TIME`, in this spec) and later weather to the hub over
Bluetooth. **#143 is closed in favour of that, and #144 (weather page) becomes a later stage of this
epic.**

## 11. Risks

| Risk | Mitigation |
|---|---|
| Phone range from the stool room is too short | Stage 0 measures it first; an external antenna or moving the hub are the options |
| Bluetooth and ESP-NOW on one radio slow the update relay or the valve link | transfers never overlap (§7); stage 2 and 4 tests watch ESP-NOW counters with a phone connected |
| A second CAN talker on the G6 bus | quiet start, `0x86` already reserved and checked by `check_panels.py`, the 2026-11 survey found no clash; stage 1 compares G6 traffic before and after |
| Hub RAM with CAN + BLE + ESP-NOW (+ Wi-Fi until stage 5) | measured at each stage; PSRAM for buffers, as on the gateway |
| Windows Bluetooth is slow or unreliable for uploads | stage 4 keeps HTTP until BLE is proven; USB always works |
| Android Bluetooth differs by phone maker | tested on your phone first; the app reconnects by itself and shows NO CONNECTION meanwhile |
| A bad app opens a valve | the hub enforces the valve rules (§5.4), not the app |

## 12. Test plan

### Host tests (CI, `-Wall -Wextra -Werror`)
- `phone_link`: every message round-trips; short, long and unknown messages are refused.
- App secret: the right answer passes; a wrong one fails; a replayed answer to an old challenge
  fails; setting a secret is refused more than 10 minutes after pairing or when one is already set;
  commands before a right answer are refused.
- Valve token: confirm at 0.39 s and at 5.01 s fails, at 0.4-5 s passes, a second use fails, a
  token for the other valve fails, OPEN while not sensed closed is refused, CLOSE always passes.
- Upload: offsets out of order, a gap, a repeat, and resume after a drop.
- **Shared vectors**: the C tests write `phone_link_vectors.json`; the Kotlin tests decode the
  same bytes and must agree, including every `firefly_dgn` layout.

### Stage 0 (at the coach, about 15 minutes)
- Signal strength and whether the scanner app connects from: the bedroom, the bed, the cab, the
  patio at 5 m, and the basement bays. Recorded in the issue.

### Stage 1 (CAN)
- The device-connect checklist on the hub.
- 10 minutes of bus capture before and after the hub joins: G6 frame rates unchanged; no frame
  from `0x86` until the G6 has been heard; none from any other address.
- The hub's light and tank tables match what `mid_coach` shows.
- A test light command from the hub (over USB) switches a light, and all three panels follow.
- Bus-off: unplug and replug the hub's CAN cable; it recovers with no other device affected.

### Stage 2 (Bluetooth, nRF Connect on your phone)
- Not bonded, window closed: connecting and pairing are refused.
- ADD PHONE on `main_cabinet`: the passkey shows; a wrong passkey fails; the right one bonds;
  the window closes after one device or 2 minutes.
- After bonding: reconnect with no dialog; commands refused before the right answer; a wrong
  answer ends the connection.
- A light command switches the light; status arrives when a wall switch is used.
- FORGET PHONES: the phone can no longer connect and must pair again.
- Bluetooth power: switch Normal (+9) and Strong (+20) from the phone; the signal seen by nRF Connect
  changes by about 11 dB at once, the level survives a hub restart, and a connection without the right answer cannot change it.
- With the phone connected and streaming: an update relay to `mid_coach` runs at its normal
  speed, and the gateway's ESP-NOW counters show no new failures.
- Hub RAM figures recorded.

### Stage 3 (the app, on your phone)
- Cover screen and unfolded: every screen usable on both; fold and unfold mid-use keeps the
  screen and the connection; a half-folded posture splits at the hinge. Also checked in the
  emulator at a small phone size (5.4") and a tablet size.
- Every light, inside and outside, tap and hold-to-dim; ALL LIGHTS on and off; wall switches
  reflected within a second; the app and all three panels agree.
- Tanks, battery, shore, solar and climate match the panels; a thermostat change confirms
  (amber, then white) and the thermostat's own display agrees.
- Valves: OPEN needs two taps in the window; CLOSE one; a valve moved with the wall rocker shows
  on the phone.
- Walk out of range and back: NO CONNECTION, then reconnect without a dialog.
- Fingerprint setting on: the app asks when opened; off: it opens straight to the controls.
- Gateway unplugged: lights and tanks still work; battery, shore, solar and climate read "--".

### Stage 4 (updates over Bluetooth)
- `remote_flash.py --ble` updates `mid_coach`, `bedroom_remote`, `main_cabinet`, the gateway and
  the hub itself, with the laptop on its normal network throughout.
- Upload speed recorded per device; total time compared with Wi-Fi.
- Drop the link mid-upload (turn the laptop's Bluetooth off for 10 s): it resumes.
- Window closed: refused. Unsigned or wrongly signed image: refused before anything is written.
  A deliberately bad image: rolls back and the hub reports it, as today.

### Stage 5 (Wi-Fi removed)
- Two more Bluetooth updates after the removal; hub RAM figures recorded; `fireflyupdate` no
  longer visible from the laptop; docs sweep done (README, FLASHING, SYSTEM diagram, SECURITY,
  CLAUDE.md, CHANGELOG).

## 13. Answered (2027-01-01)

1. NimBLE on the hub: yes.
2. #143 closed; #144 folds into this epic.
3. Test phone: Samsung Galaxy Z Fold 8, cover and unfolded screens. Installed by USB debugging with
   `adb` (already on the laptop). The Android build tools are installed; a JDK and the Gradle
   wrapper are added when stage 3 starts.
