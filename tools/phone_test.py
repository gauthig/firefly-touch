#!/usr/bin/env python3
"""
phone_test -- a laptop stand-in for the Firefly phone app (#142 stage 2, #154).

Talks to the services hub over Bluetooth LE exactly as the app will: the
session handshake with the app secret, then the status stream and commands.
Needs `pip install bleak`.

Pair first, the same way a phone does:
  1. On main_cabinet: hold the UPDATES chip 2 s, then ADD (or `ble pair` on the
     hub's USB port).
  2. Windows Settings > Bluetooth & devices > Add device > Bluetooth >
     firefly-hub, and type the 6-digit code main_cabinet shows.
  3. Within 10 minutes: python tools/phone_test.py run
     (the first run sets the app secret; later runs answer with it).

The secret is kept in %USERPROFILE%\\.firefly\\phone_test_secret.hex, outside
the repo. It is never printed. Delete that file and pair again to start over.

  python tools/phone_test.py scan
  python tools/phone_test.py run [--seconds 60]
  python tools/phone_test.py run --light 24 on|off|up|down|stop|50
  python tools/phone_test.py run --sweep on|off
  python tools/phone_test.py run --power 9|20
  python tools/phone_test.py run --climate 0 cool=72   (or: off, fan, cool, aqua, heat)
  python tools/phone_test.py laptop        # the updates-only role: no secret
"""
import argparse
import asyncio
import hashlib
import hmac
import os
import secrets
import struct
import sys
from pathlib import Path

try:
    from bleak import BleakClient, BleakScanner
    from bleak.exc import BleakError
except ImportError:
    sys.exit("phone_test needs bleak: pip install bleak")

NAME = "firefly-hub"


def _uuid(last: int) -> str:
    return f"a6fda8e7-82bf-4256-a7e8-2ed806b9aa{last:02x}"


SVC, INFO, SESSION, COMMAND, STATUS = (_uuid(x) for x in (0x66, 0x67, 0x68, 0x69, 0x6A))

PROTOCOL = 1
ROLE_PHONE, ROLE_LAPTOP = 1, 2
SES_HELLO, SES_SET_SECRET, SES_ANSWER, SES_CHALLENGE, SES_RESULT = 0x01, 0x02, 0x03, 0x81, 0x82
RESULTS = {0: "OK", 1: "WRONG", 2: "NEED_SECRET", 3: "PAIR_AGAIN", 4: "REFUSED", 5: "LAPTOP_OK",
           6: "OLD_PROTOCOL"}
MSG_CATALOG, MSG_LIGHT, MSG_TANK, MSG_DGN, MSG_LINK = 0x41, 0x42, 0x43, 0x44, 0x45
CMD_DIMMER, CMD_SWEEP, CMD_HVAC, CMD_POWER, CMD_SYNC = 0x21, 0x22, 0x23, 0x25, 0x26
# Climate (docs/RVC-CUSTOM-DGNS.md, 0FFC0 status / 0FFCA command), EasyTouch mode numbers.
MODES = {"off": 0, "fan": 1, "cool": 2, "aqua": 4, "heat": 7}
MODE_NAMES = {0: "off", 1: "fan", 2: "cool", 4: "aqua-hot", 7: "electric heat", 11: "auto"}
RUNNING = {0: "idle", 2: "cooling", 4: "heating"}
OP_MODE, OP_COOL_SP, OP_HEAT_SP = 0, 1, 2
DIM = {"set": 0, "on": 1, "off": 2, "up": 3, "down": 4, "stop": 5}
TANKS = {0: "fresh", 1: "black", 2: "grey"}

SECRET_FILE = Path(os.path.expanduser("~")) / ".firefly" / "phone_test_secret.hex"


def load_secret():
    try:
        s = bytes.fromhex(SECRET_FILE.read_text().strip())
        return s if len(s) == 32 else None
    except (OSError, ValueError):
        return None


def save_secret(s: bytes) -> None:
    SECRET_FILE.parent.mkdir(parents=True, exist_ok=True)
    SECRET_FILE.write_text(s.hex())
    print(f"app secret saved to {SECRET_FILE}")


def answer(secret: bytes, challenge: bytes) -> bytes:
    return hmac.new(secret, b"firefly-phone-answer" + challenge, hashlib.sha256).digest()


async def find_hub(timeout: float = 8.0):
    dev = await BleakScanner.find_device_by_name(NAME, timeout=timeout)
    if dev is None:
        sys.exit(f"{NAME} not found: is the hub powered, and within range?")
    return dev


async def scan() -> None:
    found = await BleakScanner.discover(timeout=6.0, return_adv=True)
    hubs = [(d, a) for d, a in found.values() if (a.local_name or d.name) == NAME]
    if not hubs:
        print(f"no {NAME} heard")
    for d, a in hubs:
        print(f"{NAME}  signal {a.rssi} dBm")


def show_status(m: bytes, names: dict) -> None:
    t = m[0]
    if t == MSG_CATALOG and len(m) >= 7:
        idx, count, i0, i1, inside, n = m[1], m[2], m[3], m[4], m[5], m[6]
        name = m[7:7 + n].decode(errors="replace")
        names[i0] = name
        if i1:
            names[i1] = name
        inst = f"{i0}+{i1}" if i1 else f"{i0}"
        print(f"  light {idx + 1:2}/{count}: {name} (instance {inst}, {'inside' if inside else 'outside'})")
    elif t == MSG_LIGHT and len(m) == 4:
        pct = m[2] * 100 // 200 if m[2] <= 200 else None
        print(f"  {names.get(m[1], f'instance {m[1]}')}: {'ON' if m[3] else 'off'}"
              + (f" {pct}%" if pct is not None else ""))
    elif t == MSG_TANK and len(m) == 9:
        inst, rel, res = m[1], m[2], m[3]
        pct = rel * 100 // res if res else None
        print(f"  tank {TANKS.get(inst, inst)}: {pct if pct is not None else '--'}%")
    elif t == MSG_DGN and len(m) == 10 and m[1] == 0xC0:
        z, flags, mode, cur, _fan, temp, cool, heat = m[2:10]
        if not flags & 1:
            return
        inside = "--" if temp == 0x7F else f"{struct.unpack('b', bytes([temp]))[0]}°F"
        print(f"  climate zone {z}: {MODE_NAMES.get(mode, mode)}, {RUNNING.get(cur, cur)}, inside {inside}, "
              f"cool {cool}°F / heat {heat}°F{'' if flags & 2 else ' (stale)'}")
    elif t == MSG_DGN and len(m) == 10:
        print(f"  DGN 0FF{m[1]:02X}: {m[2:].hex(' ')}")
    elif t == MSG_LINK and len(m) == 5:
        f = m[1]
        print(f"  link: G6 {'yes' if f & 1 else 'NO'}, gateway {'yes' if f & 2 else 'NO'}, "
              f"updates {'on' if f & 4 else 'off'}, hub v{m[2]}.{m[3]:02d}, "
              f"+{struct.unpack('b', m[4:5])[0]} dBm")
    else:
        print(f"  ? {m.hex(' ')}")


async def subscribe(client: BleakClient, uuid: str, cb) -> None:
    """Windows sometimes refuses the first subscribe just after a reconnect: try twice more."""
    for attempt in range(3):
        try:
            await client.start_notify(uuid, cb)
            return
        except BleakError:
            if attempt == 2:
                raise
            await asyncio.sleep(1.0)


async def session(client: BleakClient, role: int) -> bool:
    """The handshake. True once the hub says OK (or LAPTOP_OK)."""
    q: asyncio.Queue = asyncio.Queue()
    await subscribe(client, SESSION, lambda _c, d: q.put_nowait(bytes(d)))
    await client.write_gatt_char(SESSION, bytes([SES_HELLO, PROTOCOL, role]), response=True)
    while True:
        try:
            m = await asyncio.wait_for(q.get(), 10.0)
        except TimeoutError:
            print("the hub did not answer the session")
            return False
        if m[0] == SES_RESULT and len(m) == 2:
            r = RESULTS.get(m[1], str(m[1]))
            print(f"hub: {r}")
            if m[1] == 2:   # NEED_SECRET: a fresh pairing
                s = secrets.token_bytes(32)
                await client.write_gatt_char(SESSION, bytes([SES_SET_SECRET]) + s, response=True)
                save_secret(s)
                continue
            if m[1] == 3:
                print("too late to set the secret: remove firefly-hub in Windows Bluetooth settings "
                      "and pair again")
            return m[1] in (0, 5)
        if m[0] == SES_CHALLENGE and len(m) == 17:
            s = load_secret()
            if s is None:
                print(f"no app secret in {SECRET_FILE}: remove firefly-hub in Windows and pair again")
                return False
            await client.write_gatt_char(SESSION, bytes([SES_ANSWER]) + answer(s, m[1:]), response=True)
            continue
        print(f"unexpected session message {m.hex(' ')}")


async def run(args, role: int) -> None:
    dev = await find_hub()
    async with BleakClient(dev, timeout=20.0) as client:
        info = await client.read_gatt_char(INFO)
        print(f"connected: {info.decode(errors='replace')}")
        if not await session(client, role):
            return
        if role == ROLE_LAPTOP:
            return
        names: dict = {}
        await subscribe(client, STATUS, lambda _c, d: show_status(bytes(d), names))
        await client.write_gatt_char(COMMAND, bytes([CMD_SYNC]), response=True)   # listening: send it all
        await asyncio.sleep(3.0)   # the catalog and snapshot first
        if args.light:
            inst, what = int(args.light[0]), args.light[1].lower()
            if what.isdigit():
                cmd = bytes([CMD_DIMMER, inst, DIM["set"], min(int(what), 100) * 2])
            else:
                cmd = bytes([CMD_DIMMER, inst, DIM[what], 0])
            print(f"> light {inst} {what}")
            await client.write_gatt_char(COMMAND, cmd, response=True)
        if args.sweep:
            print(f"> inside lights {args.sweep}")
            await client.write_gatt_char(COMMAND, bytes([CMD_SWEEP, 1 if args.sweep == "on" else 0]),
                                         response=True)
        if args.climate:
            zone, what = int(args.climate[0]), args.climate[1].lower()
            if what in MODES:
                op, arg = OP_MODE, MODES[what]
            else:
                kind, _, deg = what.partition("=")
                if kind not in ("cool", "heat") or not deg.isdigit() or not 50 <= int(deg) <= 90:
                    sys.exit("--climate ZONE off|fan|cool|aqua|heat, or cool=72 / heat=68 (50-90 °F)")
                op, arg = (OP_COOL_SP if kind == "cool" else OP_HEAT_SP), int(deg)
            print(f"> climate zone {zone}: {what}")
            frame = bytes([zone, op, arg]) + b"\xff" * 5
            await client.write_gatt_char(COMMAND, bytes([CMD_HVAC]) + frame, response=True)
        if args.power is not None:
            print(f"> Bluetooth power +{args.power} dBm")
            await client.write_gatt_char(COMMAND, bytes([CMD_POWER, args.power]), response=True)
        await asyncio.sleep(args.seconds)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("what", choices=["scan", "run", "laptop"])
    ap.add_argument("--seconds", type=float, default=30.0, help="how long to listen (run)")
    ap.add_argument("--light", nargs=2, metavar=("INSTANCE", "ON|OFF|UP|DOWN|STOP|PCT"))
    ap.add_argument("--sweep", choices=["on", "off"])
    ap.add_argument("--climate", nargs=2, metavar=("ZONE", "MODE|cool=F|heat=F"),
                    help="zone 0-3: off, fan, cool, aqua, heat, or a setpoint such as cool=72")
    ap.add_argument("--power", type=int, choices=[3, 6, 9, 12, 15, 18, 20])
    args = ap.parse_args()
    if args.what == "scan":
        asyncio.run(scan())
    else:
        asyncio.run(run(args, ROLE_LAPTOP if args.what == "laptop" else ROLE_PHONE))


if __name__ == "__main__":
    main()
