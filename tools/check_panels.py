#!/usr/bin/env python3
"""
Validate panel definitions against the registry.

Every panel on the RV-C bus needs a unique PANEL_INDEX, because its source
address is 0x80 + PANEL_INDEX. Duplicates cause CAN arbitration faults that
present as intermittent dropped frames rather than an obvious failure, so this
is checked mechanically instead of by eye.

Checks:
  1. Every panels/*.h defines PANEL_NAME and PANEL_INDEX.
  2. No two panels share a PANEL_INDEX.
  3. Every panel header has a row in panels/REGISTRY.md with a matching index.
  4. Every registry row has a corresponding header (no stale rows).
  5. The registry's "Next free index" is actually free and correct.
  6. Each row's Board column matches the PANEL_BOARD_<panel> mapping in the
     root CMakeLists.txt (panels absent from that mapping default to 4_3b),
     and that components/board/board_<board>.c actually exists. A wrong board is worse than a
     wrong index: the Waveshare 7" puts CAN where the 4.3B puts RS485, so
     the panel boots and looks fine with a permanently silent bus.
  7. Headless CAN nodes (REGISTRY.md -> "Headless CAN nodes", e.g. the
     gateway) share the index space: no panel and no node may take the same
     index, and each node's Kconfig default source address must match its
     row. "Next free index" is the highest index across both tables + 1.
  8. No index lands on a source address the coach's own equipment uses
     (RESERVED_ADDRS below) -- it would collide with the factory system.

Usage:
    python tools/check_panels.py            # human-readable report
    python tools/check_panels.py --matrix   # JSON panel list, for CI matrices
"""

import json
import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
PANEL_DIR = REPO / "panels"
REGISTRY = PANEL_DIR / "REGISTRY.md"
ROOT_CMAKE = REPO / "CMakeLists.txt"

DEFAULT_BOARD = "4_3b"

# Source addresses already used by the coach's factory equipment, seen on the
# bus survey (docs/BUS-SURVEY.md): the G6 controller, the factory wall
# switches, and the SeeLevel tank monitor.
RESERVED_ADDRS = {
    0x8F: "Firefly G6",
    0x9C: "factory wall switch",
    0x9D: "factory wall switch",
    0x9E: "factory wall switch",
    0x9F: "factory wall switch / light master",
    0xAF: "SeeLevel tank monitor",
}

# Headless nodes: project dir -> (Kconfig file, source-address symbol).
NODE_KCONFIG = {
    "gateway": ("gateway/main/Kconfig.projbuild", "FIREFLY_GW_SOURCE_ADDR"),
    "hub": ("hub/main/Kconfig.projbuild", "FIREFLY_HUB_SOURCE_ADDR"),
}

HEADLESS_HEADING = "## Headless CAN nodes"

# Not a real panel: it is the copy-me starting point and intentionally
# contains a placeholder index plus an #error guard.
SKIP = {"TEMPLATE.h"}

RE_NAME = re.compile(r'^\s*#define\s+PANEL_NAME\s+"([^"]*)"', re.MULTILINE)
RE_INDEX = re.compile(r"^\s*#define\s+PANEL_INDEX\s+(\d+)", re.MULTILINE)
RE_MINOR = re.compile(r"^\s*#define\s+PANEL_VERSION_MINOR\s+(\d+)", re.MULTILINE)
RE_ROW = re.compile(r"^\|\s*`([A-Za-z0-9_]+)`\s*\|\s*(\d+)\s*\|", re.MULTILINE)
# panel | index | source addr | board | ...
RE_ROW_BOARD = re.compile(
    r"^\|\s*`([A-Za-z0-9_]+)`\s*\|\s*\d+\s*\|[^|]*\|\s*`([A-Za-z0-9_.]+)`\s*\|",
    re.MULTILINE,
)
RE_NEXT = re.compile(r"\*\*Next free index:\s*(\d+)\*\*")
RE_CMAKE_BOARD = re.compile(
    r'^\s*set\(PANEL_BOARD_([A-Za-z0-9_]+)\s+"([A-Za-z0-9_.]+)"\)', re.MULTILINE
)


def load_panels():
    """Return {panel_name: (index, on_screen_name)} from panels/*.h."""
    panels, errors = {}, []
    for path in sorted(PANEL_DIR.glob("*.h")):
        if path.name in SKIP:
            continue
        text = path.read_text(encoding="utf-8")
        name, index = RE_NAME.search(text), RE_INDEX.search(text)
        if not index:
            errors.append(f"{path.name}: no #define PANEL_INDEX")
            continue
        if not name:
            errors.append(f"{path.name}: no #define PANEL_NAME")
            continue
        # The minor is the per-panel half of the version scheme
        # (main/firefly_version.h). It has an #ifndef fallback of 0, so a
        # header that omits it still builds and still reports v<major>.00 --
        # silently, which would let a panel-specific fix ship reading the
        # same version as the build it replaced and leave FLASHING.md's
        # "Recommended" column claiming a stale panel is current. Require it
        # explicitly so the omission is a CI failure, not a quiet default.
        minor = RE_MINOR.search(text)
        if not minor:
            errors.append(
                f"{path.name}: no #define PANEL_VERSION_MINOR "
                "(see panels/TEMPLATE.h; a new panel starts at 0)"
            )
            continue
        # Mirrors the #error guard in main/firefly_version.h -- the version
        # renders as v%u.%02u, so a minor above 99 would widen the field and
        # overflow FIREFLY_VERSION_BUF_LEN.
        if int(minor.group(1)) > 99:
            errors.append(
                f"{path.name}: PANEL_VERSION_MINOR {minor.group(1)} out of "
                "range (0-99; it renders as two digits)"
            )
            continue
        panels[path.stem] = (int(index.group(1)), name.group(1))
    return panels, errors


def load_registry():
    """Return ({panel: index}, {panel: board}, {node: index}, next_free, errors).

    Rows under the "Headless CAN nodes" heading (up to the next "## ")
    are nodes, not panels; every other table row is a panel.
    """
    if not REGISTRY.exists():
        return {}, {}, {}, None, [f"missing {REGISTRY.relative_to(REPO)}"]
    text = REGISTRY.read_text(encoding="utf-8")
    node_text = ""
    start = text.find(HEADLESS_HEADING)
    if start >= 0:
        end = text.find("\n## ", start + len(HEADLESS_HEADING))
        end = len(text) if end < 0 else end
        node_text = text[start:end]
        text = text[:start] + text[end:]
    rows = {m.group(1): int(m.group(2)) for m in RE_ROW.finditer(text)}
    boards = {m.group(1): m.group(2) for m in RE_ROW_BOARD.finditer(text)}
    nodes = {m.group(1): int(m.group(2)) for m in RE_ROW.finditer(node_text)}
    nxt = RE_NEXT.search(text) or RE_NEXT.search(node_text)
    return rows, boards, nodes, (int(nxt.group(1)) if nxt else None), []


def check_nodes(nodes):
    """Each node's Kconfig default source address must match its row."""
    errors = []
    for node, index in sorted(nodes.items()):
        if node not in NODE_KCONFIG:
            errors.append(
                f"headless node '{node}' has no NODE_KCONFIG entry in "
                f"tools/check_panels.py"
            )
            continue
        rel, symbol = NODE_KCONFIG[node]
        path = REPO / rel
        if not path.is_file():
            errors.append(f"headless node '{node}': missing {rel}")
            continue
        m = re.search(
            rf"config\s+{symbol}\b.*?default\s+(0x[0-9A-Fa-f]+|\d+)",
            path.read_text(encoding="utf-8"),
            re.DOTALL,
        )
        if not m:
            errors.append(f"headless node '{node}': no default for {symbol} in {rel}")
        elif int(m.group(1), 0) != 0x80 + index:
            errors.append(
                f"headless node '{node}': REGISTRY.md index {index} means source "
                f"addr 0x{0x80 + index:02X}, but {rel} defaults {symbol} to "
                f"{m.group(1)}"
            )
    return errors


def load_cmake_boards():
    """Return {panel: board} from the root CMakeLists.txt PANEL_BOARD_* map."""
    if not ROOT_CMAKE.exists():
        return {}, [f"missing {ROOT_CMAKE.relative_to(REPO)}"]
    text = ROOT_CMAKE.read_text(encoding="utf-8")
    return {m.group(1): m.group(2) for m in RE_CMAKE_BOARD.finditer(text)}, []


def main():
    panels, errors = load_panels()
    registry, reg_boards, nodes, next_free, reg_errors = load_registry()
    errors += reg_errors
    errors += check_nodes(nodes)
    cmake_boards, cmake_errors = load_cmake_boards()
    errors += cmake_errors

    def board_of(panel):
        return cmake_boards.get(panel, DEFAULT_BOARD)

    # 2. duplicate indices among actual panel headers
    by_index = {}
    for panel, (index, _) in panels.items():
        by_index.setdefault(index, []).append(panel)
    for node, index in nodes.items():
        by_index.setdefault(index, []).append(f"{node} (headless)")
    for index, owners in sorted(by_index.items()):
        if len(owners) > 1:
            errors.append(
                f"PANEL_INDEX {index} (source addr 0x{0x80 + index:02X}) used by "
                f"{', '.join(sorted(owners))} — indices must be unique"
            )
        addr = 0x80 + index
        if addr in RESERVED_ADDRS:
            errors.append(
                f"index {index} (source addr 0x{addr:02X}, {', '.join(sorted(owners))}) "
                f"collides with the coach's {RESERVED_ADDRS[addr]}"
            )

    # 3/4. header <-> registry agreement
    for panel, (index, _) in sorted(panels.items()):
        if panel not in registry:
            errors.append(
                f"'{panel}' has no row in panels/REGISTRY.md — add it "
                f"(index {index}, source addr 0x{0x80 + index:02X})"
            )
        elif registry[panel] != index:
            errors.append(
                f"'{panel}': header says index {index}, "
                f"REGISTRY.md says {registry[panel]}"
            )
    for panel in sorted(registry):
        if panel not in panels:
            errors.append(
                f"REGISTRY.md lists '{panel}' but panels/{panel}.h does not exist"
            )

    # 6. board agreement between the registry and the build's PANEL->BOARD map
    for panel in sorted(panels):
        want = board_of(panel)
        if panel not in reg_boards:
            errors.append(
                f"'{panel}': REGISTRY.md row has no Board column "
                f"(expected `{want}`)"
            )
        elif reg_boards[panel] != want:
            errors.append(
                f"'{panel}': REGISTRY.md says board `{reg_boards[panel]}`, "
                f"CMakeLists.txt maps it to `{want}`"
            )
        if not (REPO / "components" / "board" / f"board_{want}.c").is_file():
            errors.append(
                f"'{panel}': board `{want}` has no "
                f"components/board/board_{want}.c"
            )
    for panel in sorted(cmake_boards):
        if panel not in panels:
            errors.append(
                f"CMakeLists.txt maps board for '{panel}', "
                f"but panels/{panel}.h does not exist"
            )

    # 5. next-free bookkeeping
    if next_free is None:
        errors.append("REGISTRY.md has no '**Next free index: N**' line")
    elif panels:
        expected = max([i for i, _ in panels.values()] + list(nodes.values())) + 1
        if next_free in by_index or (0x80 + next_free) in RESERVED_ADDRS:
            errors.append(
                f"REGISTRY.md says next free index is {next_free}, "
                f"but it is already used by "
                f"{', '.join(by_index.get(next_free, [RESERVED_ADDRS.get(0x80 + next_free, '?')]))}"
            )
        elif next_free != expected:
            errors.append(
                f"REGISTRY.md says next free index is {next_free}, expected {expected}"
            )

    if "--matrix" in sys.argv:
        # CI consumes this to build one job per panel automatically.
        if errors:
            print("panel validation failed; run without --matrix", file=sys.stderr)
            return 1
        print(json.dumps(sorted(panels)))
        return 0

    print(f"{len(panels)} panel(s) defined in panels/\n")
    for panel, (index, screen) in sorted(panels.items(), key=lambda kv: kv[1][0]):
        print(f"  {panel:<16} index {index:<3} source addr 0x{0x80 + index:02X}"
              f"   board {board_of(panel):<6} \"{screen}\"")
    for node, index in sorted(nodes.items(), key=lambda kv: kv[1]):
        print(f"  {node:<16} index {index:<3} source addr 0x{0x80 + index:02X}"
              f"   headless")
    if next_free is not None:
        print(f"\n  next free      index {next_free:<3} "
              f"source addr 0x{0x80 + next_free:02X}")

    if errors:
        print(f"\nFAILED — {len(errors)} problem(s):", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1

    print("\nOK — indices unique, boards mapped, registry in sync.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
