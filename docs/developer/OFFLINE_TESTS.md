# Offline checks

Run the commands below from the directory containing `CMakeLists.txt`. Windows PowerShell 5.1 or PowerShell 7 can invoke the runner. Choose the check that exercises the changed player behavior using the [public test pyramid](../../tests/README.md).

### Focused development

Use a reusable build directory for native tests. Ninja rebuilds the inputs of the selected targets. CTest runs exactly the names supplied. An unknown name fails the command.

```powershell
.\scripts\run_offline_checks.ps1 -Area Native -NativeTest hero_gear_edit,level_gear_normalization -BuildDir out/gear-tests -ReuseBuild
```

Run packaging, mission or lint checks independently. For the shortest Python iteration, an individual test file also runs directly.

```powershell
.\scripts\run_offline_checks.ps1 -Area Packaging
.\scripts\run_offline_checks.ps1 -Area Mission
.\scripts\run_offline_checks.ps1 -Area Lint
python -B tests/packaging/test_final_stand_random_roster.py
```

To check the mission code that will ship with LSSFS, pass the generated header from the same `LSS_FINAL_STAND_ROSTER_DIR` used by the build. This example uses inputs under `out/fs-roster`.

```powershell
.\scripts\run_offline_checks.ps1 -Area Mission -FinalStandMissionHeader out/fs-roster/final_stand_mission_lua.generated.h
```

This runs the standalone receiver, the portable Final Stand scenario and the same scenario against the Lua bytes in the header. The host equipment case checks all seven named cells when the Farseer enters SOLO with either her two-handed Executioner or her starter pistol and sword.

| Area | Tools | Coverage |
| --- | --- | --- |
| `Native` | CMake 3.21+, CTest, Ninja, i686 MinGW-w64 GCC and binutils | Registered CTests (`40` by default: `39` native C++ suites = `821` cases plus `lua_mission_suites` = `86` embedded Lua cases when `LSS_ENABLE_ALLURE=ON`, plus conditional `final_stand_host_equipment_roster` = `16` cases when `-DLSS_FINAL_STAND_ROSTER_DIR` is supplied), or the subset named by `-NativeTest` |
| `Packaging` | Python 3.10+ (optional `-GameExe` and `-CapstonePath`) | `14` pytest packaging suites (`103` parameterized cases); with `-GameExe`, also checks `DOW2.exe` byte pins and negative controls |
| `Binaries` | Python 3.10+ and `-BuiltArtifactsDir` (optional `-AllowMissingBinaries`) | Verifies built `LSS.dll`, `LssLauncher.exe`, `LSSFS.dll` and `LssFsLauncher.exe` (x86 PE32, no MinGW runtime DLLs, System32-only imports, exports); `-AllowMissingBinaries` lets you validate a partial build (e.g. only `LSS` or only `LSSFS`) |
| `Assets` | Python 3.10+, CMake, Node.js, FFDec, JDK 21, optional `Archive.exe` | Local game-input chain: art/cell tables, unified resource generator, matchmaking/hero/party/inventory movies and `LSS.sga` archive (supports `--allure-results-dir` / `LSS_ALLURE_RESULTS_DIR` emission) |
| `Mission` | Lua 5.1 | `6` standalone Lua 5.1 suites (`86` scenarios across configured receiver, Final Stand mission overlay, and SCAR AI/ability simulations; also run through CTest `lua_mission_suites`) |
| `Lint` | Python 3.10+ and Ruff | Python source lint in scripts, packaging and tests (`LSS_CPPCHECK` and `LSS_CLANG_TIDY` override Cppcheck and clang-tidy when running `scripts/lint.py` directly for native C++ lint) |

Use `-Compiler`, `-CMake`, `-CTest`, `-Python`, `-Lua`, `-CapstonePath`, `-BuiltArtifactsDir`, `-AllowMissingBinaries`, `LSS_RUFF`, `LSS_CPPCHECK`, or `LSS_CLANG_TIDY` to select installed tools or partial binary validation. Native builds and CTest run in successive stages, each using up to `-Jobs` workers. The default uses the logical processor count capped at eight. Four workers are a useful starting point on an eight-thread development PC. Use `-Jobs 1` to reproduce a failure serially. Give concurrent native runner invocations separate build directories.

### Local game-image, binary and asset runs

```powershell
# Check DOW2.exe pins + built LSS/LSSFS binaries alongside offline checks:
.\scripts\run_offline_checks.ps1 -BuildDir out/acceptance-01 -Lua lua5.1 `
  -GameExe "C:\Path\To\DOW2.exe" -CapstonePath "C:\Path\To\capstone-python" `
  -BuiltArtifactsDir out/build

# Check built release binaries alone (add -AllowMissingBinaries if only one variant is built):
.\scripts\run_offline_checks.ps1 -Area Binaries -BuiltArtifactsDir out/build -AllowMissingBinaries

# Run all 7 local asset/movie/archive producer tests:
.\scripts\run_offline_checks.ps1 -Area Assets -ArchivesDir "C:\Path\To\GameAssets\Archives" `
  -InputsDir out/lss-inputs -RosterJson out/lss-roster/last_stand_roster.json `
  -FfdecDir "C:\Path\To\ffdec" -JdkDir "C:\Path\To\jdk21" -Archiver "C:\Path\To\Archive.exe"
```

### Complete offline verification

CI invokes the default area on a fresh build directory with Lua 5.1 supplied. From a development checkout, choose a new directory under `out/` for each complete run.

```powershell
.\scripts\run_offline_checks.ps1 -BuildDir out/acceptance-01 -Lua lua5.1
```

Without a Lua 5.1 interpreter, the default local run reports the skipped mission checks. Explicit `-Area Mission` requires the interpreter. The settings persistence test writes in its isolated fixture root and reads each parent directory to validate that root. `-ReuseBuild` accepts a compatible tests-only Ninja build from this project for native iteration. The complete run uses a fresh tree.

### Unified Allure 3 results and HTML reports

```powershell
# Generate unified C++, Lua 5.1, and Python Allure results plus default multi-file HTML report:
.\scripts\run_offline_checks.ps1 -BuildDir out/allure-full/build -Lua lua5.1 `
  -AllureResultsDir out/allure-full/allure-results -AllureReport -AllureCli path\to\allure.cmd

# Generate and open the multi-file report immediately over local loopback HTTP (press Ctrl+C to stop):
.\scripts\run_offline_checks.ps1 -BuildDir out/allure-full/build -Lua lua5.1 `
  -AllureResultsDir out/allure-full/allure-results -AllureReport -OpenAllure -AllureCli path\to\allure.cmd

# Optional single-file portable HTML bundle (openable directly via file://):
.\scripts\run_offline_checks.ps1 -BuildDir out/allure-full/build -Lua lua5.1 `
  -AllureResultsDir out/allure-full/allure-results -AllureReport -AllureSingleFile -AllureCli path\to\allure.cmd
```

Default HTML reports (`singleFile: false`) keep `index.html` small (~10 KB) and load test widgets and attachments lazily from `widgets/*.json` and chunked `data/` files. Because browsers block `file://` CORS requests for `widgets/*.json`, default multi-file reports must be viewed over local HTTP via `-OpenAllure`, `allure open --host 127.0.0.1 <report-dir>`, or `python -m http.server 8765 --bind 127.0.0.1 --directory <report-dir>`. Pass `-AllureSingleFile` only when distributing a standalone single-HTML artifact.

Package construction, native Cppcheck and game acceptance have their own entry points. [Native build](BUILD.md) · [Allure reporting](ALLURE_REPORTING.md) · [Background Live QA](BACKGROUND_QA.md)
