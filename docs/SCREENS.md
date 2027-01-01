# Screen samples

Version 2 screens, captured from the PC simulator (`sim/`), which runs the real
screen code against the LVGL version the firmware uses. They are not mockups, but the
readings in them are made up.

**Try them yourself:** all three panels run in a web page at
<https://gauthig.github.io/firefly-touch/>. They share one pretend coach, so a light
switched on one panel shows on the others.

On every panel:

- **A light shows what the coach reports**, not what you just pressed. Switch it at
  the wall and the panel follows.
- **Tap switches a light, press and hold dims it.** The first hold dims a light that
  is at full brightness; each new hold reverses direction.
- **The top right corner** shows the fuller of the grey and black tanks. It turns
  orange at 80 % ("empty soon") and red with a blinking dot at 89 % ("EMPTY NOW"). An
  open dump valve replaces it with **GREY VALVE OPEN**, **BLACK VALVE OPEN** or
  **BOTH VALVES OPEN**, and stays until the valve is seen closed, even if its
  controller goes silent.
- **"--" means nobody is reporting that value.** When the coach itself goes quiet the
  top right corner says **NO CONNECTION** and every light reads "--" instead of its
  last state.
- **All lights means inside lights.** The all-lights buttons and the *N on* count leave
  out the awnings, porch, under-slide, cargo, hitch/patio and motion lights.
- **The screen dims after 2 minutes and goes dark after 5**, then returns to its first
  screen. While it is only dimmed, a tap works normally. Once it is dark, the first
  tap just wakes it. A full tank keeps `mid_coach` and `main_cabinet` lit;
  `bedroom_remote` still goes dark.

---

## `mid_coach`: "MID COACH"

Waveshare 4.3B, portrait 480×800. Three tabs along the bottom, each showing a live
value.

| Lights | Tanks | Power |
|---|---|---|
| ![Mid coach lights](images/mid-coach-lights.png) | ![Mid coach tanks](images/mid-coach-tanks.png) | ![Mid coach power](images/mid-coach-power.png) |

**Lights.** Eight light groups, the same ones as on `main_cabinet`. The bottom left
tab counts every inside light that is on, including ones with no button here. On this
screen it is also the master: with any inside light on it turns them all off, and with
none on it turns them all on. From another tab, the first tap only brings you
back to the lights.

**Tanks.** Grey and black turn orange at 80 % and red at 89 %. Below them is one
button per dump valve.

**Power.** Battery, shore and solar together. The battery ring is green from 50 %,
orange from 20 % and red below. The mark on each shore line is 80 % of the breaker.

### Dump valves

| First tap | Grey valve open | Tanks full |
|---|---|---|
| ![Tap again to open](images/mid-coach-tanks-armed.png) | ![Grey valve open](images/mid-coach-tanks-open.png) | ![Tanks full](images/mid-coach-tank-alert.png) |

Each valve has one button, and it offers the opposite of what the valve's sensor
reads:

- **Opening takes two taps.** The first changes the button to *TAP AGAIN TO OPEN*; the
  second has to follow within 5 seconds.
- **Closing takes one tap.** If the position is unknown the button offers CLOSE, the
  safe direction.
- **The position always comes from the sensor**, so a valve moved with the wall rocker
  shows here too. The sensor only knows *fully closed*, so OPEN means "not closed".

| No connection | Valve controller silent | A close that did not finish |
|---|---|---|
| ![No connection](images/mid-coach-no-connection.png) | ![Valve controller offline](images/mid-coach-valve-offline.png) | ![Grey valve not closed](images/mid-coach-valve-not-closed.png) |

The valve controller reports every 15 seconds. After about 45 seconds of silence both valves
read **OFFLINE** and the corner says **VALVE CTRL OFFLINE**. A close that never reaches
the sensor reads **NOT CLOSED**.

---

## `bedroom_remote`: "BEDROOM"

Waveshare 4.3B, portrait 480×800, with no wiring to the RV-C bus. Everything arrives
from the gateway by radio. Lit buttons stay dark with an amber outline, so the panel
isn't a lamp at night.

| Lights | Climate | Power |
|---|---|---|
| ![Bedroom lights](images/bedroom-remote-lights.png) | ![Bedroom climate](images/bedroom-remote-climate.png) | ![Bedroom power](images/bedroom-remote-power.png) |

**Lights.** Ten buttons, plus the same inside-lights count and master at bottom left.

**Climate.** One zone is open at a time; tap another to open it. A change shows at
once and is sent again every 5 seconds until the thermostat confirms it. ALL COOL, ALL
AQUA and ALL OFF change the mode in every zone and keep each zone's temperature.

### When something is wrong

![Bedroom power with a pack offline and shore power near its limit](images/bedroom-remote-power-alert.png)

A battery pack that stops answering is named and left out of the totals. A shore line
turns orange above 80 % of the breaker and red above 90 %, and its voltage turns
orange below 108 V.

---

## `main_cabinet`: "MAIN CABINET"

Waveshare 7B, landscape 1024×600. It is wired to the RV-C bus and has no Wi-Fi. The
home screen has a tile for every section, and every other screen has a HOME button.

### Home

Tanks, battery, shore, solar and the three climate zones at a glance. **MASTER**
turns every inside light off, or all of them on at full brightness when none is lit. The
coach's own LIGHT MASTER wall switch still works as before.

![Main cabinet home](images/main-cabinet-home.png)

### Services hub (updates and phones)

The grey **UPDATES OFF** chip beside the version is where the services hub's update network
is turned on: hold it (or the version) for 2 seconds and this card opens, then hold **HOLD TO
TURN ON** for 1 second. While the network is on, a blue **UPDATES ON** chip with the minutes
left replaces the version on every screen; tap it for the card and **TURN OFF**. If the hub
has not been heard for a minute the chip reads **UPDATES --** and the button is greyed.

![Main cabinet updates card](images/main-cabinet-updates.png)

The same card pairs phones and laptops with the services hub for the Firefly app. **ADD** opens a
2-minute window. Then tap **PAIR** in the app (or pair `firefly-hub` from a laptop): the
6-digit code appears on the card only once the phone starts pairing, and is typed there. Then the
card shows how many are paired. **HOLD: FORGET ALL** (2 s) removes them all.

![Main cabinet pairing a phone](images/main-cabinet-pairing.png)

### Lights, inside

A top view of the 44W, turned to match where the panel hangs: it is above the door on the
passenger side, so the front is on the left and the passenger side at the top (#136). Each
light is drawn where it is in the coach. Lights with several fixtures, such as the four center spots, show all of
them, and tapping any one switches the whole group. **ALL LIGHTS** does the
same as MASTER.

![Main cabinet inside lights](images/main-cabinet-lights.png)

### Lights, outside

![Main cabinet outside lights](images/main-cabinet-outside.png)

### Climate

![Main cabinet climate](images/main-cabinet-climate.png)

### Power

Tap the solar strip to open the solar screen.

![Main cabinet power](images/main-cabinet-power.png)

### Solar

![Main cabinet solar](images/main-cabinet-solar.png)

### Tanks

The same one-button valve controls as `mid_coach`.

![Main cabinet tanks](images/main-cabinet-tanks.png)

---

## Phone app (Android)

The Firefly app (`android/`, #155) follows the panels' colours and rules. On a phone, or the Galaxy
Z Fold's cover screen, one section at a time with a tab bar; unfolded, a home summary beside the
chosen section. These come from the emulator's demo coach (hence the amber DEMO strip); every
capture is in [android/screenshots/](../android/screenshots/).

| Cover screen | | |
|---|---|---|
| ![Home](../android/screenshots/cover-home.png) | ![Lights](../android/screenshots/cover-lights.png) | ![Climate](../android/screenshots/cover-climate.png) |

| Phone | | |
|---|---|---|
| ![Tanks, valve open](../android/screenshots/phone-tanks-valve-open.png) | ![Power](../android/screenshots/phone-power.png) | ![No connection](../android/screenshots/phone-no-connection.png) |

![Unfolded: lights beside the home summary](../android/screenshots/unfolded-lights.png)

- **Lights:** tap toggles, hold dims (a haptic tick marks a real hold; STOP is always sent, at most 10 s).
  "…" while the coach has not answered, "No answer" if it never does. ALL ON / ALL OFF.
- **Tanks:** the panels' warning colours (orange from 80 %, red from 89 %). The dump valves show
  their position, and an open valve stays red at the top even if the gateway goes quiet; opening
  and closing are done on a wall panel.
- **Climate:** three zones, the panels' tap rules, a pending change in amber.
- **CONNECTING…** while the app first connects; **NO CONNECTION** (orange) only after a loss, with
  the reason on a line below.

## Taking these captures again

Build the simulator, then take one image per screen from `sim/`. A list in `-Section`
is a sequence of taps, and `@1500` waits 1.5 seconds. `hold2500:LABEL` presses for 2.5 s,
`~TEXT` taps a label that contains TEXT, and popups on top of the screen are tapped first:

```powershell
cd sim
.\build.ps1 -Panel mid_coach -Shot out.bmp -Section "TANKS,@1500"
.\build.ps1 -Panel main_cabinet -Shot out.bmp -Section "CLIMATE,@1500"
```

These environment variables pick the made-up readings:

| Variable | Effect |
|---|---|
| `SIM_TANK_START_TICK` | `150` mid-level tanks, `330` warning, `372` full |
| `SIM_BATTERY_START_TICK` | `115` all packs, `62` one pack offline |
| `SIM_SOLAR_START_TICK` | `45` a sunny reading |
| `SIM_SHORE` | `lines,error,volts,amps`, for example `2,0,106,47` |
| `SIM_LOST=1` | nothing is heard from the coach or the gateway |
| `SIM_VALVE_POS=0` | grey valve: a close that did not finish (`2` = open) |
| `SIM_VALVE_DIES=1` | the valve node reports once, then goes silent (wait 66 s) |
| `SIM_VALVE_SILENT=1` | no report from the valve node |
| `SIM_HVAC_SILENT=1` | the thermostat never confirms a change |
| `SIM_HUB` | `on` update network on, `none` no services hub (default: heard, off) |
| `SIM_PAIRED` | how many phones are paired at start (default 2) |
| `SIM_PAIR_RESULT` | `failed`, `timeout` or `full`: how ADD ends (default: paired after 11 s) |
| `SIM_PAIR_HOLD=1` | keep the pairing code on screen |

The images here use 150, 115 and 45, then get converted from BMP to PNG.
