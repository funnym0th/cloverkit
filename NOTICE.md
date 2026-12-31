# Notices & Third-Party Attribution

CloverKit is free software licensed under the **GNU General Public License v3.0 (GPL-3.0)** — see [LICENSE](LICENSE) for the full license text.

## Upstream Hakchi2 & Hakchi2-CE

CloverKit is an independent native Linux (C++20 / Qt 6) desktop manager compatible with the on-console `hakchi` environment and protocol created by the Hakchi2 and Hakchi2-CE projects:

- **Hakchi2 & Hakchi2-CE** — Copyright (C) Alexey "Cluster" Avdyukhin, madmonkey, DanTheMan827, Princess Daphie, Skogaby, Team Shinkansen, and contributors.
  - License: GNU General Public License v3.0 (GPL-3.0)
  - Upstream repository: <https://github.com/TeamShinkansen/Hakchi2-CE>
  - Bundled GPLv3 data, scripts, and assets derived from Hakchi2-CE:
    - `data/desktop_entries/` (NES/Famicom/SNES/Super Famicom Mini `.desktop` metadata entries)
    - `data/snescarts.xml`, `data/nescarts.xml`, `data/GameGenieDB.xml`
    - `data/default_covers/` (unmodified cartridge and app placeholders from [Hakchi2 CE images](https://github.com/TeamShinkansen/Hakchi2-CE/tree/4fb3092c29cd39a85504bd75889ffb18e749a704/hakchi_gui/images))
    - `data/folder_images/` (stock folder icon graphics)
    - `data/patches/` (`.ips` ROM compatibility patches)
    - `data/fes1.bin`, `data/splash.gz`
    - `data/mods/hmods/` (`clovercon.hmod`, `copyleft.hmod`, `font_remount.hmod`, `gamepath-cleanup.hmod`, `ntfs-3g.hmod`, `tiny7zx.hmod`)
    - `data/tools/arm/kexec.static` (static ARM `kexec-tools` binary for RAM recovery memboot; upstream Linux `kexec-tools` is licensed under GPL-2.0 — <https://git.kernel.org/pub/scm/utils/kernel/kexec/kexec-tools.git>)
  - Supplemental on-console recovery assets (`hakchi.hmod`, `detached-fallback`) downloaded on demand from Team Shinkansen's official GitHub releases (<https://github.com/TeamShinkansen/Hakchi2-CE/releases>).

## System Libraries

- **Qt 6** (Core, Gui, Widgets, Network, Test) — LGPLv3 / GPLv3 (<https://www.qt.io/>)
- **libssh** — LGPLv2.1+ (<https://www.libssh.org/>)
- **libusb-1.0** — LGPLv2.1+ (<https://libusb.info/>)
- **zlib** — zlib License (<https://zlib.net/>)
- **KDE Breeze Icons** — LGPLv3+ (<https://invent.kde.org/frameworks/breeze-icons>)
