# Screen samples

Every image below is a capture from the built-in PC simulator (`sim/`),
which compiles the **real** UI sources against the same LVGL version the
firmware uses. They are not mockups.

Most panels run **portrait, 480×800** — their physically-landscape
800×480 LCD is rotated 90° in `board_4_3b.c`. `main_cabinet` is the
exception: its Waveshare 7B panel runs unrotated, so it is **landscape,
1024×600** (it was an 800×480 non-B 7" until the issue #66 swap). Either way
the layout code sizes itself off the LOGICAL resolution and the simulator
matches it (via `PANEL_LOGICAL_W/H`), so captures show what the hardware
shows.

Regenerate them with:

```powershell
cd sim
.\build.ps1 -Panel bedroom_remote -Shot out.bmp -Screen2
.\build.ps1 -Panel main_cabinet -Shot out.bmp -Section LIGHTS
```

`-Section` taps a section button by name before the capture, which is how a
side-nav panel's sections are reached. It takes a comma-separated sequence
(`-Section "TANKS,GREY CLOSED"`) to reach a control *inside* a section —
a hidden widget can't be hit-tested, so the section has to be opened first.

---

## `mid_coach` — "MID COACH"

Replaces the Entegra SW2-E8 panel. CAN-connected, the ESP-NOW bridge for the
remote panels, and — since issue #57 — a display for the proxy's telemetry
too. Four screens.

| Lights | Tank levels |
|---|---|
| ![mid_coach lights](images/mid-coach-lights.png) | ![mid_coach tanks](images/mid-coach-tanks.png) |

| Battery bank | Shore power |
|---|---|
| ![mid_coach battery](images/mid-coach-battery.png) | ![mid_coach shore](images/mid-coach-shore.png) |

**Lights.** A 2×5 grid. A lit button means a `DC_DIMMER_STATUS_3` frame from
the bus says that load is on — never that you pressed it. The amber bar is
the reported brightness level. The bottom row navigates to the two telemetry
screens; the buttons are smaller than they used to be simply because
`build_button_grid()` derives its row count from the button count, so going
from 8 entries to 10 re-sized the grid on its own.

**Tank levels**, fed by the Garnet SeeLevel II over `TANK_STATUS`. The status
bar carries a Grey/Black summary that turns amber at 80 % and blinks red at
89 %, where it also pins the backlight on — a "go empty the tank" alert
should not dim out of view.

The **GREY and BLACK controls beneath the gauges drive the real dump valves**
(issue #64, hardware-verified 2026-10-16), through the valve node over
encrypted ESP-NOW. Their state comes only from the valve node's **reed
sensors**, never from the tap, so a valve moved with the wall rocker shows up
too. Three states: **closed**, **open** (red — it means *not closed*; the reed
leaves its closed position early in the stroke, so this is not "fully open"),
and **unknown** (no recent report from the node, or a CLOSE that never reached
the sensor). **A tap toggles on the sensed state and never repeats it:** a valve
that reads closed arms ("TAP AGAIN TO OPEN" — tap again within 5 s to open it);
one that reads open, or unknown, closes on a single tap. If the valve is seen
leaving closed during the 5 s window the arm is dropped. The panel never
retries a command on its own.

⚠️ The third control, the **gravity/macerator selector, is still
deliberately inert**: it flips its own caption and sends nothing, because that
actuation isn't built. It is coloured like any other on-state rather than with
the warn colour on purpose — an alarm colour on a button that actuates nothing
would announce something that is not happening. (The capture above is the
simulator at `mid_coach` v1.02 with both valves reading closed; an open valve
turns its button red and an armed one turns amber with "TAP AGAIN TO OPEN".)

**Battery bank and shore power** arrive as ESP-NOW broadcasts from the
basement proxy. Being the bridge grants no special access to that data: it is
an ordinary broadcast, and `main.c` had to start registering the telemetry
callback for the bridge role before either screen could populate. The bank
carries the solar strip beneath it, same as `bedroom_remote`.

---

## `bedroom_remote` — "BED REMOTE"

No CAN wiring and no BLE. Since v1.02 (#115) it speaks only **signed** ESP-NOW
frames, and the stool-room **gateway** acts on them: light commands go onto the
bus, thermostat changes to its EasyTouch link. Light status, the battery bank,
solar, shore power and the thermostat zones all come back from the gateway the
same way. Four screens.

| Lights | Battery bank | Shore power | Thermostat |
|---|---|---|---|
| ![bedroom lights](images/bedroom-remote-lights.png) | ![battery bank](images/bedroom-remote-battery.png) | ![shore power](images/bedroom-remote-shore.png) | ![thermostat](images/bedroom-remote-thermostat.png) |

**Thermostat.** One card per zone: mode (tap for the picker), fan, inside
temperature and the active setpoint with -/+. Below them, **ALL COOL / ALL AQUA /
ALL OFF** (`PANEL_THERMOSTAT_ALL_ZONES`, #106) sets every zone's mode in one tap
and leaves each zone's setpoints alone; the button is lit when all zones are
already in that mode. A change shows amber until the thermostat's status
confirms it, and the panel re-sends it every 5 s until then (the gateway's
radio misses frames while it is busy with the thermostat's BLE session).

**Lights.** The status bar's right side shows a live shore-power summary
(volts and amps per line) broadcast by the basement BLE proxy, so the
pedestal is visible without navigating anywhere.

**Battery bank.** The three Vatrer 300 Ah packs are wired in *parallel*, so
this is deliberately **one combined reading**, not three gauges — the way
the coach's own Vatrer display presents it. The SOC arc is colour-banded
(green ≥50 %, amber 20–49 %, red <20 %), and "N of M" turns amber if a pack
drops off. Aggregation happens on the panel (`jbd_bms_combine()`) from
per-pack broadcasts, not on the proxy — there is no bank-level reading to
fetch from a BMS, and keeping the combining in one host-tested place is what
lets the per-pack detail popup stay honest.

**Solar shares that screen**, stacked underneath the bank rather than beside
it: the SOC arc alone is 210 px wide on a 480 px-wide portrait panel, so a
side-by-side row would squeeze both into uselessness. The solar strip takes a
fixed height and the bank keeps the rest. Same six readings as the 7" panel's
own SOLAR section below, in a tighter 3×2 grid.

**Shore power.** Line 1 / Line 2 volts, amps, frequency and watts, laid out
like the Hughes Autoformers phone app. Data arrives as an ESP-NOW broadcast
from the basement proxy — this panel has no BLE link to the Watchdog and
needs none. A 30 A pedestal reports one line, and the Line 2 column is
hidden rather than shown as zeroes.

### Pack detail

Tapping the battery bank readout opens a per-pack popup — MAC, SOC, volts,
amps and temperature for each slot, with offline packs called out in red.
This is the tool for telling which physical battery is which during bench
troubleshooting. The MACs shown are the panel's own Kconfig labels — the
real links live on the proxy — so set them to match if you want the rows
named; unset slots simply read `--` while still showing live values.

![pack detail popup](images/bedroom-remote-battery-detail.png)

---

## `main_cabinet` — "MAIN CABINET"

The Waveshare **7B (1024×600)** panel, and the only one in **landscape**.
Since v1.02 (#119) it opens on a colourful **home dashboard**; every other
screen has a **HOME** button top-left in the status bar. The side-nav rail it
used before is gone (`PANEL_HAS_HOME_DASHBOARD` replaces `PANEL_HAS_NAV_RAIL`).
The layout came from mockups built against photos of other coaches and the
Aspire 44W floor plan; the approved mockup is
[`docs/mockups/main_cabinet_redesign.html`](mockups/main_cabinet_redesign.html).

This panel uses a **larger UI variant** (`UI_METRICS_LARGE`,
`components/ui_common/include/ui_metrics.h`, gated to `BOARD == lcd7b`), so the
4.3B panels are unaffected.

**CAN-only** since v1.01 (#117): no Wi-Fi or ESP-NOW. Battery bank, shore
power, solar and the thermostat zones arrive as the stool-room gateway's
custom DGNs on the RV-C bus; thermostat changes go back as `0FFCA`.

### Home (the default screen)

Everything at a glance: tank levels, battery SOC ring with bank / shore /
solar, and the three climate zones. Along the bottom, one colour tile per
section plus **MASTER** (replays the factory LIGHT MASTER rocker). The
dashboard reads the same caches, with the same staleness rules, as the
full-size screens, so it can never show a reading they call stale.

![main cabinet home](images/main-cabinet-home.png)

### Lights — inside (floor plan)

A top view of the 44W, front cab on the right, driver side on top, with each
light drawn where it physically is. Lights with several fixtures (the four
Center Spots, the eight Bedroom Ceiling cans) show every fixture; tapping any
of them switches the whole load. Tap toggles, hold ramps, and a fixture turns
gold only when the bus reports the load on, the same as every other button.
**OUTSIDE** and **ALL LIGHTS** sit bottom-right. The geometry is panel data
(`PANEL_PLAN_RECTS` / `_ITEMS` / `_LIGHTS` in `panels/main_cabinet.h`), laid
out by `main/ui/ui_plan.c`.

![main cabinet lights](images/main-cabinet-lights.png)

### Lights — outside

Awnings, porch, under-slide, cargo bays, hitch/patio and motion, placed
around a coach outline.

![main cabinet outside](images/main-cabinet-outside.png)

### Climate

One card per zone plus the **ALL COOL / ALL AQUA / ALL OFF** row (#106). A
pending change shows amber and is re-sent every 5 s until the thermostat
confirms it.

![main cabinet climate](images/main-cabinet-climate.png)

### Power

Battery bank and shore power side by side.

![main cabinet power](images/main-cabinet-power.png)

### Solar

The Renogy MPPT controller: PV watts, volts and amps, battery volts, the
controller/battery temperatures and the charge state (which is what tells
"0 W, dark" from "0 W, battery full").

![main cabinet solar](images/main-cabinet-solar.png)

### Tanks

Each gauge in its own colour: fresh blue, grey slate, black brown. GREY and
BLACK turn orange at 80 % and red at 89 %. Under them, the dump-valve
OPEN / CLOSE controls are drawn but **inert** ("NOT CONNECTED YET") until
epic #98 step E puts valve control on the gateway.

![main cabinet tanks](images/main-cabinet-tanks.png)

---

## Notes on what you're seeing

- **Simulated values.** `sim/sim_stubs.c` drives synthetic tank, battery and
  shore-power data so every state is reachable without hardware, including
  a pack dropping offline and a tank reaching its blink threshold.
- **Dark theme throughout.** These are wall panels in a coach, frequently
  read at night. Idle dims to 20 % at 120 s and turns the backlight fully
  off at 300 s, at which point any secondary screen also returns to the
  panel's home section (the lights grid, except on `main_cabinet`, which
  goes back to POWER).
- **The tank gauge glass is a fixed size** inside a larger card, so it looks
  small in a tall container — 90×90 on the 4.3B panels, 200×300 on
  `main_cabinet` (7B, `UI_TANK_GLASS_*` in `ui_metrics.h`). Pre-existing on
  every panel, not specific to the 7-inch.
- **The tank-wave water does not animate on the 7B** (`UI_TANK_WAVE_ANIMATE
  0`). The 7B's RGB panel runs `full_refresh`, where the wave's ~100 ms
  self-redraws each force a whole-frame render+swap and periodically overran
  a frame — a full-screen blink on the TANK screen. The static water shape
  is kept; only the motion is dropped. The 4.3B panels still animate it.
