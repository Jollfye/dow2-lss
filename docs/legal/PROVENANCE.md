# Provenance and distribution boundaries

The project includes original code and recipes, game-derived facts and byte
sequences, and references to separately supplied game assets and tools. A
source checkout and a player binary ZIP are different distributions and need
separate review. Input hashes, build success and a local package do not grant
distribution rights.

## Project-authored material

Copyright (C) 2026 Last Stand Solo contributors. All original project-authored source code, build and packaging scripts, tests, localization catalogs, launcher artwork, and documentation are licensed under the **[GNU General Public License v3.0 (GPLv3)](../../LICENSE)**. Any derivative works or modified distributions of covered project-authored code must remain open source under GPLv3 and retain the applicable copyright and license notices. In mixed files referencing game offsets or short interoperability windows, GPLv3 applies strictly to the original project-authored code.

### Launcher artwork and icons

Original hero banners (`assets/shared/launcher/lss_banner.png`,
`assets/final_stand/launcher/lssfs_banner.png`) and multi-resolution icons
(`assets/shared/launcher/lss_icon.ico`,
`assets/final_stand/launcher/lssfs_icon.ico`) embedded into `LssLauncher.exe`
and `LssFsLauncher.exe` are project-authored UI artwork with no extracted game
pixels or embedded trademarks.

### Documentation and website key art

The uncropped `2048x1152` master artwork ([hero_banner_full.png](../../assets/shared/docs/hero_banner_full.png)) is the canonical source for the derived repository banner ([hero_banner.png](../../assets/shared/docs/hero_banner.png), `1600x555`), player site hero backdrop ([hero_banner.jpg](../../site/assets/hero_banner.jpg), `1600x620`), and OpenGraph social card ([og_card.jpg](../../site/assets/og_card.jpg), `1200x630`). Because this unofficial non-commercial fan art depicts *Warhammer 40,000* factions and iconography owned by Games Workshop Limited, it is excluded from the [GNU General Public License v3.0](../../LICENSE) grant; see [Third-Party Notices](../../THIRD_PARTY_NOTICES.md) and [the scope ledger](PROVENANCE-SCOPE.json).

### Localization

The four project-authored catalog sources in [assets/shared/localization/](../../assets/shared/localization/) (`ui_labels.json`, `tooltips.json`, `start_block_tooltips.json`, `translations.json`) and generator (`scripts/lss_locale_catalogs.py`) produce the ten language catalogs for `LSS` and `LSSFS` (`LSS.ucs` / `LSSFS.ucs`) and are licensed under [GNU General Public License v3.0](../../LICENSE). Any referenced game terms or proper nouns remain governed by the notices in [Third-Party Notices](../../THIRD_PARTY_NOTICES.md); see [the scope ledger](PROVENANCE-SCOPE.json) for catalog provenance and scope.

## Game-derived inputs and outputs

The game executable, extracted game data, donor movies and original descriptor
are supplied by the developer. UI recipes generate mixed game-derived movies
and archives locally. The art and cell recipes derive catalogue rows from
owned game data and archive indices. These inputs and outputs are outside
the scope of the project [GNU General Public License v3.0](../../LICENSE) (see
[Third-Party Notices](../../THIRD_PARTY_NOTICES.md)).

Some source files also contain short interoperability byte windows referencing
the locally supplied game binaries, including `src/variants/lss/runtime/hooks/native_last_stand_installation.h`,
`src/adapters/dow2/ui/controls/native_stub_page_allocator.h`, and
`src/adapters/dow2/match_admission/lobby_start_slots.cpp`. These interoperability
sequences are excluded from the project GPLv3 grant and rely on the caller's owned game binaries.

The hero editor, equipment preview and army-paint guards use 22 code windows
generated from the locally supplied `DOW2.exe`. The results screen and local
progression checks use 17 more windows from that executable. The source recipe
lists their locations and lengths. The generated headers stay with the local
build inputs.

The hero and inventory preview adapters derive 39 more windows from the same
local executable. The paint adapter also checks two short windows from the
installed Localizer module. Those two checks are part of the source review.

## Third-party tools and binary outputs

CMake, Ninja, Python, i686 MinGW-w64, Ruff, Cppcheck, FFDec, JDK and DoW2 ToolBox
are supplied separately for the relevant build or resource steps. Their names
and pins are not a rights grant. For any intended source or binary distribution,
identify the components actually included and provide applicable licenses,
notices, source or other obligations.

The native recipes request static MinGW runtime linking. The
[GNU GCC Runtime Library Exception](https://www.gnu.org/licenses/gcc-exception-3.1.en.html)
and its [FAQ](https://www.gnu.org/licenses/gcc-exception-3.1-faq.html.en)
describe conditions for eligible runtime files; static linking alone neither
establishes nor rules out obligations for the actual components in a build.

The LSSFS stage records the native Final Stand patch as a local input.
Apply checks and copies it from the player's supported Final Stand installation.
The stage payload contains the LSSFS runtime DLL.

For a player ZIP, record the hashes of its EXE and runtime DLL and use
their linker maps to identify selected archive members and startup
objects. The PE import table records external DLL dependencies. Compiler
dependency records identify the headers to inspect. Use the package
versions and notice files that supplied the measured inputs. MinGW-w64
publishes separate notices for the CRT and winpthreads. The Windows EXE
can also contain the system application manifest supplied by MSYS2, and
`LssLauncher.exe`, `LssFsLauncher.exe`, and `LSSFS.dll` statically link `zlib`
(`libz.a`, zlib License) for in-process ZIP DEFLATE decompression.
[MinGW-w64 CRT notices](https://github.com/mingw-w64/mingw-w64/blob/master/COPYING.MinGW-w64-runtime/COPYING.MinGW-w64-runtime.txt)
· [winpthreads notices](https://github.com/mingw-w64/mingw-w64/blob/master/mingw-w64-libraries/winpthreads/COPYING)
· [MSYS2 application manifest package](https://packages.msys2.org/packages/mingw-w64-i686-windows-default-manifest)
· [zlib License](https://zlib.net/zlib_license.html)

The [scope ledger](PROVENANCE-SCOPE.json) records the file-level GNU GPLv3 scope, excluded game-derived material, and external build/runtime notice obligations. Source checkouts and compiled binary ZIP packages carry distinct third-party runtime notice obligations (see [Third-Party Notices](../../THIRD_PARTY_NOTICES.md)).
