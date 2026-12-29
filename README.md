# Burnout 3: Takedown for the R36S (PortMaster)

[![PortMaster zip](../../actions/workflows/portmaster.yml/badge.svg)](../../actions/workflows/portmaster.yml)

Unofficial port of **Burnout 3: Takedown** (Xbox, PAL) to the R36S, a Linux handheld with an RK3326 chip, packaged for [PortMaster](https://portmaster.games/). It runs the game's own code, from the decompilation made for the [Burnout 3 Vita port](https://github.com/gt5juanpiquer-star/Burnout-3-Takedown-Vita), and draws with OpenGL ES.

> **No game data is included.** You need your own **PAL Xbox disc**. This project is not affiliated with Electronic Arts or Criterion Games.

<p><img src="ports/r36s/screenshots/2026-12-13/asp_4p3_race.png" width="32%"> <img src="ports/r36s/screenshots/2026-12-13/race100.png" width="32%"> <img src="ports/r36s/package/burnout3takedown/screenshot.png" width="32%"></p>

*Screenshots taken on an R36S.*

## Requirements

- An R36S with PortMaster. It has only been tested on **dArkOS**; other firmwares and RK3326 handhelds may work.
- Your own disc image (`.iso`) of the **Europe (En, Es, Nl, Sv)** edition. Other editions don't run, and the installer refuses them.
- About 2.8 GB free, besides the image.

## Installation

1. Get `burnout3takedown.zip` from the [releases](../../releases) or, signed in to GitHub, from the newest successful [PortMaster zip run](../../actions/workflows/portmaster.yml). A run's download is wrapped in a second zip: extract it once to get `burnout3takedown.zip`.
2. Put `burnout3takedown.zip` in PortMaster's `autoinstall` folder and open PortMaster, or extract it into the `ports` folder of your ROMs.
3. Copy your disc image into `ports/burnout3takedown`.
4. Start **Burnout 3 Takedown**. The first run installs the game from the image, which took 4 min 28 s on an R36S. If it is interrupted, start it again and it continues.
5. Once the game runs you can delete the image.

Controls, settings and troubleshooting are in the [port's readme](ports/r36s/package/burnout3takedown/README.md).

## Performance

Measured on an R36S in one race on Silver Lake, over 9 seconds. Other tracks and busy crashes will differ.

| Settings | Frame rate |
|--|--|
| Blur, bloom and reflections off, detail low, 50 fps lock | 50 fps |
| Everything high, 100% render scale | about 37 fps |

Races keep their real speed when the frame rate drops, instead of going into slow motion.

## Building

The [workflow](.github/workflows/portmaster.yml) builds the zip on GitHub and needs no game files. Pull requests are built as a check, and each one merged into `main` publishes a new [release](../../releases) with the zip, unless it only changes documents. A tag starting with `r36s-v` makes a release with that name.

To build it yourself on Debian or Ubuntu (or WSL) with `clang-18`, `lld-18`, `llvm-18`, `cmake`, `make`, `curl` and Python 3:

```bash
bash tools/r36s/fetch_deps.sh ~/r36s-deps
mkdir -p build/r36s/generated && cp tools/r36s/generated/* build/r36s/generated/
B3_DEPS=~/r36s-deps python3 tools/r36s/build.py --sin-generar
B3_SYSROOT=~/r36s-deps/sysroot bash tools/r36s/build_installer.sh build/r36s/xiso_install.aarch64
python3 tools/r36s/package.py --game build/r36s/burnout3.aarch64 --installer build/r36s/xiso_install.aarch64 \
  --vulkan-driver ~/r36s-deps/malisx2/libvulkan_malisx2.so --out dist
```

`tools/r36s/generated` holds code made from the game's executable by `tools/decomp/gen_faltan.py`. It only has to be made again, with your own `default.xbe`, when functions are added to the decompilation.

What was changed for the R36S, and how it was measured, is in the [change log](ports/r36s/CHANGES.md).

## PS Vita

This repository is a fork of the PS Vita port and still has its source. Its instructions, in Spanish and English, are in [docs/README.vita.md](docs/README.vita.md).

## Credits and licenses

- The [Burnout 3 Vita port](https://github.com/gt5juanpiquer-star/Burnout-3-Takedown-Vita) and its decompilation, which this port is built on.
- [vitaGL](https://github.com/Rinnegatamante/vitaGL) by **Rinnegatamante**, whose behaviour the renderer follows: LGPL-3.0.
- [FFmpeg](https://ffmpeg.org/) 9.0.2 (WMA v2 decoder only): LGPL-2.1 or later, unmodified.
- [SDL2](https://www.libsdl.org/), [glslang](https://github.com/KhronosGroup/glslang) and [MaliSX2](https://github.com/bmdhacks/malisx2) (for the optional Vulkan renderer).
- Full notices are in [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt), and the license texts are in [LICENSES](LICENSES/) and the port's [licenses folder](ports/r36s/package/burnout3takedown/licenses/).

---
*Burnout and Burnout 3: Takedown are trademarks of Electronic Arts Inc.*
