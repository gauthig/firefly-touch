# Firefly phone app (Android)

Controls the coach from a phone over Bluetooth LE, through the services hub (`hub/`, #142, #154).
The phone never talks to the RV-C bus or the gateway directly: it signs in to the hub, which
forwards status and commands. Issue: #155.

| Screen | What it does |
|---|---|
| Lights | the hub's light catalog; tap = explicit ON/OFF, hold = ramp, ALL ON / ALL OFF = one SWEEP |
| Tanks | fresh / grey / black, and the dump-valve positions. **Valve commands are not sent yet** (spec §5.4) |
| Climate | three zones: mode, set point (pending in amber until the thermostat confirms) |
| Power | battery bank and packs, shore lines, solar |
| Settings (MORE) | versions, link flags, Bluetooth power (+9 / +20 dBm), optional fingerprint, forget this coach |

A control shows only what the coach reports (the panels' rule); missing data reads `--`.
Phones get a tab bar; unfolded and tablet screens get a home summary beside the selected screen.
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
tap rules (ports of `main/ui/climate_logic.c` and `valve_tap.c`) and the coach state store.

## Install

Turn on USB debugging on the phone, plug it in, then:

```
adb install -r app/build/outputs/apk/debug/app-debug.apk
```

## First pairing

1. On `main_cabinet`, hold the UPDATES chip, then tap **ADD PHONE**. A 6-digit code appears.
2. Open the app, allow **Nearby devices** (Android 12+; location on Android 11 and older), tap **PAIR**.
   Android asks to pair with `firefly-hub`: type the code from `main_cabinet`.
3. Wait. The app gives the hub its secret, which must happen within 10 minutes of pairing.
   After that it signs in by itself whenever the coach is in range.

The secret is kept encrypted with an Android Keystore key. **Forget this coach** (Settings)
deletes it and Android's pairing; pair again with ADD PHONE.

## Demo mode

**TRY THE DEMO** on the pairing screen runs a pretend coach inside the app (it speaks the real
message bytes, so the whole path from decoder to screen is exercised). To open a screen directly:

```
adb shell am start -n us.firefly.touch/.MainActivity --ez demo true --es section CLIMATE
```

`section` is one of HOME, LIGHTS, TANKS, CLIMATE, POWER, SETTINGS.
