#!/usr/bin/env python3
"""Send a firmware image to a device through the services hub (#140).

    python tools/remote_flash.py gateway
    python tools/remote_flash.py hub --dry-run
    python tools/remote_flash.py valves --version 2.01 --image valves/build/firefly_valves.bin
    python tools/remote_flash.py --usb COM9 "net on"      # over the hub's USB cable

Join the hub's update network ("fireflyupdate") first. It is on for 30 min after
the hub powers up, or turn it on with --usb ... "net on", from main_cabinet
(#140 step 5), or with the hub board's button held 2 s. The tool:

  1. finds the built image and its version from the source tree,
  2. signs a 64-byte manifest (role, version, size, SHA-256, counter) with the
     network key read from your LOCAL sdkconfig -- the key is never printed,
  3. uploads manifest + image to the hub, then follows /status until the
     device has restarted into the new image (or says why not).

The manifest layout and its signature must match components/fw_update
(fw_manifest_seal); a test in that component pins the same layout.
Standard library only, except --usb (pyserial, which esptool installs).
"""
from __future__ import annotations

import argparse
import hashlib
import hmac
import json
import re
import struct
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

ROLES = {            # role: (wire id, image, how to find the version)
    "gateway":        (1, "gateway/build/firefly_gateway.bin", "gateway"),
    "valves":         (2, "valves/build/firefly_valves.bin", None),
    "mid_coach":      (3, "build_mid_coach/firefly_touch.bin", "panel"),
    "bedroom_remote": (4, "build_bedroom_remote/firefly_touch.bin", "panel"),
    "main_cabinet":   (5, "build_main_cabinet/firefly_touch.bin", "panel"),
    "hub":            (6, "hub/build/firefly_hub.bin", "hub"),
}

KEY_SOURCES = ["hub/sdkconfig", "gateway/sdkconfig", "valves/sdkconfig",
               "build_bedroom_remote/sdkconfig"]
LABEL = b"firefly-fw-manifest"
KEY_SETTING = "CONFIG_FIREFLY_ESPNOW_NET_KEY"   # its value is read from a local sdkconfig, never stored here
FLAG_ALLOW_DOWNGRADE = 0x01
FW_CHUNK_LEN = 192           # bytes per piece on the radio (FW_CHUNK_LEN in fw_update.h)
RECOVERY = "see docs/FLASHING.md -> Back up your secrets"
APP_DESC_OFF = 32            # esp_app_desc_t: after the image header (24) and first segment header (8)
APP_DESC_MAGIC = 0xABCD5432


def fail(msg: str) -> None:
    print(f"remote_flash: {msg}", file=sys.stderr)
    sys.exit(1)


def define(path: Path, name: str) -> int:
    m = re.search(rf"#define\s+{name}\s+(\d+)u?\b", path.read_text(encoding="utf-8"))
    if not m:
        fail(f"{name} not found in {path.relative_to(ROOT)}")
    return int(m.group(1))


def source_version(role: str) -> tuple[int, int] | None:
    how = ROLES[role][2]
    if how == "gateway":
        h = ROOT / "gateway/main/gw_publish.h"
        return define(h, "GW_FW_MAJOR"), define(h, "GW_FW_MINOR")
    if how == "hub":
        h = ROOT / "hub/main/hub.h"
        return define(h, "HUB_FW_MAJOR"), define(h, "HUB_FW_MINOR")
    if how == "panel":
        return (define(ROOT / "main/firefly_version.h", "FIREFLY_VERSION_MAJOR"),
                define(ROOT / f"panels/{role}.h", "PANEL_VERSION_MINOR"))
    return None


def load_key(explicit: str | None) -> bytes:
    """The 32-byte network key from a local sdkconfig. Never printed."""
    paths = [Path(explicit)] if explicit else [ROOT / p for p in KEY_SOURCES]
    for p in paths:
        if not p.is_file():
            continue
        m = re.search(rf'^{KEY_SETTING}="([^"]*)"', p.read_text(encoding="utf-8"),
                      re.MULTILINE)
        if not m or not m.group(1):
            continue
        value = m.group(1)
        if value.startswith("TEST-ONLY"):
            fail(f"{p.name} holds only the public TEST key; set the real key locally ({RECOVERY})")
        if not re.fullmatch(r"[0-9a-fA-F]{64}", value):
            fail(f"the network key in {p} is not 64 hex characters ({RECOVERY})")
        return bytes.fromhex(value)
    fail("no local sdkconfig holds the network key -- a fresh copy from GitHub has none. "
         f"Restore it from your password manager ({RECOVERY})")
    raise AssertionError  # unreachable


def manifest(key: bytes, role_id: int, ver: tuple[int, int], flags: int,
             image: bytes, counter: int) -> bytes:
    body = (b"FWM1" + bytes([role_id, ver[0], ver[1], flags])
            + struct.pack("<II", len(image), counter) + hashlib.sha256(image).digest())
    assert len(body) == 48
    tag = hmac.new(key, LABEL + body, hashlib.sha256).digest()[:16]
    return body + tag


def image_name(image: bytes) -> str | None:
    """The image's own PROJECT_VER, "<device>-<major>.<minor>" (tools/firefly_version.cmake)."""
    if len(image) < APP_DESC_OFF + 48:
        return None
    (magic,) = struct.unpack_from("<I", image, APP_DESC_OFF)
    if magic != APP_DESC_MAGIC:
        return None
    return image[APP_DESC_OFF + 16:APP_DESC_OFF + 48].split(b"\0")[0].decode(errors="replace")


def get_status(hub: str) -> dict:
    with urllib.request.urlopen(f"{hub}/status", timeout=5) as r:
        return json.load(r)


def usb_command(port: str, command: str) -> None:
    """Type one command to the hub over its USB cable: net on | net off | reboot."""
    try:
        import serial  # pyserial, installed with esptool
    except ImportError:
        fail("pyserial is needed for --usb: pip install pyserial")
    with serial.Serial() as s:
        s.port, s.baudrate, s.timeout = port, 115200, 0.2
        s.dtr = s.rts = False          # opening must not reset the board
        try:
            s.open()
        except serial.SerialException as e:
            fail(f"cannot open {port}: {e}")
        s.write(command.encode() + b"\r\n")
        s.flush()
        end, seen = time.time() + 2.0, b""
        while time.time() < end:
            seen += s.read(256)
    text = seen.decode(errors="replace")
    lines = [ln for ln in text.splitlines() if "update network" in ln or "restarting" in ln
             or "USB commands" in ln]
    print("\n".join(lines) if lines else f"sent '{command}' to {port} (no answer seen)")


def wait_for_hub(hub: str, expect: tuple[int, int]) -> None:
    """After a self-update: wait for the hub's network to come back and report its version."""
    want = f"{expect[0]}.{expect[1]:02d}"
    print("waiting for the hub to come back (up to 2 min; Windows may need to rejoin the network)")
    end = time.time() + 120
    while time.time() < end:
        time.sleep(3)
        try:
            got = get_status(hub).get("hub", "?")
        except (urllib.error.URLError, OSError):
            continue
        if got == want:
            print(f"hub: SUCCESS -- now running v{got}")
            sys.exit(0)
        fail(f"hub is back but runs v{got}, not v{want}: the new image was rolled back")
    fail("the hub did not answer within 2 min. Rejoin its network and open http://192.168.4.1, "
         "or check its USB log")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("device", nargs="?", choices=sorted(ROLES))
    ap.add_argument("--usb", nargs=2, metavar=("PORT", "COMMAND"),
                    help='send a command to the hub over USB, e.g. --usb COM9 "net on" '
                         '(net on | net off | reboot)')
    ap.add_argument("--image", help="image to send (default: the device's build output)")
    ap.add_argument("--version", help="MAJOR.MINOR, if it cannot be read from the source")
    ap.add_argument("--allow-downgrade", action="store_true",
                    help="allow the same or an older version")
    ap.add_argument("--hub", default="http://192.168.4.1", help="hub address (default %(default)s)")
    ap.add_argument("--sdkconfig", help="local sdkconfig to read the network key from")
    ap.add_argument("--dry-run", action="store_true", help="build and check the manifest only")
    a = ap.parse_args()
    if a.usb:
        usb_command(a.usb[0], a.usb[1])
        return
    if not a.device:
        ap.error("name a device, or use --usb")

    role_id, default_image, _ = ROLES[a.device]
    img_path = Path(a.image) if a.image else ROOT / default_image
    if not img_path.is_file():
        fail(f"no image at {img_path}; build the {a.device} project first")
    image = img_path.read_bytes()
    if not image or image[0] != 0xE9:
        fail(f"{img_path} is not an ESP32 application image")
    if len(image) > 0x400000:
        fail("image is larger than an app slot (4 MB)")

    if a.version:
        m = re.fullmatch(r"(\d+)\.(\d+)", a.version)
        if not m:
            fail("--version must look like 2.07")
        ver = (int(m.group(1)), int(m.group(2)))
    else:
        ver = source_version(a.device)
        if ver is None:
            fail(f"{a.device} has no version in its source yet; pass --version")

    # The image must say which device and version it is (#140 review ARCH-7): the
    # device name on the command line alone could sign a main_cabinet image for
    # bedroom_remote, and a stale build would carry the wrong version.
    want = f"{a.device}-{ver[0]}.{ver[1]:02d}"
    got = image_name(image)
    if got != want:
        fail(f"{img_path.name} calls itself '{got}', not '{want}': wrong image, or rebuild it")

    key = load_key(a.sdkconfig)
    # An image built without the real key (a regenerated sdkconfig) would come
    # up deaf and roll back; refuse it here. Yes/no only: the key is never shown.
    if key.hex().encode() not in image.lower():
        fail("this image was not built with the network key in your local sdkconfig "
             f"(regenerated sdkconfig?) -- nothing sent ({RECOVERY})")
    counter = int(time.time())
    flags = FLAG_ALLOW_DOWNGRADE if a.allow_downgrade else 0
    body = manifest(key, role_id, ver, flags, image, counter) + image
    print(f"{a.device}: v{ver[0]}.{ver[1]:02d}, {len(image):,} bytes, "
          f"sha256 {hashlib.sha256(image).hexdigest()[:16]}...")
    if a.dry_run:
        print("dry run: manifest signed, nothing sent")
        return

    req = urllib.request.Request(f"{a.hub}/update", data=body, method="POST",
                                 headers={"Content-Type": "application/octet-stream"})
    try:
        with urllib.request.urlopen(req, timeout=120) as r:
            print(f"hub: {r.read().decode(errors='replace').strip()}")
    except urllib.error.HTTPError as e:
        fail(f"hub refused it ({e.code}): {e.read().decode(errors='replace').strip()}")
    except urllib.error.URLError as e:
        fail(f"cannot reach the hub at {a.hub} ({e.reason}). Is the laptop on the hub's "
             "update network, and is that network turned on?")

    if a.device == "hub":
        wait_for_hub(a.hub, ver)

    last = ""
    while True:
        time.sleep(2)
        try:
            st = get_status(a.hub)
        except (urllib.error.URLError, OSError):
            print("  (hub not answering, retrying)")
            continue
        size = st.get("size") or 1
        acked = st.get("acked", 0)
        line = f"  {st['state']}: {100 * acked // size}%"
        needed = -(-acked // FW_CHUNK_LEN)
        pieces = st.get("pieces", 0)
        if pieces and needed and st["state"] in ("send", "sending"):
            line += f"  (pieces resent: {100 * max(pieces - needed, 0) // pieces}%)"
        if line != last:
            print(line)
            last = line
        if st["state"] in ("done", "failed"):
            print(f"{a.device}: {st['state'].upper()} -- {st['result']}")
            sys.exit(0 if st["state"] == "done" else 1)


if __name__ == "__main__":
    main()
