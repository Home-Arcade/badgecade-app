# BadgeCade app

The Nintendo 3DS app of [BadgeCade](https://badgecade.com), a fan revival of Nintendo Badge
Arcade. It sets a 3DS up (patches, Network ID, login), keeps it working (it finds and fixes
known problems when it opens), switches between BadgeCade, Pretendo and Nintendo, and sets
up [ScribbleLit](https://github.com/Home-Arcade/scribblelit) for Swapdoodle and Swapnote.

BadgeCade is a fan project. It is not affiliated with or endorsed by Nintendo.

**Just want to play?** Download
[BadgeCade.cia](https://github.com/Home-Arcade/badgecade-app/releases/latest/download/BadgeCade.cia),
install it with FBI and open BadgeCade with Wi-Fi on. The first time, it gets the rest of the app
(pictures, sounds and the Bunny) from badgecade.com by itself, and from then on it is the same app
as the website's. The [guide](https://badgecade.com/guide/) has every step.

## What's here

| Path | What it does |
|---|---|
| `source/main.c`, `ui.c`, `music.c`, `bunny.c` | The screens, the drawing, the sound and the 3D Bunny |
| `source/setup.c`, `update.c`, `net.c` | The setup list from the server, app updates, downloads |
| `source/nnid.c` | Network IDs, accounts and Friends |
| `source/wifi.c`, `sys.c` | Wi-Fi settings, tickets and system details |
| `source/livepatch*.c/.h`, `luma_*.c` | Patches in running modules; Luma3DS's folders and settings |
| `source/badge_*.c` | HOME Menu badge files |
| `source/autoreport.c`, `luma_dumps.c` | Error and crash reports |
| `source/sl_*` | ScribbleLit inside the app |
| `patches/ssl/` | BadgeCade's own SSL patch (`build.py` makes the `.ips`) |
| `updater/` | The small title that replaces the app during an update |
| `github/` | The small starter that is the CIA on GitHub (`build.sh` builds it) |
| `tests/` | Tests; the C ones run on a PC with stand-ins for the 3DS libraries |

## Building

You need Docker (the `devkitpro/devkitarm` image), makerom and bannertool.

    TOOLS_3DS=<folder with makerom and bannertool> ./github/build.sh   # the CIA on GitHub: needs nothing else
    TOOLS_3DS=<folder with makerom and bannertool> ./build.sh 1.0.0    # the whole app

The whole app's pictures, sounds and 3D model aren't in this repository, because many come from
Nintendo's game. Put your own at these places first:

- `gfx/`: the pictures named in `gfx/sprites.t3s`, and the Bunny's textures (`gfx/bunny_*.png`)
- `romfs/bunny/`: `model.bin` and the `.anm` files, made by `tools/bunny_convert.py`
- `romfs/music.wav`, `romfs/loading.wav`
- `meta/icon.png`, `meta/banner.wav` and `meta/banner.cgfx` (made by `tools/make_banner.py`)

Some tests also check BadgeCade's live setup list and are for our own server.

## License

Copyright (C) 2026 BadgeCade (neotechspurts).

This program is free software: you can redistribute it and/or modify it under the terms of
the GNU General Public License as published by the Free Software Foundation, either
version 3 of the License, or (at your option) any later version. See `LICENSE`.

It comes WITHOUT ANY WARRANTY. The names BadgeCade and ScribbleLit, and the pictures and
sounds, are not covered by this license. Libraries it uses: libctru, citro2d and citro3d
(zlib), curl, mbedTLS (Apache 2.0), jansson (MIT) and zlib.
