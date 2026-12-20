# System architecture

Every device this project talks to, and how each one is reached. This describes
version 2, where one gateway stands between the coach's Bluetooth devices and
everything else (epic [#98](https://github.com/gauthig/firefly-touch/issues/98)).

Three rules shape it:

- **The RV-C bus is the shared state.** Lights and tanks need no hub: each panel on
  the bus sends commands and reacts to status frames, exactly like the factory
  switches.
- **One gateway for everything that isn't on the bus.** The batteries, shore-power
  monitor, solar controller and thermostat speak only Bluetooth, and most of them
  accept one connection at a time. The gateway holds those six links and publishes
  the readings.
- **Two kinds of panel.** A *CAN panel* takes everything from the bus. A *wireless
  panel* takes everything from the gateway by ESP-NOW. No panel runs Bluetooth.

If the gateway stops, the CAN panels still control lights and show tanks. Battery,
shore, solar and climate go blank everywhere, and the wireless panel loses its
lights too.

## Architecture

```mermaid
graph TB
    subgraph rvc["RV-C bus: CAN 2.0B, 250 kbps, 29-bit extended IDs"]
        G6A["Firefly G6A · 0x8F<br/>multiplex controller<br/><i>drives every load</i>"]
        SEE["Garnet SeeLevel II 709-RVC · 0xAF<br/>tank monitor<br/><i>fresh / grey / black</i>"]
        FSW["Factory switch panels<br/>0x9C to 0x9F"]
    end

    GW["<b>gateway</b> · 0x85<br/>ESP32-S3 RS485-CAN, headless<br/><i>stool room, next to the G6</i>"]
    MID["<b>mid_coach</b> · 0x80<br/>4.3-inch panel<br/><i>CAN only, no Wi-Fi</i>"]
    MAIN["<b>main_cabinet</b> · 0x83<br/>7-inch panel<br/><i>CAN only, no Wi-Fi</i>"]
    BED["<b>bedroom_remote</b><br/>4.3-inch panel<br/><i>wireless, no CAN</i>"]
    VALVE["<b>valve node</b><br/>ESP32-S3 relay board, headless<br/><i>in the basement bay</i>"]

    ET["Micro-Air EasyTouch 355<br/>3-zone thermostat"]

    subgraph bay["Basement bay"]
        BAT["3 x Vatrer 300 Ah packs<br/>JBD BMS"]
        WD["Hughes Power Watchdog Gen 1<br/><i>shore inlet</i>"]
        SOL["Renogy MPPT controller"]
        VGY["Grey dump valve"]
        VBK["Black dump valve"]
    end

    FSW === G6A
    G6A === GW
    G6A === MID
    G6A === MAIN
    SEE === GW
    SEE === MID
    SEE === MAIN

    GW ==>|"custom DGNs 0FFC0 to 0FFCF<br/>battery, shore, solar, climate, valves"| MID
    GW ==>|"custom DGNs 0FFC0 to 0FFCF"| MAIN
    MAIN ==>|"0FFCA thermostat, 0FFCE valve commands"| GW
    MID ==>|"0FFCE valve command"| GW

    GW <-.->|"ESP-NOW, signed<br/>lights, climate, tanks, power"| BED
    GW <-.->|"ESP-NOW, signed<br/>valve command + position"| VALVE

    GW -->|"BLE, 3 links"| BAT
    GW -->|BLE| WD
    GW -->|BLE| SOL
    GW -->|"BLE, connect-poll-release"| ET

    VALVE -->|"4 relays + 1 sensor each"| VGY
    VALVE --> VBK

    classDef panel fill:#0D1B3A,stroke:#5DADE2,color:#EDE4D3
    classDef coach fill:#1A1F2E,stroke:#8A8375,color:#EDE4D3
    class GW,MID,BED,MAIN,VALVE panel
    class G6A,SEE,FSW,BAT,WD,SOL,VGY,VBK,ET coach
```

Double lines are the shared RV-C bus, dashed lines are ESP-NOW, and plain lines are
Bluetooth or direct wiring.

**Valves go through the gateway.** A wired panel puts a valve command on the bus, the
gateway passes it to the valve node by signed radio, and the position comes back the same
way. ⚠️ The valve node is flashed last. Until then it speaks the old format, the gateway
doesn't hear it, and the panels read **NO STATUS** for both valves. The factory switches
work throughout.

## Equipment

### Built by this project

| Device | Hardware | Role | Talks |
|---|---|---|---|
| **`gateway`** | Waveshare ESP32-S3-RS485-CAN, external antenna | Headless, in the stool room. Holds all six Bluetooth links, publishes them as custom DGNs, passes lights and thermostat commands for the wireless panel, and valve commands from the wired ones. Own project: `gateway/`. | RV-C CAN, BLE (6 links), ESP-NOW |
| **`mid_coach`** | Waveshare ESP32-S3-Touch-LCD-4.3B | Lights, tanks with dump valves, power. | RV-C CAN only |
| **`main_cabinet`** | Waveshare ESP32-S3-Touch-LCD-7B (1024×600) | Home dashboard, floor-plan lights, outside lights, climate, power, solar, tanks. | RV-C CAN only |
| **`bedroom_remote`** | Waveshare ESP32-S3-Touch-LCD-4.3B | Lights, climate, power. No CAN wiring. | ESP-NOW (signed) |
| **valve node** | Waveshare ESP32-S3-ETH-8DI-8RO | Headless, in the bay. Drives the two dump valves and reports their position from reed sensors, so a valve moved with the wall rocker shows too. Relay interlock and an independent 2 s cut-off. Own project: `valves/`. | ESP-NOW |

**Retired, code kept until the cleanup in [#124](https://github.com/gauthig/firefly-touch/issues/124):**

| Device | Was | Replaced by |
|---|---|---|
| `hvac_panel` (4.3B) | Panel holding the EasyTouch link | `gateway` |
| Basement proxy (classic ESP32, `proxy/`) | Held the battery, Watchdog and solar links | `gateway` |

⚠️ Keep both unplugged. Most of the Bluetooth devices accept one connection at a
time, so a retired node that is powered takes links away from the gateway.

Panel boards: ESP32-S3-WROOM-1, 16 MB flash / 8 MB octal PSRAM, GT911 touch on I²C,
TJA1051 CAN transceiver, 7–36 V input. The 4.3B panels are 800×480 turned to
portrait; the 7B runs landscape.

⚠️ **The two board types put CAN on different pins.** The 4.3B uses GPIO15/16. The 7B
uses GPIO20/19, which it shares with native USB through an IO-expander switch, so
that board's USB port stops working once CAN starts; flash and monitor it over its
UART port. A wrong-board build looks healthy with a permanently silent bus, so
`BOARD` is derived from `PANEL` in the root `CMakeLists.txt`.

RV-C source address is `0x80 + index`; allocations are in
[`panels/REGISTRY.md`](../panels/REGISTRY.md). `bedroom_remote` holds an index
although it never transmits on CAN: one table covers every panel.

### Coach equipment we talk to

| Device | Interface | Notes |
|---|---|---|
| **Firefly Integrations G6A** | RV-C, `0x8F` | Drives every light and load. Panels send `DC_DIMMER_COMMAND_2` and listen for `DC_DIMMER_STATUS_3`. |
| **Garnet SeeLevel II 709-RVC** | RV-C, `0xAF` | Broadcasts `TANK_STATUS` for 3 sensors. Read-only. |
| **Factory switch panels** | RV-C, `0x9C`–`0x9F` | Untouched. They stay in step with ours because both react to the same status frames. |
| **3 × Vatrer 300 Ah LiFePO4** | BLE (JBD/Xiaoxiang BMS) | Wired in parallel. Each BMS is its own Bluetooth device. |
| **Hughes Power Watchdog Gen 1** | BLE | Shore-power monitor. Receive-only. |
| **Renogy MPPT controller** | BLE (`BT-TH-` module) | Solar. Read-only, Modbus carried over BLE. |
| **Micro-Air EasyTouch 355** | BLE (JSON) | 3-zone thermostat, read and controlled. No BLE pairing; it wants the account password. |
| **2 × DrainMaster Premium valves** | 12 V motor + reed sensor | Grey and black, PN 5197. Our relays sit in parallel with the factory rockers, which still work. See [DRAINMASTER-VALVES.md](DRAINMASTER-VALVES.md). |

## Communication paths

### RV-C: CAN 2.0B, 250 kbps, 29-bit IDs

| DGN | Name | Panels | Use |
|---|---|---|---|
| `0x1FEDB` | `DC_DIMMER_COMMAND_2` | send | instance, level 0–200, command |
| `0x1FEDA` | `DC_DIMMER_STATUS_3` | receive | instance, level, on/off |
| `0x1FFB7` | `TANK_STATUS` | receive | instance, level, resolution |
| `0x0FFC0`–`0x0FFCF` | our own block | receive, plus two commands | battery, shore, solar, climate, valves, gateway heartbeat; layouts in [RVC-CUSTOM-DGNS.md](RVC-CUSTOM-DGNS.md) |

**Invariant:** a light button shows what the bus reports, never what you just
pressed.

The bus is nearly idle: about 0.5 % loaded before the gateway, which adds roughly
5 frames a second. The G6 ignores our block; the test is in
[BUS-SURVEY.md](BUS-SURVEY.md).

### ESP-NOW: 2.4 GHz, channel 1

**Signed frames** carry everything between the gateway, the wireless panel and the valve
node: light commands and status, thermostat commands and zones, tanks, battery, shore,
solar, and valve commands and positions.

- Every frame has a 64-bit tag made with one **network key** that all nodes of the
  coach share. A receiver acts on any frame whose tag checks out, so a new wireless
  panel needs the key and nothing else.
- The tag covers the sender's address and a counter, so a recorded frame cannot be
  played back later.
- The frames are readable by anyone in range. They cannot be forged without the key.
- ⚠️ The key in this repository is a public test value. Set your own:
  [FLASHING.md](FLASHING.md#the-esp-now-network-key-set-your-own-never-commit-it).

Signed frames are broadcasts, so the radio does not retry them. Anything that must
arrive is sent again by the application: a light tap once if no status follows, a
thermostat change every 5 s until the thermostat confirms it. A valve command is sent
every 150 ms until the valve node answers, for 1.5 seconds at most, and the node acts on
it once. A newer command replaces an older one, so a late OPEN can't undo a CLOSE.

**The older encrypted format** is gone from every current firmware. Only the retired
devices still contain it.

⚠️ Every ESP-NOW node must use the same Wi-Fi channel. A mismatch gives no error; the
nodes simply never hear each other.

### BLE: all held by the gateway

| Link | Service | Behaviour |
|---|---|---|
| 3 × battery BMS | `0xFF00` | Polled every 30 s; 20 s is the enforced floor, because JBD units misbehave when polled faster |
| Power Watchdog | `0xFFE0` | Streams about once a second, no polling. The unit's address is pinned, since a neighbour's Watchdog matches the name test |
| Renogy MPPT | Modbus over BLE | Polled every 30 s, found by its exact name |
| EasyTouch | JSON over BLE | Connect, read, release every 30 s, so the phone app can still get in |

While the gateway is connected to a battery or the Watchdog, your phone app cannot
be. `components/ble_host` shares the one Bluetooth stack between the four clients
and queues their connection attempts, because the radio can only make one at a time.

### RS-485 between battery packs: not used

The Vatrer packs daisy-chain over RS-485, which is how a vendor display on one
battery can show all three. This project isn't wired into that. Each BMS knows only
itself, so the bank total is worked out in our firmware (`jbd_bms_combine()`).

## Memory budget

Flash is comfortable everywhere. **RAM is the limit that has caused failures.**

### Flash: image size against a 4 MiB partition

From the builds of 2026-12-19. There is one app partition and no OTA slot.

| Device | App image | Free |
|---|---|---|
| `main_cabinet` v2.05 | 964,224 B (0.92 MiB) | 77 % |
| `mid_coach` v2.07 | 916,768 B (0.87 MiB) | 78 % |
| `bedroom_remote` v2.05 | 1,467,200 B (1.40 MiB) | 65 % |
| `gateway` v2.05 | 1,152,688 B (1.10 MiB) | 73 % |
| valve node | 766,304 B (0.73 MiB) | 76 % of 3 MiB |
| `hvac_panel` v2.01 (retired) | 1,554,320 B (1.48 MiB) | 63 % |

`main_cabinet` and `mid_coach` are the small ones because they have no Wi-Fi code at all.

### RAM: free on the hardware

Read from each device's boot log. **The v2 panels have not been flashed yet**, so
these are the last measured versions; capture them again when v2 goes on.

| Device | Internal RAM free | PSRAM free | Measured |
|---|---|---|---|
| `mid_coach` | 183,011 B | 3,678,100 B | v2.07, 2026-12-19 |
| `bedroom_remote` | 142,455 B | 3,126,440 B | v2.05, 2026-12-19 |
| `main_cabinet` | 156,939 B | 4,840,724 B | v2.05, 2026-12-19 |
| `gateway` | 109,459 B, lowest 76,520 B | 8,288,252 B | v2.04, 90 s after start with 6 links, 2026-12-19 |

On the gateway, Wi-Fi costs about 120 KB of internal RAM. Anything large added there
should go in PSRAM.

The 7B hands the display's two frame buffers to LVGL directly, so it allocates no
separate drawing buffers. Do not enlarge its CPU caches to speed up the display: that
overran internal RAM and caused a boot loop.

### LVGL heap

LVGL draws from its own fixed pool. ⚠️ **When the pool fills, the renderer hangs
instead of failing cleanly**, which looks like a frozen panel with blank readouts.

| Panel | Pool | Peak in the simulator | Spare |
|---|---|---|---|
| `main_cabinet` | 128 KiB internal + 192 KiB PSRAM | 207,312 B | about 120 KB |
| `mid_coach` | 128 KiB | 68,320 B | about 62 KB |
| `bedroom_remote` | 128 KiB | 76,704 B | about 54 KB |

The peaks come from a 64-bit build, where pointers are twice the size. The same
screens in the 32-bit browser simulator peak at 140,180, 42,392 and 48,700 B, so the
real devices should sit well below the table.

⚠️ Measure again after adding a screen. The desktop simulator does not catch this by
itself, because it normally uses an unlimited heap. Set `sim/lv_conf.h` to
`LV_STDLIB_BUILTIN` with the firmware's pool size, replay a tap sequence, and put the
file back. The browser simulator uses the real pool sizes and reports the peak; see
[sim/web/README.md](../sim/web/README.md).

⚠️ ESP-IDF reads `sdkconfig.defaults` only when a build has no `sdkconfig` yet. To
change the pool in an existing build directory, edit its `sdkconfig` in place.
Regenerating the file wipes the network key.

## Deliberate limits

- **No cloud, no internet, no over-the-air updates.** Updates are by USB only, by the
  owner's decision. See [FLASHING.md](FLASHING.md).
- **The Watchdog cannot be told to switch power.** Nobody has worked out the Gen 1
  command format, and the unit ignores writes.
- **The dump valves have no full-open sensor.** The reed senses *fully closed* only,
  so closing is confirmed and opening is a timed run under a hard 2 s limit. "Open"
  on a panel means "not closed".
- **All lights means inside lights.** MASTER, ALL LIGHTS and the *N on* button all send
  each inside light its own on or off, 100 ms apart, and leave the outside lights alone.
  On means full brightness. The coach's own LIGHT MASTER rocker is separate: it works on
  groups and restores remembered levels. Its frames are in
  [instance_map.yaml](instance_map.yaml) under `light_master`.

## After a power cut, and when something goes quiet

**Tested on the coach 2026-12-19:** main switch off and on, and everything was running again after about 15 seconds,
Bluetooth links included. ⚠️ **The valve node is on a different 12 V supply and stays on**, so the main switch does
not restart it. From gateway v2.05 the gateway does that instead
([#137](https://github.com/gauthig/firefly-touch/issues/137)): after each start of its own it asks the valve node to
restart. Details: [DRAINMASTER-VALVES.md](DRAINMASTER-VALVES.md#restart-by-the-gateway).

The main switch powers the G6, the panels and the gateway together, so they start in no
fixed order.

- **The gateway sends nothing on the bus until it has heard the G6**, which announces
  itself every second. Panels only listen at start-up; they send when someone taps.
- **A quiet bus is not a fault.** Only a controller that has dropped off the bus is
  restarted: after 1, 2, 5, 10 and 30 seconds, then every minute for as long as it
  takes (`components/can_recovery`).
- **Lights correct themselves.** The G6 repeats the lights that are on, and reports any
  change at once.
- **Silence is shown.** A wired panel says NO CONNECTION after 5 seconds without the G6,
  the wireless one after 60 seconds without the gateway. Tanks blank after 60 seconds,
  and the valve controller is called offline after 60.
- **A Bluetooth device that answers and then stalls** is dropped after 20 seconds and
  tried again, so one battery can't hold up the others.
