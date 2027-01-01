# Firefly phone app (Android)

Controls the coach from a phone over Bluetooth LE, through the services hub (`hub/`, #142, #154).
The phone never talks to the RV-C bus or the gateway directly: it signs in to the hub, which
forwards status and commands. Issue: #155.

| Screen | What it does |
|---|---|
| Home | tanks, battery, shore, solar and the three zones at a glance; each group opens its screen |
| Lights | the hub's light catalog; tap = explicit ON/OFF, hold = ramp (STOP on release, after 10 s at most, or when the app leaves the screen), ALL ON / ALL OFF = one SWEEP. `…` while a command waits for its status, *No answer* if none comes |
| Tanks | fresh / grey / black, and the dump-valve positions only: opening and closing stays on the wall panels until the hub has one-time tokens (spec §5.4). A valve seen open stays *OPEN (no status)* until a closed reading arrives |
| Climate | three zones: mode, set point (pending in amber until the thermostat confirms) |
| Power | battery bank and packs, shore lines, solar |
| SETUP | versions, link flags, Bluetooth power (+9 / +20 dBm), optional fingerprint, forget this coach |

A control shows only what the coach reports (the panels' rule); missing data reads `--`.
The header shows the panels' order: an open valve, then CONNECTING… (grey) or NO CONNECTION
(orange, with a one-line reason under it), then a tank at 89 % or more. Phones get a tab bar with
HOME; unfolded and tablet screens get the home summary beside the selected screen. In the
background the app keeps its link for 60 s, then lets it go.
Screenshots: [`screenshots/`](screenshots/).

## Build

Needs JDK 17+ (Android Studio's bundled JDK works) and the Android SDK (compileSdk 35).
`local.properties` with `sdk.dir=...` is created by Android Studio, or write it by hand.

```
cd android
./gradlew testDebugUnitTest assembleDebug          # PowerShell: .\gradlew.bat ...
```

The APK is `app/build/outputs/apk/debug/app-debug.apk`. CI builds the same one on every push
(job *Android app*, artifact `firefly-android-debug`).

Unit tests are plain JVM: the hub protocol (HMAC answer checked against the C `pl_answer`), the
coach's DGN codec (vectors read from `components/firefly_dgn/host_test/`), the climate and valve
tap rules (ports of `main/ui/climate_logic.c` and `valve_tap.c`), the coach state store, the
screen rules (`logic/CoachControl.kt`: ramp cap, valve latch, header order, tap confirm) and the
command queue. The protocol numbers are checked against `components/phone_link/include/phone_link.h`.

## Install

Turn on USB debugging on the phone, plug it in, then:

```
adb install -r app/build/outputs/apk/debug/app-debug.apk
```

## First pairing

1. On the MAIN CABINET screen, hold UPDATES OFF (top middle) for 2 seconds and tap **ADD**. A 6-digit
   code appears; it is good for 2 minutes.
2. Open the app, allow **Nearby devices** (Android 12+; location on Android 11 and older), tap **PAIR**.
   Android asks to pair with `firefly-hub`: type the code.
3. Wait until the app opens. After that it signs in by itself whenever the coach is in range.

If no code is typed within 2 minutes the app gives up; CANCEL stops it sooner. If the coach
refuses this phone three times in a row (it was removed there), the app asks to pair again.

The secret is kept encrypted with an Android Keystore key. **Forget this coach** (Settings)
deletes it and Android's pairing; pair again with ADD. If Android keeps the pairing, the app says
so and opens Bluetooth settings so it can be removed by hand.

## Demo mode

**TRY THE DEMO** on the pairing screen runs a pretend coach inside the app (it speaks the real
message bytes, so the whole path from decoder to screen is exercised). To open a screen directly:

```
adb shell am start -n us.firefly.touch/.MainActivity --ez demo true --es section CLIMATE
```

`section` is one of HOME, LIGHTS, TANKS, CLIMATE, POWER, SETTINGS. For screenshots,
`--es scenario` picks a state: `valve` (grey valve open), `full` (black 92 %), `lost`
(NO CONNECTION), `connecting`. The demo always shows an amber banner with LEAVE.
