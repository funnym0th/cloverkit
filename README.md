<p align="center">
  <img src="data/icons/cloverkit-banner.svg" alt="CloverKit" width="640">
</p>

# CloverKit

CloverKit is a Linux desktop manager for NES Classic, Famicom Mini, Famicom
Mini Shonen Jump, SNES Classic, and Super Famicom Mini consoles running
`hakchi`. It is written in C++20 with Qt 6 and uses the same USB FEL and SSH
protocols as Hakchi2-CE, without Wine, Mono, or .NET.

Tested on a physical SNES Classic Edition, including game sync and Controller
Bridge. The other variants are untested on hardware and follow Hakchi2-CE's
formats and specifications.

## Screenshots

![Games view with built-in game selected](docs/screenshots/games-original.png)
![Games view with custom game and Canoe compatibility warning](docs/screenshots/games-custom-warning.png)
![Console info and storage view](docs/screenshots/console.png)
![Installed modules view](docs/screenshots/mods.png)
![Waiting for FEL mode dialog](docs/screenshots/fel-mode.png)

## Features

- Console discovery: detects consoles over USB FEL and SSH/mDNS and displays
  the system code, hardware ID, boot/kernel/script versions, storage usage, and
  game and save sizes.
- Game library: manages built-in and custom games with incremental sync, import
  from the console, folder splitting, custom folder hierarchies, box art search
  and download, metadata editing, and core selection.
- ROM tools: applies IPS/BPS patches and `.7z` compression on import (including
  Canoe `.sfrom`), edits Canoe SFROM headers and presets, manages Game Genie
  cheats, and warns about unsupported chips, mappers, PAL/60 Hz mismatches, or
  missing RetroArch core modules.
- Manage games offline in the Games tab. Choose a target console in Settings,
  then drag games into the library or use **Add More Games**.
- **File → Import Games from USB** copies custom games from a trusted drive
  without modifying it. Existing PC copies are kept. Matching deleted games
  are restored and selected.
- **Export to USB** previews changes before writing to the selected drive.
  Select the root of the USB data partition. FAT32 is recommended.

**USB testing status.** Import and export have been tested on a PC.
Loading the exported menu and launching games from an external USB drive
on a console are **untested**.
- Kernel and backups: installs, repairs, resets, and uninstalls the custom
  kernel with optional update checks; dumps the stock kernel, partitions, or
  full NAND; boots the recovery kernel from RAM over FEL; flashes U-Boot or
  partitions; and runs factory reset.
- Mods and settings: browses and installs `.hmod` packages from the Mod Hub or
  local files, and edits reset button combos, epilepsy protection, autofire,
  Famicom P2 Start, and extra emulator arguments.
- Save states: imports and exports `.clvs` saves, views thumbnails, and deletes
  save states.
- Controller Bridge: forwards console controllers over SSH to `/dev/uinput`.
- Console tools: captures framebuffer screenshots, opens SSH shell and SFTP
  shortcuts, exports `dmesg`, switches firmware, manages custom boot splashes
  (change, save current, disable, reset), and checks udev rules and USB
  networking in Tools → Connection Troubleshooting.

## Packages

Prebuilt packages are attached to [GitHub Releases](https://github.com/funnym0th/cloverkit/releases) and install the udev rules automatically:

- **`.rpm`** — Fedora 44+ (x86_64)
- **`.deb`** — Debian 12+ / Ubuntu 22.04+ (amd64)
- **`.AppImage`** — portable build for most x86_64 Linux distros (`glibc 2.35+`; click **Install Rule** once in Tools → Connection Troubleshooting). `.rpm`/`.deb` are recommended for native system theming.

## Requirements

- Linux with a C++20 compiler
- CMake 3.21+
- Qt 6.2+ (`Core`, `Gui`, `Widgets`, `Network`, `DBus`, `Test`)
- `libssh`, `libusb-1.0`, `zlib`, `pkg-config`
- Runtime: `p7zip` / `7z` for ROM compression and archive inspection

### Fedora

```sh
sudo dnf install gcc-c++ cmake pkgconf-pkg-config qt6-qtbase-devel libssh-devel libusb1-devel zlib-ng-compat-devel p7zip-plugins
```

### Debian / Ubuntu (Debian 12+, Ubuntu 22.04+)

```sh
sudo apt install g++ cmake pkg-config qt6-base-dev libgl-dev libssh-dev libusb-1.0-0-dev zlib1g-dev p7zip-full
```

### Arch Linux

```sh
sudo pacman -S gcc cmake pkgconf qt6-base libssh libusb zlib 7zip
```

## Build and run

```sh
cmake -S . -B build
cmake --build build
./build/cloverkit
```

Only FEL bootloader mode needs direct USB access. The bundled rule grants
access to the active local user on systems with udev and logind. Normal
console connections use networking.

After upgrading, check **Tools → Connection Troubleshooting**. If you see
**Update Permissions**, use it to disable the old broad USB rules and install
the FEL rule. A recognized local copy is preserved as
`/etc/udev/rules.d/99-hakchi.rules.disabled`. Review custom rules manually.
For a fresh portable install use **Install Rule**. Reconnect the device
after applying changes.

### USB networking and phone tethering

RPM and DEB packages install a pair of rules for udev and NetworkManager.
For AppImage or local builds, use **Tools → Connection Troubleshooting →
Install Network Rules** once, then reconnect the console. **Remove Network
Rules** removes local copies only. Reconnect after removal too. USB device
permissions for FEL are a separate setting.

The rules give Hakchi Classic USB interfaces a name like `hakchi21` and
reserve them for **CloverKit USB**. With CloverKit closed, plugging in a
console should be quiet. Your desktop may report **CloverKit USB** connecting
or disconnecting. Closing the app leaves an established link up until unplug.
Without the rules, the desktop may also try a generic wired connection.

CloverKit checks for a Hakchi Classic at startup and while running. When
one console needs an IPv4 address, CloverKit asks NetworkManager for a
temporary link-local connection. It expires when the console disconnects.
Saved profiles stay unchanged. If automatic setup fails, check the Activity
Log and use **Tools → Connection Troubleshooting → Configure** to retry.

Older versions of Connection Troubleshooting could change a saved wired
profile to link-local IPv4. This can affect any device that reuses the
profile and needs DHCP, including a tethered phone or USB Ethernet adapter.
Connect the affected device and check its active profile. If it previously
used DHCP and now shows **Link-Local**, restore **Automatic (DHCP)** on that
profile only, then reconnect the device. Leave intentional link-local
profiles unchanged.

## Install

```sh
cmake --install build --prefix /usr/local
```

This installs the `cloverkit` binary, `.desktop` entry, AppStream metadata
(`share/metainfo/cloverkit.metainfo.xml`), scalable SVG icon
(`share/icons/hicolor/scalable/apps/cloverkit.svg`), udev rules
(`share/cloverkit/udev`), and runtime assets (`share/cloverkit/data`).

## Tests

```sh
ctest --test-dir build --output-on-failure
```

The test suite covers FEL packet serialization, remote config parsing, SFROM
headers, TAR building, folder splitting, ROM patching, Game Genie codes, core
selection, and sync generation without a console or display server.

## Firmware safety

CloverKit writes to your console's firmware. **Keep your stock kernel backup.**

An interrupted kernel flash can usually be recovered via FEL because FEL lives
in the SoC BootROM. Lower-level operations (U-Boot flashing, system or NAND
partition writes, formatting user data, and factory reset) carry more risk. Use
stable power and never unplug the console during a write.

## Project layout

- `src/core`: console state, settings, task runner, asset management
- `src/fel`: Allwinner FEL protocol and USB transport
- `src/shell`: SSH shell and mDNS discovery
- `src/games`: library, SFROM headers, TAR, folders, Game Genie, ROM patching
- `src/tasks`: kernel, mod, save, backup, sync, Controller Bridge, and console tools
- `src/ui`: Qt 6 Widgets dialogs and main window
- `tests`: unit tests
- `data`: bundled metadata, icons, patches, and assets derived from Hakchi2-CE

## License and disclaimers

CloverKit is licensed under GPL-3.0. See [LICENSE](LICENSE) and
[NOTICE.md](NOTICE.md) for third-party attribution, including assets derived
from Hakchi2-CE and on-demand downloads from Team Shinkansen releases.

CloverKit is independent and is not affiliated with, endorsed by, or sponsored
by Nintendo or Team Shinkansen. Product names are used only to identify
compatibility. CloverKit does not include or distribute ROMs, BIOS files,
firmware dumps, or copyrighted game art.
