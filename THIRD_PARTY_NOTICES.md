# Third-Party Notices and Intellectual Property Boundaries

## 1. Scope of the Project GNU GPLv3 License

Copyright (C) 2026 Last Stand Solo contributors. The [GNU General Public License v3.0 (GPLv3)](LICENSE) covers **only** original, project-authored material created for **Last Stand Solo (LSS / LSSFS)**, including:

- Project-authored C++, assembly, PowerShell, Python, CMake, and Lua source code, build recipes, and offline tests.
- Original launcher artwork and multi-resolution desktop icons (`assets/shared/launcher/` and `assets/final_stand/launcher/`).
- Project-authored localization catalogs (`assets/shared/localization/`) and repository documentation (`README.md`, `docs/`, etc.).

The GNU General Public License v3.0 covers derivative works and forks: any modified or redistributed copies of project-authored code covered by [`LICENSE`](LICENSE) must retain the applicable copyright and GPLv3 notices and remain open source under GPLv3.

The GNU General Public License v3.0 does **not** grant any rights over game binaries, extracted game archives or artwork, donor UI movies, game-derived outputs, short interoperability byte/RVA signatures referencing locally supplied executables, third-party community mods, or external build tools. See [Provenance and Distribution Boundaries](docs/legal/PROVENANCE.md) and [PROVENANCE-SCOPE.json](docs/legal/PROVENANCE-SCOPE.json) for the file-level inventory.

## 2. Game Intellectual Property & Trademarks

- **Games Workshop Limited:** *Warhammer 40,000*, *Dawn of War*, *Dawn of War II*, *Dawn of War II: Retribution*, *The Last Stand*, factions, characters, wargear, marks, logos, and all associated Warhammer 40,000 universe intellectual property are trademarks and/or copyright © Games Workshop Limited. All rights reserved.
- **Relic Entertainment, Inc. & SEGA Corporation:** *Warhammer 40,000: Dawn of War II - Retribution* was developed by **Relic Entertainment** (originally published by THQ in 2011; published by **SEGA Corporation** from 2013 — the Windows `DOW2.exe` `3.19.0.0` executable carries `© Sega Corporation`, with macOS/Linux ports handled by Feral Interactive; Relic Entertainment became independent in 2024 and self-publishes *Dawn of War II* on Steam).
- **Final Stand Community Development Team:** *Final Stand: The Last Stand Overhaul* is an independent community modification. Neither its archives nor `fsmods/LastStandPatch.dll` are redistributed by this repository; `LSSFS` only validates and interoperates with a user's existing local installation.

## 3. Unofficial Status & No Game Assets Distributed

This is an unofficial, non-commercial, fan-made modification and toolset. It is not affiliated with, endorsed by, sponsored by, or supported by **Games Workshop Limited**, **Relic Entertainment**, **SEGA Corporation**, **Valve Corporation**, or the **Final Stand** team.

- Running or building the product requires a legally owned local installation of *Warhammer 40,000: Dawn of War II - Retribution* (and an existing *Final Stand* installation for `LSSFS`).
- This repository does not distribute `DOW2.exe`, `SimEngine.dll`, `Localizer.dll`, vanilla `.sga` game archives, proprietary audio/video/artwork assets, or any DRM/anti-tamper bypass.

## 4. Build Tools, Toolchains & Runtime Libraries

External build tools and libraries are supplied separately and remain governed by their own licenses and notices:

- **i686 MinGW-w64 GCC & Binutils (MSYS2):** C++ builds link MinGW-w64 runtime components (`CRT`, `winpthreads`) statically (`-static -static-libgcc`). Binary redistributions must verify and comply with the applicable **MinGW-w64**, **winpthreads**, and **GNU GCC Runtime Library Exception 3.1** notice and source requirements for the exact toolchain package used.
- **zlib (Jean-loup Gailly and Mark Adler, zlib License):** `LssLauncher.exe`, `LssFsLauncher.exe`, and `LSSFS.dll` link the toolchain's static `libz.a` library strictly for in-process ZIP DEFLATE decompression — verifying and extracting self-update archives in the launchers, and staging native Final Stand `.pak` map payloads into isolated `LSSFS\Data` in `LSSFS.dll` (licensed under the permissive zlib License, GPLv3-compatible; no runtime DLL redistributed).
- **Separately Supplied Tools:** `CMake`, `Ninja`, `Python`, `Ruff`, `Cppcheck`, `FFDec`, `JDK`, and `DoW2 ToolBox Archive.exe` (only needed when regenerating UI movies/archives locally from owned game inputs).
