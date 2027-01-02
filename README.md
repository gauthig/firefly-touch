# firefly-touch

[![build](https://github.com/gauthig/firefly-touch/actions/workflows/build.yml/badge.svg)](https://github.com/gauthig/firefly-touch/actions/workflows/build.yml)
[![codeql](https://github.com/gauthig/firefly-touch/actions/workflows/codeql.yml/badge.svg)](https://github.com/gauthig/firefly-touch/actions/workflows/codeql.yml)
[![license: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

Touchscreen wall panels for a 2019 Entegra Aspire 44W with a Firefly Integrations
**G6A multiplex system**.

The coach's factory switch panels have fixed membrane buttons. This project replaces
them with touchscreens that speak the coach's own **RV-C** protocol on its CAN bus, so
they stay in step with the factory switches and the Firefly app. Besides lights, they
show and control the **thermostat** and the **dump valves**, and show **tanks**,
**batteries**, **shore power** and **solar**.

There is no cloud, no internet connection and no app to install.

![Main cabinet home screen](docs/images/main-cabinet-home.png)

| Mid coach: tanks and dump valves | Mid coach: power | Bedroom: climate |
|---|---|---|
| ![Mid coach tanks](docs/images/mid-coach-tanks.png) | ![Mid coach power](docs/images/mid-coach-power.png) | ![Bedroom climate](docs/images/bedroom-remote-climate.png) |

🖥️ **[Try the panels in your browser →](https://gauthig.github.io/firefly-touch/)**
All three touchscreens, live on one page with nothing to install. It runs the real screen
code against a pretend coach.

📖 **[All screen samples →](docs/SCREENS.md)** · 🔌 **[How the system fits together
→](docs/SYSTEM.md)** · 📝 **[What changed →](CHANGELOG.md)**

## How it works

- **The screen shows what the coach reports.** A button lights up only when the bus
  says the light is on, never because you pressed it. Use a wall switch and the panel
  follows.
- **Tap switches, press and hold dims.**
- **One gateway for everything that isn't on the bus.** The batteries, shore-power
  monitor, solar controller and thermostat speak only Bluetooth. A small box in the
  stool room holds those six connections and publishes the readings on the CAN bus.
- **Wired and wireless panels.** Two panels are wired to the bus. The bedroom panel
  has no CAN wiring and talks to the gateway by radio, in signed messages that only
  devices with the coach's key can produce.
- **Opening a dump valve takes two taps.** The panel shows where the valve's own
  sensor says it is, so a valve moved with the factory rocker shows correctly too.
- **Made for the dark.** The screen dims after 2 minutes and goes off after 5.
- **Updates without a cable.** A second small box beside the gateway, the *services hub*,
  runs its own Wi-Fi network for updates only. It is off until you turn it on, for example
  from the main panel's **UPDATES** chip. The laptop joins it and sends a signed image, and the
  device installs it and goes back to the old version by itself if the new one fails its checks.
  [How to →](docs/FLASHING.md#firmware-updates-after-installation)

## Hardware

| Device | Board | Connection |
|---|---|---|
| `main_cabinet` panel | Waveshare ESP32-S3-Touch-LCD-7B (7", 1024×600) | RV-C CAN |
| `mid_coach` panel | Waveshare ESP32-S3-Touch-LCD-4.3B | RV-C CAN |
| `bedroom_remote` panel | Waveshare ESP32-S3-Touch-LCD-4.3B | ESP-NOW to the gateway |
| Gateway | Waveshare ESP32-S3-RS485-CAN, external antenna | RV-C CAN, Bluetooth × 6, ESP-NOW |
| Dump-valve node | Waveshare ESP32-S3-ETH-8DI-8RO | ESP-NOW |
| Services hub (remote updates, phone link) | Waveshare ESP32-S3-RS485-CAN | RV-C CAN (`0x86`), Bluetooth LE, its own Wi-Fi network for updates, ESP-NOW |

An earlier version used a fourth panel (`hvac_panel`) and a Bluetooth proxy in the
basement (`proxy/`). The gateway replaced both; their code is in tag `v2.00`.

⚠️ **The 4.3B and 7-inch boards put CAN on different pins**, and a build for the wrong
board fails without an error. `BOARD` therefore follows from `PANEL` in the root
`CMakeLists.txt`; there is nothing to set.

📖 Equipment, protocols and diagram: **[docs/SYSTEM.md](docs/SYSTEM.md)** · Dump-valve
wiring: **[docs/DRAINMASTER-VALVES.md](docs/DRAINMASTER-VALVES.md)**

## Status

**Version 2.** What is confirmed on the coach, and what isn't yet:

| | State |
|---|---|
| Gateway: six Bluetooth links, custom messages on CAN, signed radio, light and thermostat control | Confirmed on the coach, 2026-12-18 |
| Panels reading from the gateway instead of the old proxy | Confirmed on the coach, 2026-12-18 |
| Floor-plan lights and home dashboard on `main_cabinet` | Confirmed on the coach, 2026-12-18 |
| New v2 screens on all three panels | ✅ Confirmed on the coach 2026-12-19 ([#126](https://github.com/gauthig/firefly-touch/issues/126)) |
| Dump valves through the gateway, from both wired panels | ✅ Confirmed on the coach 2026-12-20 ([#124](https://github.com/gauthig/firefly-touch/issues/124)). A failure to open seen once on 2026-12-13 was never explained ([#123](https://github.com/gauthig/firefly-touch/issues/123)) |
| Phone app over Bluetooth ([#142](https://github.com/gauthig/firefly-touch/issues/142)) | ✅ Android app v1 ([android/](android/README.md)) on a Galaxy Z Fold, confirmed 2027-01-01: paired from `main_cabinet`, lights, tanks, climate and power. Dump valves are shown, not controlled, from the phone (owner's choice). Updates over Bluetooth are still to come |
| Updates without a cable, through the services hub | ✅ Gateway, all three panels and the hub itself, confirmed 2027-01-01, including rollback of a bad image. Valve node still by USB ([#140](https://github.com/gauthig/firefly-touch/issues/140)) |

All open work is in the [issue list](https://github.com/gauthig/firefly-touch/issues).

## Before you build this for your own coach

- **Make your secrets file** (below). The network key in this repository is public and
  protects nothing.
- **Read the known weaknesses** in [SECURITY.md](SECURITY.md).
- **Check the light numbers.** They come from one 2019 Aspire 44W. Yours may differ;
  [docs/instance_map.yaml](docs/instance_map.yaml) says which were confirmed on the bus.
- **This firmware sends commands on a live vehicle bus.** You are responsible for
  checking it against your coach before connecting it.

## Your coach's secrets

Your network key, passwords and device addresses live in **one file that never goes to
GitHub**: `secrets.local.defaults`, at the top of the repository. Every device's build
reads it. To make yours:

1. Copy `secrets.example.defaults` to `secrets.local.defaults`.
2. Replace each value with your own. The comments say what each one is. Make the network
   key with `python -c "import secrets; print(secrets.token_hex(32))"`.
3. Build as usual. A value you change later reaches a device the next time you build and
   flash it.

Without the file a build stops with a message, rather than put the public test key on a
device. Build folders and `sdkconfig` files hold nothing you can't get back: delete one
and the next build restores your values.

> **Back up these two files to your password manager: `secrets.local.defaults` and
> `DEVICES.local.md`.** GitHub never has them, so a fresh clone, a deleted folder or a
> lost laptop starts without them. Keep them in a secure note or as attachments, and
> update the copy whenever you change one.

If they are lost anyway:
[docs/FLASHING.md → Back up your secrets](docs/FLASHING.md#back-up-your-secrets-and-how-to-get-them-back).

## Repository layout

```
firefly-touch/
├── main/                  # panel app: bus tasks, state, and screens (main/ui/)
├── panels/                # one header per panel: name, buttons, features
│   ├── REGISTRY.md        #   which index and bus address each device has
│   └── TEMPLATE.h         #   copy this to add a panel
├── gateway/               # stool-room gateway: its own ESP-IDF project
├── valves/                # dump-valve node: its own ESP-IDF project
├── hub/                   # services hub (remote updates): its own ESP-IDF project
├── components/
│   ├── rvc_protocol/      # RV-C messages                         ┐
│   ├── firefly_dgn/       # our own messages, 0FFC0-0FFCF         │
│   ├── espnow_auth/       # signing and checking radio messages   │ plain C,
│   ├── jbd_bms/           # batteries and the bank total          ├ tested on
│   ├── hughes_watchdog/   # shore power                           │ a PC
│   ├── renogy_solar/      # solar controller                      │ (host_test/)
│   ├── easytouch/         # thermostat                            │
│   ├── valve_control/     # relay interlock for the dump valves   │
│   ├── valve_relay/       # valve commands over a lossy radio      ┘
│   ├── ble_host/          # shares one Bluetooth stack between four clients
│   ├── espnow_link/       # radio link between our devices
│   ├── board/             # display, touch and CAN start-up per board
│   ├── ch422g/, ws_io_expander/   # the boards' I/O expanders
│   ├── bus_survey/        # bus recording and message probe (test builds)
│   └── ui_common/         # theme and shared widgets
├── sim/                   # PC simulator; sim/web/ is the browser version
├── tools/                 # registry check, survey capture, digit font
├── .claude/agents/        # two AI reviewers, see docs/AGENTS.md
├── docs/                  # see below
└── CLAUDE.md              # working notes: design rules, pinout, hard-won lessons
```

| Document | Covers |
|---|---|
| [docs/SYSTEM.md](docs/SYSTEM.md) | architecture diagram, equipment, memory budget |
| [SECURITY.md](SECURITY.md) | how each connection is protected, known weaknesses, how to report one |
| [docs/SCREENS.md](docs/SCREENS.md) | every screen and how it behaves |
| [docs/FLASHING.md](docs/FLASHING.md) | building and flashing each device, version table, keys |
| [docs/RVC-CUSTOM-DGNS.md](docs/RVC-CUSTOM-DGNS.md) | the gateway's own messages on the bus |
| [docs/DRAINMASTER-VALVES.md](docs/DRAINMASTER-VALVES.md) | dump-valve wiring and safety rules |
| [docs/EASYTOUCH-THERMOSTAT.md](docs/EASYTOUCH-THERMOSTAT.md) | thermostat Bluetooth protocol |
| [docs/BUS-SURVEY.md](docs/BUS-SURVEY.md) | what is on this coach's bus, and the test that the G6 ignores our messages |
| [docs/instance_map.yaml](docs/instance_map.yaml) | every light and its RV-C instance |
| [docs/AGENTS.md](docs/AGENTS.md) | the two AI reviewers: what to type and when |

## Toolchain setup

You need **ESP-IDF v5.3 or later** (developed with v5.5.5). Its installer brings the
compiler, CMake, Ninja and Python environment.

```powershell
git clone --branch v5.5.5 --depth 1 --recurse-submodules --shallow-submodules https://github.com/espressif/esp-idf.git C:\esp\esp-idf
C:\esp\esp-idf\install.ps1 esp32s3
```

```bash
# Linux / macOS
git clone --branch v5.5.5 --depth 1 --recurse-submodules --shallow-submodules https://github.com/espressif/esp-idf.git ~/esp/esp-idf
~/esp/esp-idf/install.sh esp32s3
```

Add `esp32` to that list only if you want to build the retired proxy.

**In every new terminal**, activate the environment before using `idf.py`:

```powershell
. C:\esp\esp-idf\export.ps1     # or: . ~/esp/esp-idf/export.sh
```

A **C compiler for your PC** is needed only for the unit tests and the desktop
simulator. On Windows: `winget install BrechtSanders.WinLibs.POSIX.UCRT`. LVGL and the
other libraries download on the first build, at the versions in `dependencies.lock`.

## Build and flash

Each panel builds into its own directory, and `PANEL` chooses which one:

```powershell
idf.py -B build_mid_coach "-DPANEL=mid_coach" "-DSDKCONFIG=build_mid_coach/sdkconfig" -p COM5 flash monitor
```

The gateway and the valve node are separate projects:

```powershell
idf.py -C gateway -B gateway/build -p COM4 flash monitor
```

```powershell
idf.py -C valves -B valves/build -p COM20 flash monitor
```

> ⚠️ Keys, device addresses and passwords live in each build's own `sdkconfig`, which
> isn't in git. Always pass `-DSDKCONFIG=`, and never regenerate that file.

The status bar shows the panel's name and version, such as `MID COACH v2.05`. Full
steps for every device: [docs/FLASHING.md](docs/FLASHING.md).

Updates are by USB cable only. There is no over-the-air update, by the owner's
decision.

## Simulators

**Browser:** live at <https://gauthig.github.io/firefly-touch/>.

To try **your own version**, change a panel in `panels/` and run `python sim/web/build.py`.
You get one file, `sim/build_web/index.html`, that opens in any browser, needs no internet,
and doesn't affect the page above. See [sim/web](sim/web/README.md). An unchanged copy to
keep offline is
[here](https://github.com/gauthig/firefly-touch/blob/gh-pages/index.html).

**Desktop:** a Windows program built from the same screen code, used for quick layout
work and for the images in [docs/SCREENS.md](docs/SCREENS.md):

```powershell
cd sim
.\build.ps1 -Panel mid_coach -Run
.\build.ps1 -Panel main_cabinet -Shot out.bmp -Section CLIMATE
```

Click is a tap, click and hold is a long press. It needs the C compiler above, SDL2 in
`sim/third_party/` (the script prints the download if it is missing), and one finished
`idf.py build` so that LVGL is in `managed_components/`.

## Tests

The protocol and decision code is plain C, so it runs on a PC. For example:

```powershell
cd components/rvc_protocol/host_test
gcc -Wall -Wextra -Werror -I../include ../rvc_protocol.c test_rvc.c -o test_rvc
./test_rvc
```

There is a `host_test/` in `bus_survey`, `easytouch`, `espnow_auth`, `firefly_dgn`,
`hughes_watchdog`, `jbd_bms`, `renogy_solar`, `rvc_protocol`, `valve_control`,
`valve_relay` and `main`. The exact command for each is in
[the CI workflow](.github/workflows/build.yml), which runs them all on every push.
Messages captured from the real devices are part of the tests.

## Ask the specialist agents

Two AI reviewers come with this repository: a **screen design expert** and a **software and systems
architect**. They read and advise; they can't change anything. Open the folder in
[Claude Code](https://code.claude.com/docs) and type, for example:

| Type this | When |
|---|---|
| Run a specialist review of the dump-valve controls | new features, redesigns, anything about safety, before a release |
| Have the gui-ux-expert review the bedroom climate screen | a screen is confusing, or before approving a design |
| Ask the software-systems-architect whether this idea fits in memory | before building something, or after a strange fault |

📖 All the commands, more examples and what you get back: **[docs/AGENTS.md](docs/AGENTS.md)**

## Releases

Pushing a `v*` tag builds everything and publishes a GitHub release with one zip per
panel. Zips carry the **tag's** version; a panel's own version is in its status bar.

⚠️ **Use the zips to look at a panel on the bench, not to run a coach.** They are built
with the public test key, so a released `bedroom_remote` can't talk to a gateway that
has a real key. The gateway and valve node aren't in the zips. For a coach, build from source with your own key.

## License

[MIT](LICENSE), Copyright (c) 2026 Garrett.

RV-C is an open standard published by the RV Industry Association. This project isn't
affiliated with or endorsed by Firefly Integrations, Entegra Coach, Waveshare, Vatrer,
Garnet, Hughes Autoformers, Renogy, Micro-Air or DrainMaster.

> No warranty. This firmware transmits on a live vehicle control bus; you are
> responsible for verifying it against your own coach before connecting it.
