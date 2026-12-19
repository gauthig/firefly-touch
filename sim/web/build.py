#!/usr/bin/env python3
"""Build the browser simulator: one self-contained HTML file with all three panels.

    python sim/web/build.py            # writes sim/build_web/index.html

Needs clang with the wasm32 target and wasm-ld (the LLVM Windows installer, or
`apt install clang lld`), and LVGL in managed_components/ (any idf.py build
fetches it). See README.md beside this file.
"""
import base64
import os
import pathlib
import shutil
import subprocess
import sys
import zlib
from concurrent.futures import ThreadPoolExecutor

WEB = pathlib.Path(__file__).resolve().parent
REPO = WEB.parent.parent
OUT = REPO / "sim" / "build_web"
LVGL = REPO / "managed_components" / "lvgl__lvgl"
COMP = REPO / "components"

# LVGL memory in KB, as each panel's sdkconfig sets it (main_cabinet: 128 plus
# the 192 KB PSRAM pool that board_lcd7b.c adds).
PANELS = {"main_cabinet": 320, "mid_coach": 128, "bedroom_remote": 128}

FLAGS = ["--target=wasm32", "-O2", "-std=gnu11", "-mbulk-memory", "-ffunction-sections",
         "-fdata-sections", "-DLV_CONF_INCLUDE_SIMPLE", f"-I{WEB / 'libc'}", f"-I{WEB}",
         f"-I{LVGL}"]
PANEL_FLAGS = ["-Wall", "-Wextra", "-Wno-unused-variable",          # TAG: logging is a stub
               "-Wno-tautological-constant-out-of-range-compare"] + [f"-I{p}" for p in (
    REPO / "sim" / "stubs", REPO / "main", REPO / "main" / "ui", REPO / "panels",
    *(COMP / c / "include" for c in
      ("ui_common", "rvc_protocol", "jbd_bms", "renogy_solar", "easytouch")))]


def find(tool):
    path = shutil.which(tool) or shutil.which(tool, path=r"C:\Program Files\LLVM\bin")
    if not path:
        sys.exit(f"{tool} not found -- install LLVM (clang and lld)")
    return path


def main():
    clang, ld = find("clang"), find("wasm-ld")
    if not (LVGL / "lvgl.h").exists():
        sys.exit(f"LVGL not found at {LVGL} -- run an idf.py build first")
    OUT.mkdir(parents=True, exist_ok=True)

    def cc(job):
        src, obj, extra = job
        cmd = [clang, *FLAGS, *extra, "-c", str(src), "-o", str(obj)]
        res = subprocess.run(cmd, capture_output=True, text=True, check=False)
        if res.stderr:
            print(res.stderr, file=sys.stderr)
        if res.returncode:
            raise RuntimeError(f"failed: {src}")

    jobs, objs = [], {p: [] for p in PANELS}

    def add(src, panels, extra=()):
        obj = OUT / f"{panels[0] if len(panels) == 1 else 'all'}_{len(jobs)}.o"
        jobs.append((src, obj, list(extra)))
        for p in panels:
            objs[p].append(obj)

    every = list(PANELS)
    add(WEB / "libc" / "libc.c", every, ["-fno-builtin"])
    for src in sorted((LVGL / "src").rglob("*.c")):
        if src.name == "lv_sprintf_builtin.c":
            add(src, every, ["-DLV_USE_FLOAT=1"])      # %f in snprintf
        elif src.parent.name == "builtin":
            for p, kb in PANELS.items():               # the memory pool
                add(src, [p], [f"-DLV_MEM_SIZE={kb * 1024}u"])
        else:
            add(src, every)
    shared = [*sorted((REPO / "main" / "ui").glob("*.c")), WEB / "web_main.c",
              *sorted((COMP / "ui_common").glob("*.c")),
              *(COMP / c / f"{c}_protocol.c" for c in ("jbd_bms", "renogy_solar", "easytouch")),
              COMP / "rvc_protocol" / "rvc_protocol.c"]
    for p in PANELS:
        extra = PANEL_FLAGS + [f'-DPANEL_CONFIG_HEADER="{p}.h"']
        if p == "main_cabinet":
            extra.append("-DUI_METRICS_LARGE=1")
        for src in shared:
            add(src, [p], extra)

    try:
        with ThreadPoolExecutor(os.cpu_count()) as pool:
            list(pool.map(cc, jobs))
        page = (WEB / "page.html").read_text(encoding="utf-8")
        for p in PANELS:
            wasm, rsp = OUT / f"{p}.wasm", OUT / f"{p}.rsp"
            # Windows limits a command line, so the object list goes in a file.
            rsp.write_text("\n".join(f'"{o.as_posix()}"' for o in objs[p]))
            subprocess.run([ld, "--no-entry", "--gc-sections", "--strip-all",
                            "-z", "stack-size=262144", f"@{rsp}", "-o", str(wasm)], check=True)
            rsp.unlink()
            data = wasm.read_bytes()
            packed = base64.b64encode(zlib.compress(data, 9)).decode()
            if page.count(f"@@{p}@@") != 1:
                sys.exit(f"page.html has no place for {p}")
            page = page.replace(f"@@{p}@@", packed)
            print(f"{p}: {len(data) // 1024} KB, {len(packed) // 1024} KB in the page")
    finally:
        for _, obj, _ in jobs:
            obj.unlink(missing_ok=True)
    out = OUT / "index.html"
    out.write_text(page, encoding="utf-8", newline="\n")
    print(f"wrote {out} ({out.stat().st_size // 1024} KB)")


if __name__ == "__main__":
    main()
