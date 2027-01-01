# Security policy

firefly-touch is firmware for ESP32 wall panels that work with a Firefly G6 system in an
RV. It controls real equipment: lights, the thermostat and the holding-tank dump valves.
It is a personal project, provided without warranty.

## In short

- **Nothing here connects to the internet.** No device joins an outside Wi-Fi network or uses a
  cloud service, account or app, and none collects data. The one exception to "no network" is
  the services hub's own update network, below: off by default, local only.
- **Everything runs locally in the coach**, over its wired RV-C bus and two low-power,
  short-range radio links: ESP-NOW and Bluetooth Low Energy.
- **Updates go by USB cable, or through the services hub** (#140, in development): signed,
  checked and encrypted on the radio, and rolled back if the new firmware does not work.
- **An attacker has to be near the coach**, within radio range, or inside it.
- **Every radio command is signed.** The older unsigned kind is gone from the code.

## How each connection is protected

| Connection | Used for | Protection |
|---|---|---|
| RV-C (CAN bus) | Lights, tanks, thermostat and the gateway's readings | Wired. RV-C itself has no passwords or signing, so any device wired to the bus can send commands. The Firefly G6 and the factory switches work the same way. |
| ESP-NOW, signed | `bedroom_remote`, the gateway and the dump-valve node | Every message is signed (HMAC-SHA256) with a key that only this coach's devices have. Altered and replayed messages are refused. Messages are signed, not encrypted, so someone nearby could read values such as battery level. |
| Bluetooth LE | The gateway reads the batteries, shore-power monitor and solar controller, and reads and controls the thermostat | The gateway only connects out; nothing can connect to it. These products don't use an encrypted link with us. The thermostat's account password is sent over that link each time the gateway connects. |
| Bluetooth LE, phone app (#142, `android/`) | A phone reads the coach and controls lights, the thermostat and Bluetooth power through the services hub | The hub accepts a **new** phone or laptop only for 2 minutes after ADD is pressed on `main_cabinet`, using LE Secure Connections with a 6-digit code shown only on `main_cabinet` (sent to it encrypted with the network key). At most 6 are kept; FORGET ALL removes them. Everything else needs that encrypted, bonded link, and a phone must then prove it holds the app's own 32-byte secret (set within 10 minutes of pairing) by answering a fresh challenge on every connection. A laptop paired the same way gets no controls, only updates (which are signed anyway). The app keeps its secret encrypted with an Android Keystore key, excluded from backups, and can ask for the fingerprint when opened (off by default). Dump valves cannot be commanded from the phone. |
| Services hub update network (Wi-Fi, `fireflyupdate`) | A laptop uploads firmware to the hub | WPA2 with its own password, **off by default**: on for 30 min after the hub powers up, or on a USB command. It only reaches the hub, which has no other job. The password only lets a laptop upload; every image must still carry a manifest signed with the network key. |
| ESP-NOW, firmware updates | The hub sends an image to a device | The manifest (device, version, size, SHA-256, counter) is signed with the network key; the device refuses replays and older versions, checks the SHA-256 and the image's own name and version, and only then switches. The image pieces are **encrypted** (a keystream from HMAC-SHA256 of the network key), because an image holds the key. A new image is kept only after it has heard another node within 90 s; otherwise the bootloader returns to the old one. |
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

1. **Firmware older than v2.06 (gateway) accepted unsigned radio commands.** The code no
   longer has them at all ([#124](https://github.com/gauthig/firefly-touch/issues/124)). A
   device still running an older build is fixed only once it is reflashed.
2. **The keys in this repository are for testing only.** They are public and protect
   nothing. Ready-made release images contain them too. Set your own key and build from
   source, as described in [docs/FLASHING.md](docs/FLASHING.md).
3. **Someone holding a device can read its key.** Secure Boot and flash encryption are not
   turned on. If a panel is lost, stolen or sold, set a new key on the others.
4. **The radio can be jammed**, as any 2.4 GHz device can. The factory switches don't
   depend on it.
5. **Remote updates before hub v2.08 / gateway v2.12 / `bedroom_remote` v2.19 sent images
   unencrypted** (found in review, 2026-12-28). Every image holds the network key, so anyone
   who recorded channel 1 during one of those updates could recover it. Set a new key on every
   device if that matters to you. Signed updates were never forgeable without the key.
6. **Each image still holds the network key in plain form**, so a stolen image or device
   reveals it (point 3). Moving the key out of the image is planned.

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
was fixed before the ESP-IDF version used here. Updating both libraries is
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

- Generate your own network key and put it, with your passwords and device addresses, only
  in `secrets.local.defaults` (README.md → *Your coach's secrets*).
- **Back up `secrets.local.defaults` and `DEVICES.local.md` to a password manager.** GitHub
  never has them, so a fresh clone starts without them ([docs/FLASHING.md](docs/FLASHING.md#back-up-your-secrets-and-how-to-get-them-back)).
- Never commit an `sdkconfig`, a `*.local.defaults` file, a key, a password or a device address.
- Build from source instead of using the release images.
- Use a thermostat password you don't use anywhere else.
