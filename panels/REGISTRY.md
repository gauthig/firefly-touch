# Panel registry — allocated indices and RV-C source addresses

**This file is the allocation record for `PANEL_INDEX`.** Every panel on the
coach's RV-C bus must have a unique index, because the source address is
derived from it as `0x80 + PANEL_INDEX` (`main/panel_config.h`). Two panels
sharing a source address causes CAN arbitration faults that are miserable to
diagnose from symptoms — the panels appear to work, then intermittently miss
or corrupt frames.

`tools/check_panels.py` validates this file against `panels/*.h` on every CI
run. If you add a panel header without adding a row here, CI fails.

## Allocated

| `PANEL` value | Index | Source addr | Board | On-screen name | Location / replaces |
|---|---|---|---|---|---|
| `mid_coach` | 0 | `0x80` | `4_3b` | MID COACH | Mid coach wall — Entegra SW2-E8 (p/n 0291135 / 75570); ESP-NOW bridge/router to the remotes |
| `bedroom_remote` | 2 | `0x82`† | `4_3b` | BED REMOTE | No CAN wiring — relays to `mid_coach` over ESP-NOW, see below |
| `main_cabinet` | 3 | `0x83` | `lcd7b` | MAIN CABINET | Main cabinet — Waveshare 7B 1024×600 landscape, side-nav rail (Climate / Power / Solar / Tanks / Lights) |
| `hvac_panel` | 4 | `0x84`† | `4_3b` | HVAC | Stool room, at the Firefly G6 (ex-`hvac_capture`, COM23). No CAN. Holds the EasyTouch thermostat BLE link and is the coach's **thermostat bridge**: broadcasts each zone (`ESPNOW_TELEM_HVAC`) and accepts `ESPNOW_FRAME_HVAC_CMD` from `bedroom_remote` / `main_cabinet` (its `FIREFLY_ESPNOW_RX_PEER_MAC_1/_2`), feeding them to the local client. Sends no unicast itself. Menu → Thermostat / Power / Batteries / Tanks. See [../docs/EASYTOUCH-THERMOSTAT.md](../docs/EASYTOUCH-THERMOSTAT.md). |

**Next free index: 6** (source address `0x86`) — counted across the
panels above *and* the headless CAN nodes below.

Index **1** (`0x81`) is unused and free to claim — it was never assigned to a
flashed panel. `tools/check_panels.py` derives *Next free index* as the
highest allocated index (panels and headless nodes) + 1, so a new panel
normally takes 6; deliberately
reusing 1 is fine (bump nothing, just add the row).

† `bedroom_remote` and `hvac_panel` both have `PANEL_HAS_CAN 0`
(`panels/*.h`) — they never transmit on the CAN bus, so `0x82` / `0x84` are
never actually claimed as source addresses. The index is still allocated
from this table because it doubles as the panel's ESP-NOW / node identity;
one allocation table stays authoritative for every panel regardless of role.
(`hvac_panel` sends no unicast at all — it is a bridge that only *receives*
thermostat commands and broadcasts telemetry.)

## Headless CAN nodes

Nodes with no display that still **transmit on the RV-C bus**, so they need
a source address from the same space as the panels. Each is its own ESP-IDF
project; its source address is a Kconfig default that
`tools/check_panels.py` checks against the row here.

| Node | Index | Source addr | Project | Role |
|---|---|---|---|---|
| `gateway` | 5 | `0x85` | `gateway/` | Stool-room RV-C gateway (epic #98): holds all six BLE links, publishes the custom DGNs `0FFC0`–`0FFCF`, bridges lights and thermostat for the wireless panels |

**Addresses the coach's own equipment uses** — never allocate these
(`check_panels.py` rejects them): `0x8F` the Firefly G6, `0x9C`–`0x9F` the
factory wall switches (`0x9F` also sends the light master), `0xAF` the
SeeLevel tank monitor. That is indices 15, 28–31 and 47.

## Boards

The **Board** column names the display-board component
(`components/board_<board>`), and must match the `PANEL_BOARD_<panel>`
mapping in the root `CMakeLists.txt`; panels absent from that mapping get
`4_3b`. `tools/check_panels.py` checks the two agree.

Board is derived from the panel rather than passed on the command line
because the mismatch fails **silently**: the Waveshare 7" puts CAN on
GPIO20/19, where the 4.3B has RS485, so a panel built for the wrong board
boots, lights up, and never sees the bus.

## Naming convention

- A panel whose `PANEL` value ends in **`_remote`** is an **ESP-NOW device**:
  no RV-C CAN wiring. It reports to the Mid Coach bridge.
- A panel **without** `_remote` in its `PANEL` value is **hardwired to the
  RV-C CAN bus**.
- `mid_coach` is the **ESP-NOW router/bridge** between the RV-C bus and all
  remote panels (`PANEL_IS_BRIDGE 1`).

### ESP-NOW-only nodes are not allocated here

Headless nodes that never transmit on CAN have no RV-C source address, so
they get no row in either table. (The gateway does transmit, which is why it
is in *Headless CAN nodes* above.) Each is its own ESP-IDF project:

| Node | Project | Hardware | Talks |
|---|---|---|---|
| Bluetooth proxy basement | `proxy/` | ESP32-D0WD-V3 (classic) | BLE ×5, ESP-NOW broadcast |
| Dump-valve controller *(scaffold merged, control unmerged — issue #64)* | `valves/` | Waveshare ESP32-S3-ETH-8DI-8RO | ESP-NOW unicast |

They are still ESP-NOW participants and must share
`FIREFLY_ESPNOW_CHANNEL` with every panel. See
[../docs/SYSTEM.md](../docs/SYSTEM.md) and
[../docs/DRAINMASTER-VALVES.md](../docs/DRAINMASTER-VALVES.md).

## Rules

1. **Updating an existing panel** (new buttons, renamed labels, changed
   instances): keep its current index and source address. Editing the existing
   header is the whole change — this file does not need a new row.
2. **Adding a new panel**: take the next free index above, add a row here, and
   copy `panels/TEMPLATE.h` to `panels/<name>.h`.
3. Never reuse or renumber an index of a panel that has been flashed and
   installed, even if it is temporarily removed from the coach.
4. Indices must stay within the RV-C user address range. `0x80`–`0xF9` is
   available, so indices 0–121 are usable — practical limit is the coach.

> ⚠️ Addresses here are **assumed free**, not verified. Before putting the
> first panel on the live bus, run a sniffer-mode build and confirm nothing
> already transmits from `0x80`+. See [../docs/FLASHING.md](../docs/FLASHING.md).
