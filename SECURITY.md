# Security policy

firefly-touch is firmware for ESP32 wall panels that work with a Firefly G6 system in an
RV. It controls real equipment: lights, the thermostat and the holding-tank dump valves.
It is a personal project, provided without warranty.

## In short

- **Nothing here connects to the internet.** The devices don't join a Wi-Fi network, have
  no IP address, web page, cloud service, account or app, and collect no data.
- **Everything runs locally in the coach**, over its wired RV-C bus and two low-power,
  short-range radio links: ESP-NOW and Bluetooth Low Energy.
- **Updates are by USB cable only.** There is no over-the-air update.
- **An attacker has to be near the coach**, within radio range, or inside it.
- **One weakness is open:** some devices still accept an older, unsigned kind of radio
  command. See [Known weaknesses](#known-weaknesses).

## How each connection is protected

| Connection | Used for | Protection |
|---|---|---|
| RV-C (CAN bus) | Lights, tanks, thermostat and the gateway's readings | Wired. RV-C itself has no passwords or signing, so any device wired to the bus can send commands. The Firefly G6 and the factory switches work the same way. |
| ESP-NOW, signed | `bedroom_remote` and the gateway | Every message is signed (HMAC-SHA256) with a key that only this coach's devices have. Altered and replayed messages are refused. Messages are signed, not encrypted, so someone nearby could read values such as battery level. |
| ESP-NOW, older format | `mid_coach` and the dump-valve node | **Weak, being replaced.** See below. |
| Bluetooth LE | The gateway reads the batteries, shore-power monitor and solar controller, and reads and controls the thermostat | The gateway only connects out; nothing can connect to it. These products don't use an encrypted link with us. The thermostat's account password is sent over that link each time the gateway connects. |
| USB | Flashing and logs | Needs physical access. |

ESP-NOW uses the ESP32's 2.4 GHz Wi-Fi radio, but only for direct messages between these
devices. It can reach outside the coach, for example to the next campsite.

**Dump valves have limits of their own.** Relay combinations that could short the battery
are refused in the valve node, and a separate timer stops the motor within 2 seconds. These
limits hold no matter who sent the command. They do not stop a valve from being opened.

## Known weaknesses

Reviewed 2026-12-19 by reading the code and the published advisories. This was not a
professional audit or a radio penetration test.

### In this project

1. **Unsigned radio commands are still accepted by the gateway, `mid_coach` and the
   dump-valve node.** They are left over from the move to signed messages, and the older
   keys are public. Someone in radio range who studied this code could switch lights,
   change the thermostat or operate a dump valve. `bedroom_remote` accepts signed messages
   only, and `main_cabinet` has no radio.
   *Until it is fixed:* cap the sewer outlet when no hose is attached, and unplug the valve
   node if you don't need panel control. The factory valve switches keep working.
   Fix: [#129](https://github.com/gauthig/firefly-touch/issues/129) and
   [#124](https://github.com/gauthig/firefly-touch/issues/124).
2. **The keys in this repository are for testing only.** They are public and protect
   nothing. Ready-made release images contain them too. Set your own key and build from
   source, as described in [docs/FLASHING.md](docs/FLASHING.md).
3. **Someone holding a device can read its key.** Secure Boot and flash encryption are not
   turned on. If a panel is lost, stolen or sold, set a new key on the others.
4. **The radio can be jammed**, as any 2.4 GHz device can. The factory switches don't
   depend on it.

### In the libraries it uses

No published advisory was found to affect a feature this project uses. These are open
against the versions in use:

| Component | Advisory | Why it doesn't apply |
|---|---|---|
| ESP-IDF 5.5.5 | [CVE-2026-113780](https://github.com/espressif/esp-idf/security/advisories/GHSA-49x8-xqjg-2pjg), ESP-TEE | ESP-TEE is not used |
| ESP-IDF 5.5.5 | [CVE-2026-113781](https://github.com/espressif/esp-idf/security/advisories/GHSA-rjvf-fxv5-x87j), BLE Mesh | BLE Mesh is turned off |
| ESP-IDF 5.5.5 | [CVE-2026-113783](https://github.com/espressif/esp-idf/security/advisories/GHSA-ch63-jxm5-vmvf), DNS lookup | No network, so no DNS |
| ESP-IDF 5.5.5 | [CVE-2026-81508](https://github.com/espressif/esp-idf/security/advisories/GHSA-xcpr-5mqp-9qvv), Bluetooth audio | Bluetooth audio is not used |
| LVGL 9.5.0 | [Font files](https://github.com/lvgl/lvgl/security/advisories/GHSA-ppfh-jjp4-qwpr), [image files](https://github.com/lvgl/lvgl/security/advisories/GHSA-7v3h-5xf7-w737), [cached files](https://github.com/lvgl/lvgl/security/advisories/GHSA-j4m6-rm4m-6j95), [GIF](https://github.com/lvgl/lvgl/security/advisories/GHSA-727h-pcmp-4wh2) | The panels load no font, image or GIF files |

The 2025 ESP-NOW flaw, [CVE-2025-52471](https://github.com/espressif/esp-idf/security/advisories/GHSA-hqhh-cp47-fv5g),
was fixed before the ESP-IDF version used here. Updating both libraries is part of
[#129](https://github.com/gauthig/firefly-touch/issues/129).

## Supported versions

Only the newest version on `main` gets fixes. Older releases are not patched; update by
building and flashing the current source.

## Reporting a problem

Please don't put details of a security problem in a public issue. If the repository's
**Security** tab shows **Report a vulnerability**, use that. Otherwise open an issue that
says only that you have a security report, and the maintainer will arrange a private way to
send it.

Useful to include: the device and version (shown in its status bar), what someone could do,
how close they would have to be, and how to reproduce it. Never send real keys, passwords or
device addresses. One person maintains this in their spare time, so there is no guaranteed
response time.

Problems in the Firefly G6 or in the batteries, thermostat, power monitor or solar
controller belong with their manufacturers. Only test on equipment you own.

## If you build this for your own coach

- Generate your own network key and put it only in each device's local `sdkconfig`.
- Never commit an `sdkconfig`, key, password or device address.
- Build from source instead of using the release images.
- Use a thermostat password you don't use anywhere else.
