# Browser simulator

All three panels on one web page, running the real screen code (`main/ui/`,
`components/ui_common/`, the panel headers and LVGL) compiled to WebAssembly.
They share one pretend coach, so a light switched on one panel shows on the
others. The sliders beside them set tank levels, battery, shore power and
solar.

**Online:** <https://gauthig.github.io/firefly-touch/>

**On your own computer:** download
[`index.html`](https://github.com/gauthig/firefly-touch/blob/gh-pages/index.html)
(the download button is at the top right) and open it in a browser. It is one file and needs no server, no install and
no internet. Use a 2023 or later version of Chrome, Edge, Firefox or Safari.

## Building it

Needs Python 3 and LLVM (`winget install LLVM.LLVM`, or `apt install clang
lld`). Run any `idf.py build` once first, so that LVGL is in
`managed_components/`. Then:

```
python sim/web/build.py
```

The result is `sim/build_web/index.html`.

**For your own coach:** change the panel headers in `panels/` (names, buttons, light
numbers) and build. Your page is that one local file, so nothing you do here changes the
online one. To put it online, publish it from your own fork.

Publishing this project's page it means committing that
one file to the `gh-pages` branch; GitHub serves it a minute or so later.

| File | What it is |
|---|---|
| `web_main.c` | joins the panel code to the page: display, touch, commands out, status in |
| `page.html` | the page and the pretend coach |
| `lv_conf.h`, `libc/` | LVGL settings and the few C library functions the code needs |
| `build.py` | compiles each panel and packs all three into the page |

Each panel gets the same amount of LVGL memory as the real device. In the
browser console, `sim.panels.map(p => [p.name, p.x.web_heap_peak()])` shows
the most each has used, in bytes.

What it does not show: the real G6's timing and quirks, CAN or ESP-NOW faults,
or how the panel hardware draws. Test those on a device.
