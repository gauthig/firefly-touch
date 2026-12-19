# Panel registry: allocated indices and RV-C source addresses

**This file is the allocation record for `PANEL_INDEX`.** Every device that transmits
on the coach's RV-C bus needs its own source address, and a panel's is
`0x80 + PANEL_INDEX` (`main/panel_config.h`). Two devices on one address cause CAN
faults that are hard to diagnose: both seem to work, then now and then lose frames.

`tools/check_panels.py` checks this file against `panels/*.h`, and CI runs it on every
push. A panel header without a row here fails the build.

## Allocated

| `PANEL` value | Index | Source addr | Board | On-screen name | Location / role |
|---|---|---|---|---|---|
| `mid_coach` | 0 | `0x80` | `4_3b` | MID COACH | Mid coach wall, replaces Entegra SW2-E8 (p/n 0291135 / 75570). On CAN; also holds the valve node's ESP-NOW link until the valves move to the gateway |
| `bedroom_remote` | 2 | `0x82`† | `4_3b` | BEDROOM | Bedroom. Wireless, no CAN wiring; reaches the coach through the gateway |
| `main_cabinet` | 3 | `0x83` | `lcd7b` | MAIN CABINET | Main cabinet. Waveshare 7B, 1024×600 landscape. CAN only |
| `hvac_panel` | 4 | `0x84`† | `4_3b` | HVAC | **Retired and unplugged.** It held the thermostat's Bluetooth link, which is now on the gateway. Kept as a fallback until epic #98 step E |

**Next free index: 6** (source address `0x86`), counted across the panels above *and*
the headless CAN nodes below.

Index **1** (`0x81`) was never put on a device and may be used; if you do, add the row
and leave *Next free index* alone. `check_panels.py` works that number out as the
highest allocated index plus one. Index 4 stays retired.

† `bedroom_remote` and `hvac_panel` have no CAN wiring (`PANEL_HAS_CAN 0`), so they
never use their address on the bus. They still get an index, so that one table covers
every panel.

## Headless CAN nodes

Devices with no screen that **transmit on the RV-C bus**, so they take addresses from
the same range. Each is its own ESP-IDF project, and its source address is a Kconfig
default that `check_panels.py` compares with this table.

| Node | Index | Source addr | Project | Role |
|---|---|---|---|---|
| `gateway` | 5 | `0x85` | `gateway/` | Stool-room RV-C gateway (epic #98): holds all six BLE links, publishes the custom DGNs `0FFC0`–`0FFCF`, bridges lights and thermostat for the wireless panels |

**Addresses the coach's own equipment uses.** Never allocate these;
`check_panels.py` rejects them: `0x8F` the Firefly G6, `0x9C`–`0x9F` the factory wall
switches (`0x9F` also sends the light master), `0xAF` the SeeLevel tank monitor. Those
are indices 15, 28–31 and 47.

## Nodes that aren't on CAN

These have no source address, so no row above. Each is its own ESP-IDF project, and
each must use the same `FIREFLY_ESPNOW_CHANNEL` as every other ESP-NOW node.

| Node | Project | Hardware | Talks |
|---|---|---|---|
| Dump-valve node | `valves/` | Waveshare ESP32-S3-ETH-8DI-8RO | ESP-NOW |
| Basement Bluetooth proxy, **retired and unplugged** | `proxy/` | Classic ESP32 | BLE, ESP-NOW broadcast |

See [../docs/SYSTEM.md](../docs/SYSTEM.md) and
[../docs/DRAINMASTER-VALVES.md](../docs/DRAINMASTER-VALVES.md).

## Boards

The **Board** column names the board support file (`components/board/board_<board>.c`)
and must match the `PANEL_BOARD_<panel>` mapping in the root `CMakeLists.txt`. Panels
missing from that mapping get `4_3b`. `check_panels.py` checks that the two agree.

The board follows from the panel instead of being passed on the command line because a
mismatch gives no error: the 7-inch boards put CAN on GPIO20/19, where the 4.3B has
RS485, so a panel built for the wrong board boots, lights up and never sees the bus.

## Naming

- A name ending in **`_remote`** is a wireless panel with no CAN wiring. It talks to
  the gateway by ESP-NOW.
- Any other name is a panel wired to the RV-C bus. (`hvac_panel` was the one
  exception, and it is retired.)

## Rules

1. **Changing an existing panel** (new buttons, labels, instances): keep its index.
   Only its header changes; this file needs no new row.
2. **Adding a panel**: take the next free index, add a row here, and copy
   `panels/TEMPLATE.h` to `panels/<name>.h`.
3. Never reuse or renumber the index of a panel that has been installed, even if it
   is out of the coach for now.
4. Keep indices below 15, so that none reaches the coach's own addresses.

The bus survey of 2026-11 found nothing else transmitting from `0x80`–`0x8E` on this
coach. On a different coach, check first with a sniffer build; see
[../docs/FLASHING.md](../docs/FLASHING.md#bench--sniffer-builds).
