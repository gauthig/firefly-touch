#!/usr/bin/env python3
"""Apply secrets.local.defaults to an existing sdkconfig, in place (#148).

ESP-IDF reads SDKCONFIG_DEFAULTS only when an sdkconfig is first generated, so
a value changed in the secrets file would never reach a build folder that
already exists. tools/firefly_secrets.cmake runs this before project(): every
setting named in the secrets file that the sdkconfig also carries is set to the
secrets file's value. Settings the project does not have are left alone.

It also writes --filtered: the secrets this project declares (its
main/Kconfig.projbuild), for SDKCONFIG_DEFAULTS. Giving IDF the whole shared
file would make it warn about the other projects' settings -- and IDF's warning
prints the value.

It prints setting NAMES only, never a value: the file holds the network key and
passwords.
"""

import argparse
import re
import sys
from pathlib import Path

SET = re.compile(r"^(CONFIG_\w+)=(.*)$")
UNSET = re.compile(r"^# (CONFIG_\w+) is not set$")


def read_secrets(path: Path) -> dict[str, str]:
    """Setting name -> the whole line it should have in an sdkconfig."""
    out: dict[str, str] = {}
    for n, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        line = raw.strip()
        m = SET.match(line) or UNSET.match(line)
        if m:
            out[m.group(1)] = line
        elif line and not line.startswith("#"):
            sys.exit(f"apply_secrets: {path.name} line {n} is not a setting")
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--secrets", required=True, type=Path)
    ap.add_argument("--sdkconfig", required=True, type=Path)
    ap.add_argument("--kconfig", required=True, type=Path, help="the project's main/Kconfig.projbuild")
    ap.add_argument("--filtered", required=True, type=Path, help="where to write this project's secrets")
    a = ap.parse_args()

    declared = set(re.findall(r"^\s*(?:menu)?config\s+(\w+)\s*$", a.kconfig.read_text(encoding="utf-8"), re.MULTILINE))
    secrets = {k: v for k, v in read_secrets(a.secrets).items() if k[len("CONFIG_"):] in declared}
    a.filtered.parent.mkdir(parents=True, exist_ok=True)
    a.filtered.write_text("# Written by tools/apply_secrets.py from secrets.local.defaults. Do not edit.\n"
                          + "".join(v + "\n" for v in secrets.values()), encoding="utf-8")
    if not a.sdkconfig.exists():
        print(f"firefly secrets: new {a.sdkconfig.name}, taken from the defaults")
        return 0

    text = a.sdkconfig.read_bytes().decode("utf-8")   # keep its own line endings
    nl = "\r\n" if "\r\n" in text else "\n"
    lines = text.split(nl)
    changed, current = [], 0
    for i, line in enumerate(lines):
        m = SET.match(line) or UNSET.match(line)
        if not m or m.group(1) not in secrets:
            continue
        if line == secrets[m.group(1)]:
            current += 1
        else:
            lines[i] = secrets[m.group(1)]
            changed.append(m.group(1))
    if changed:
        a.sdkconfig.write_text(nl.join(lines), encoding="utf-8", newline="")
        print(f"firefly secrets: updated {', '.join(changed)} in {a.sdkconfig}")
    print(f"firefly secrets: {len(changed) + current} setting(s) from {a.secrets.name} in force")
    return 0


if __name__ == "__main__":
    sys.exit(main())
