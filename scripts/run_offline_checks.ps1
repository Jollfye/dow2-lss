param(
    [string]$BuildDir = 'out/offline-checks',
    [string]$Compiler = '',
    [string]$CMake = 'cmake',
    [string]$CTest = 'ctest',
    [string]$Python = 'python',
    [string]$Lua = '',
    [string]$FinalStandMissionHeader = '',
    [string]$GameExe = '',
    [string]$CapstonePath = '',
    [string]$BuiltArtifactsDir = '',
    [switch]$AllowMissingBinaries,
    [string]$ArchivesDir = '',
    [string]$InputsDir = '',
    [string]$RosterJson = '',
    [string]$FfdecDir = '',
    [string]$JdkDir = '',
    [string]$Archiver = '',
    [switch]$KeepAssetOutput,
    [int]$Jobs = 0,
    [ValidateSet('All', 'Native', 'Packaging', 'Mission', 'Lint', 'Binaries', 'Assets')]
    [string]$Area = 'All',
    [string[]]$NativeTest = @(),
    [switch]$ReuseBuild,
    [string]$AllureResultsDir = '',
    [switch]$AllureReport,
    [switch]$AllureSingleFile,
    [string]$AllureCli = '',
    [switch]$OpenAllure,
    [string]$Lua51SourceDir = '',
    [string[]]$CMakeArg = @()
)

$ErrorActionPreference = 'Stop'
$sourceRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path

function Find-Application([string]$Name) {
    $command = Get-Command -Name $Name -CommandType Application -ErrorAction Stop |
        Select-Object -First 1
    return $command.Source
}

function Test-FullPath([string]$Value) {
    return [System.IO.Path]::IsPathRooted($Value) -and ($Value -match '^[A-Za-z]:[\\/]|^\\\\')
}

function Resolve-InputPath([string]$Value, [string]$Label, [bool]$ExpectContainer) {
    $candidate = $Value
    if (-not (Test-FullPath $Value)) {
        $underSource = Join-Path $sourceRoot $Value
        $underCwd = Join-Path (Get-Location).Path $Value
        $pathType = if ($ExpectContainer) { 'Container' } else { 'Leaf' }
        if (Test-Path -LiteralPath $underSource -PathType $pathType) {
            $candidate = $underSource
        }
        elseif (Test-Path -LiteralPath $underCwd -PathType $pathType) {
            $candidate = $underCwd
        }
        else {
            $candidate = $underSource
        }
    }
    $expectedType = if ($ExpectContainer) { 'Container' } else { 'Leaf' }
    if (-not (Test-Path -LiteralPath $candidate -PathType $expectedType)) {
        throw "Missing ${Label}: $candidate"
    }
    return (Resolve-Path -LiteralPath $candidate).Path
}

function ConvertTo-NativeArgument([string]$Value) {
    $escaped = [regex]::Replace($Value, '(\\*)"', '$1$1\"')
    $escaped = [regex]::Replace($escaped, '(\\+)$', '$1$1')
    return '"' + $escaped + '"'
}

function Invoke-CheckedNative {
    param(
        [string]$Executable,
        [string[]]$Arguments,
        [string]$Label,
        [switch]$CaptureOutput
    )

    $displayArguments = ($Arguments | ForEach-Object { ConvertTo-NativeArgument $_ }) -join ' '
    [Console]::Out.WriteLine("[$Label] $Executable $displayArguments")
    $start = [System.Diagnostics.ProcessStartInfo]::new()
    $start.FileName = $Executable
    $start.WorkingDirectory = $sourceRoot
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.WindowStyle = [System.Diagnostics.ProcessWindowStyle]::Hidden
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $start.Arguments = $displayArguments

    $process = [System.Diagnostics.Process]::new()
    $process.StartInfo = $start
    $stageTimer = [System.Diagnostics.Stopwatch]::StartNew()
    try {
        if (-not $process.Start()) { throw "Could not start $Label" }
        $stdoutTask = $process.StandardOutput.ReadToEndAsync()
        $stderrTask = $process.StandardError.ReadToEndAsync()
        $process.WaitForExit()
        $stageTimer.Stop()
        $stdout = $stdoutTask.GetAwaiter().GetResult()
        $stderr = $stderrTask.GetAwaiter().GetResult()
        if ($stdout -and (-not $CaptureOutput -or $process.ExitCode -ne 0)) {
            [Console]::Out.Write($stdout)
        }
        if ($stderr) { [Console]::Error.Write($stderr) }
        if ($process.ExitCode -ne 0) {
            throw "$Label failed with exit code $($process.ExitCode)"
        }
        [Console]::Out.WriteLine("[$Label] exit 0 ($([math]::Round($stageTimer.Elapsed.TotalSeconds, 2))s)")
        if ($CaptureOutput) { return $stdout }
    }
    finally {
        $process.Dispose()
    }
}

function Invoke-NativeChecks {
    $configure = @('--preset', 'mingw-x86-tests', '-B', $buildPath, '-DBUILD_TESTING=ON',
                   "-DLSS_TEST_FIXTURE_ROOT=$fixturePath")
    if ($compilerPath) { $configure += "-DLSS_CXX_COMPILER=$compilerPath" }
    if ($lua51SrcPath) { $configure += "-DLSS_LUA51_SOURCE_DIR=$lua51SrcPath" }
    if ($CMakeArg.Count) { $configure += $CMakeArg }
    Invoke-CheckedNative $cmakeExe $configure 'Configure available-only'

    $requiredTests = @(
        'session_rules',
        'open_party_sync',
        'lobby_invite_link',
        'lobby_invite_ui_and_config',
        'online_compatibility_identity',
        'guest_lobby_projection',
        'lobby_rank_emblem',
        'launcher_version',
        'uri_protocol_and_join',
        'lobby_text_catalog',
        'companion_lobby_loadout_presentation',
        'hero_gear_edit',
        'hero_selection_roster_identity',
        'local_match_map_selection',
        'lobby_return_lifecycle',
        'lobby_mode_selection',
        'native_last_stand_party_snapshot',
        'native_lobby_wargear_hover',
        'companion_slot_controls',
        'companion_ready_settings',
        'host_editor_draft',
        'host_native_editor',
        'host_fscommand_replay',
        'companion_settings_projection',
        'match_runtime',
        'level_gear_normalization',
        'editor_draft',
        'twin_linked_preview',
        'final_stand_host_equipment',
        'final_stand_summon_portraits',
        'final_stand_wargear_icons',
        'final_stand_native_map_stage',
        'native_ui_stub_page_search',
        'config_contract',
        'install_primitives',
        'launcher_install_lss',
        'launcher_install_lssfs',
        'config_persistence'
    )
    $filter = @()
    $targets = @('lss-tests')
    if ($selectedTests.Count) {
        $requiredTests = $selectedTests
        $filter = @('-R', ('^(' + ($selectedTests -join '|') + ')$'))
        $targets = @($selectedTests | ForEach-Object { "lss_${_}_test" })
    }
    $discoveryArgs = @('--test-dir', $buildPath, '--show-only=json-v1') + $filter
    $ctestJson = Invoke-CheckedNative $ctestExe $discoveryArgs 'Discover CTests' -CaptureOutput
    $catalog = $ctestJson | ConvertFrom-Json
    foreach ($testName in $requiredTests) {
        if (@($catalog.tests | Where-Object { $_.name -ceq $testName }).Count -ne 1) {
            throw "Required CTest missing or duplicated: $testName"
        }
    }
    $buildArgs = @('--build', $buildPath, '--target') + $targets + @('--parallel', "$workerJobs")
    Invoke-CheckedNative $cmakeExe $buildArgs 'Build test targets'
    $testArgs = @('--test-dir', $buildPath, '--parallel', "$workerJobs", '--output-on-failure', '--no-tests=error') + $filter
    Invoke-CheckedNative $ctestExe $testArgs 'Run CTests'
}

function Get-ReusedCompiler([string]$Tree, [string]$ExpectedCompiler) {
    # Keep incremental builds on the same project, generator, preset and compiler.
    $cacheFile = Join-Path $Tree 'CMakeCache.txt'
    if (-not (Test-Path -LiteralPath $cacheFile -PathType Leaf)) {
        throw "No CMake cache to reuse in $Tree"
    }
    $cache = @{}
    foreach ($line in Get-Content -LiteralPath $cacheFile) {
        if ($line -match '^([A-Z_]+):[^=]+=(.*)$') { $cache[$Matches[1]] = $Matches[2] }
    }
    if ($cache.CMAKE_GENERATOR -cne 'Ninja' -or $cache.LSS_TESTS_ONLY -notin 'TRUE','ON','1' -or
        $cache.BUILD_TESTING -notin 'TRUE','ON','1' -or
        -not $cache.CMAKE_HOME_DIRECTORY -or [IO.Path]::GetFullPath($cache.CMAKE_HOME_DIRECTORY) -ne $sourceRoot -or
        -not $cache.CMAKE_CACHEFILE_DIR -or [IO.Path]::GetFullPath($cache.CMAKE_CACHEFILE_DIR) -ne $Tree -or
        -not $cache.LSS_CXX_COMPILER -or -not (Test-Path -LiteralPath $cache.LSS_CXX_COMPILER -PathType Leaf)) {
        throw "ReuseBuild requires this project's Ninja tests-only cache in $Tree"
    }
    $cachedCompiler = (Resolve-Path -LiteralPath $cache.LSS_CXX_COMPILER).Path
    if ($ExpectedCompiler -and $ExpectedCompiler -ne $cachedCompiler) {
        throw "ReuseBuild compiler differs from the compiler in $cacheFile"
    }
    return $cachedCompiler
}

$runNative = $Area -in 'All', 'Native'
$runPackaging = $Area -in 'All', 'Packaging'
$runMission = $Area -in 'All', 'Mission'
$runLint = $Area -in 'All', 'Lint'
$runBinaries = ($Area -eq 'Binaries') -or ($Area -eq 'All' -and [bool]$BuiltArtifactsDir)
$runAssets = ($Area -eq 'Assets')

if ($FinalStandMissionHeader) {
    if (-not $runMission) { throw 'FinalStandMissionHeader requires -Area Mission or All.' }
    $FinalStandMissionHeader = Resolve-InputPath $FinalStandMissionHeader 'Final Stand mission header' $false
    if ([IO.Path]::GetExtension($FinalStandMissionHeader) -cne '.h') {
        throw "Expected a generated Final Stand mission header: $FinalStandMissionHeader"
    }
}
if (($ReuseBuild -or $PSBoundParameters.ContainsKey('NativeTest')) -and $Area -ne 'Native') {
    throw 'NativeTest and ReuseBuild require -Area Native.'
}
if ($GameExe) {
    if ($Area -notin 'All', 'Packaging') { throw 'GameExe requires -Area Packaging or All.' }
    $gameExePath = Resolve-InputPath $GameExe 'DOW2.exe' $false
}
if ($CapstonePath) {
    if (-not $GameExe) { throw 'CapstonePath requires -GameExe.' }
    $capstoneDirPath = Resolve-InputPath $CapstonePath 'Capstone package directory' $true
}
if ($Area -eq 'Binaries' -and -not $BuiltArtifactsDir) {
    throw 'Area Binaries requires -BuiltArtifactsDir.'
}
if ($BuiltArtifactsDir) {
    if ($Area -notin 'All', 'Binaries') { throw 'BuiltArtifactsDir requires -Area Binaries or All.' }
    $builtArtifactsPath = Resolve-InputPath $BuiltArtifactsDir 'built artifacts directory' $true
}
if ($AllowMissingBinaries -and -not $runBinaries) {
    throw 'AllowMissingBinaries requires -Area Binaries or -BuiltArtifactsDir.'
}
$hasAssetFlag = [bool]($ArchivesDir -or $InputsDir -or $RosterJson -or $FfdecDir -or $JdkDir -or $Archiver -or $KeepAssetOutput)
if ($hasAssetFlag -and -not $runAssets) {
    throw 'Asset producer flags require -Area Assets.'
}
if ($runAssets) {
    if (-not ($ArchivesDir -and $InputsDir -and $RosterJson -and $FfdecDir -and $JdkDir)) {
        throw 'Area Assets requires -ArchivesDir, -InputsDir, -RosterJson, -FfdecDir, and -JdkDir.'
    }
    $archivesPath = Resolve-InputPath $ArchivesDir 'ArchivesDir' $true
    $inputsPath = Resolve-InputPath $InputsDir 'InputsDir' $true
    $rosterPath = Resolve-InputPath $RosterJson 'RosterJson' $false
    $ffdecPath = Resolve-InputPath $FfdecDir 'FfdecDir' $true
    $jdkPath = Resolve-InputPath $JdkDir 'JdkDir' $true
    $archiverPath = if ($Archiver) { Resolve-InputPath $Archiver 'Archiver' $false } else { '' }
}

$selectedTests = @(foreach ($argument in $NativeTest) {
    foreach ($entry in ($argument -split ',')) {
        $name = $entry.Trim()
        if ($name -cnotmatch '^[a-z][a-z0-9_]*$') { throw "Invalid CTest name '$entry'." }
        $name
    }
})
if ($PSBoundParameters.ContainsKey('NativeTest') -and -not $selectedTests.Count) { throw 'NativeTest cannot be empty.' }
$selectedTests = @($selectedTests | Select-Object -Unique)
if (-not $PSBoundParameters.ContainsKey('BuildDir') -and $Area -ne 'All') {
    $BuildDir = if ($runNative) { 'out/offline-native' } else { 'out/offline-scripts' }
}

# Use a workspace-owned temporary directory in every area. A complete run always starts fresh.
$outputRoot = [System.IO.Path]::GetFullPath((Join-Path $sourceRoot 'out')).TrimEnd([char[]]@('\', '/'))
if (Test-FullPath $BuildDir) {
    $buildPath = [System.IO.Path]::GetFullPath($BuildDir)
}
else {
    $buildPath = [System.IO.Path]::GetFullPath((Join-Path $sourceRoot $BuildDir))
}
$outputPrefix = $outputRoot + [System.IO.Path]::DirectorySeparatorChar
if (-not $buildPath.StartsWith($outputPrefix, [System.StringComparison]::OrdinalIgnoreCase)) {
    throw 'BuildDir must name a directory beneath public/out.'
}
$existingBuild = Test-Path -LiteralPath $buildPath
if ($runNative -and $existingBuild -and -not $ReuseBuild) { throw "BuildDir already exists: $buildPath" }

# Check each existing directory before placing build or fixture output in it.
$cursor = $outputRoot
$relativePath = $buildPath.Substring($outputPrefix.Length)
$outputDirs = @($outputRoot)
foreach ($part in $relativePath -split '[\\/]') {
    $cursor = Join-Path $cursor $part
    $outputDirs += $cursor
}
$temporaryPath = Join-Path $buildPath 'tmp'
$fixturePath = Join-Path $buildPath 'fixtures'
$outputDirs += $temporaryPath
if ($runNative) { $outputDirs += $fixturePath }
foreach ($directory in $outputDirs) {
    if (Test-Path -LiteralPath $directory) {
        $item = Get-Item -LiteralPath $directory -Force
        if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Output path contains a non-directory or reparse point: $directory"
        }
    }
}

if ($runNative) {
    $cmakeExe = Find-Application $CMake
    $ctestExe = Find-Application $CTest
}
if ($runPackaging -or $runLint -or $runBinaries -or $runAssets) { $pythonExe = Find-Application $Python }
$luaExe = ''
if ($runMission -and $Lua) {
    $luaExe = Find-Application $Lua
}
elseif ($runMission) {
    $detectedLua = Get-Command -Name 'lua5.1' -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($detectedLua) { $luaExe = $detectedLua.Source }
    elseif ($Area -eq 'Mission' -or $FinalStandMissionHeader) { throw 'Mission checks require Lua 5.1. Supply -Lua or put lua5.1 on PATH.' }
}
$workerJobs = if ($Jobs -gt 0) { $Jobs } else { [Math]::Max(1, [Math]::Min(8, [Environment]::ProcessorCount)) }
$compilerPath = ''
if ($runNative -and $Compiler) {
    if (-not (Test-FullPath $Compiler) -or
        -not (Test-Path -LiteralPath $Compiler -PathType Leaf)) {
        throw 'Compiler must be an absolute path to the i686 MinGW-w64 g++ executable.'
    }
    $compilerPath = (Resolve-Path -LiteralPath $Compiler).Path
}
if ($ReuseBuild -and $existingBuild) { $compilerPath = Get-ReusedCompiler $buildPath $compilerPath }
if ($AllureSingleFile -and -not $AllureReport) { throw 'AllureSingleFile requires -AllureReport.' }
if ($AllureCli -and -not $AllureReport) { throw 'AllureCli requires -AllureReport.' }
if ($OpenAllure -and -not $AllureReport) { throw 'OpenAllure requires -AllureReport.' }
if ($AllureReport -and -not $AllureResultsDir) { $AllureResultsDir = Join-Path $BuildDir 'allure-results' }
$lua51SrcPath = if ($Lua51SourceDir) { Resolve-InputPath $Lua51SourceDir 'Lua 5.1 source directory' $true } else { '' }

$allureResultsPath = ''
if ($AllureResultsDir) {
    $allureResultsPath = if (Test-FullPath $AllureResultsDir) {
        [System.IO.Path]::GetFullPath($AllureResultsDir)
    } else {
        [System.IO.Path]::GetFullPath((Join-Path $sourceRoot $AllureResultsDir))
    }
    if (-not $allureResultsPath.StartsWith($outputPrefix, [System.StringComparison]::OrdinalIgnoreCase)) {
        throw 'AllureResultsDir must name a directory beneath public/out.'
    }
}

$totalTimer = [System.Diagnostics.Stopwatch]::StartNew()
New-Item -ItemType Directory -Path $temporaryPath -Force | Out-Null
if ($runNative) { New-Item -ItemType Directory -Path $fixturePath -Force | Out-Null }
if ($allureResultsPath) {
    if ((Test-Path -LiteralPath $allureResultsPath) -and -not ($ReuseBuild -or $selectedTests.Count)) {
        Remove-Item -Recurse -Force -LiteralPath $allureResultsPath
    }
    New-Item -ItemType Directory -Path $allureResultsPath -Force | Out-Null
}
$previousPath, $previousTemp, $previousTmp, $previousTmpDir = $env:PATH, $env:TEMP, $env:TMP, $env:TMPDIR
$previousAllureDir, $previousSingleFile = $env:LSS_ALLURE_RESULTS_DIR, $env:ALLURE_SINGLE_FILE
$allureReportPath = ''
$resolvedAllureExe = ''
try {
    $env:TEMP = $temporaryPath
    $env:TMP = $temporaryPath
    $env:TMPDIR = $temporaryPath
    if ($allureResultsPath) { $env:LSS_ALLURE_RESULTS_DIR = $allureResultsPath }
    if ($compilerPath) {
        $env:PATH = (Split-Path -Parent $compilerPath) + [System.IO.Path]::PathSeparator + $env:PATH
    }

    if ($runPackaging -or $runLint -or $runBinaries -or $runAssets) {
        Invoke-CheckedNative $pythonExe @('-B', '-c', 'import sys; assert sys.version_info >= (3, 10), "Python 3.10+ required"') 'Python version'
    }
    if ($runNative) { Invoke-NativeChecks }
    if ($runPackaging) {
        Invoke-CheckedNative $pythonExe @('-B', 'tests/packaging/run_all.py') 'Python packaging suites'
        if ($GameExe) {
            $hookArgs = @('-B', 'tests/packaging/test_native_hooks.py', '--game-exe', $gameExePath)
            if ($CapstonePath) { $hookArgs += @('--capstone-path', $capstoneDirPath) }
            Invoke-CheckedNative $pythonExe $hookArgs 'Native hooks (DOW2.exe)'
            Invoke-CheckedNative $pythonExe ($hookArgs + @('--selftest')) 'Native hooks negative controls'
        }
    }
    if ($runBinaries) {
        $binArgs = @('-B', 'tests/packaging/test_native_binaries.py', '--build-root', $builtArtifactsPath)
        if ($AllowMissingBinaries) { $binArgs += '--allow-missing' }
        Invoke-CheckedNative $pythonExe $binArgs 'Release binary PE/imports'
    }
    if ($runMission -and $luaExe) {
        Invoke-CheckedNative $luaExe @(
            'tests/packaging/configured_host_receiver_test.lua',
            'scripts/game_inputs/templates/configured_receiver.scar.in'
        ) 'Configured receiver Lua test'
        Invoke-CheckedNative $luaExe @(
            'tests/lua/test_final_stand_mission_overlay.lua',
            'assets/final_stand/scar/final_stand_companion_loadout.scar'
        ) 'Final Stand mission overlay Lua test'
        if ($FinalStandMissionHeader) {
            Invoke-CheckedNative $luaExe @(
                'tests/lua/test_final_stand_mission_overlay.lua', $FinalStandMissionHeader
            ) 'Generated Final Stand mission Lua test'
        }
        Invoke-CheckedNative $luaExe @(
            'tests/lua/test_final_stand_ork_tank.lua'
        ) 'Final Stand Ork tank Lua test'
        Invoke-CheckedNative $luaExe @(
            'tests/lua/test_ai_companion_tactics.lua'
        ) 'AI companion tactics Lua test'
        Invoke-CheckedNative $luaExe @(
            'tests/lua/test_doppelganger_and_clones.lua'
        ) 'Doppelganger and wave clones Lua test'
        Invoke-CheckedNative $luaExe @(
            'tests/lua/test_ability_mechanics.lua'
        ) 'Ability mechanics and targeting Lua test'
    }
    elseif ($runMission) {
        [Console]::Out.WriteLine('[Mission] Lua 5.1 is unavailable. Supply -Lua to run the mission checks.')
    }
    if ($runAssets) {
        $assetArgs = @(
            '-B', 'tests/assets/run_all.py',
            '--archives-dir', $archivesPath,
            '--inputs-dir', $inputsPath,
            '--roster', $rosterPath,
            '--ffdec-dir', $ffdecPath,
            '--jdk-dir', $jdkPath
        )
        if ($archiverPath) { $assetArgs += @('--archiver', $archiverPath) }
        if ($KeepAssetOutput) { $assetArgs += '--keep-output' }
        Invoke-CheckedNative $pythonExe $assetArgs 'Asset and movie producers'
    }
    if ($runLint) { Invoke-CheckedNative $pythonExe @('-B', 'scripts/lint.py', '--python-only') 'Python source lint' }

    if ($allureResultsPath) {
        $utf8NoBom = [System.Text.UTF8Encoding]::new($false)
        $envProps = @(
            'Project=DoW II: Last Stand (LSS / LSSFS)',
            'OS=Windows',
            'Frameworks=GoogleTest + pytest',
            'Languages=C++17, Lua 5.1, Python',
            'Architecture=x86 (native) / Python'
        ) -join "`n"
        [System.IO.File]::WriteAllText((Join-Path $allureResultsPath 'environment.properties'), "$envProps`n", $utf8NoBom)

        $executorPayload = @{
            name       = 'LSS Offline Checks (GoogleTest + pytest)'
            type       = 'local'
            buildName  = (Get-Date -Format 'yyyy-MM-dd HH:mm:ss')
            buildOrder = 1
        } | ConvertTo-Json -Depth 3
        [System.IO.File]::WriteAllText((Join-Path $allureResultsPath 'executor.json'), "$executorPayload`n", $utf8NoBom)

        if ($AllureReport) {
            $reportOutput = Join-Path (Split-Path -Parent $allureResultsPath) 'allure-report'
            if (Test-Path -LiteralPath $reportOutput) {
                Remove-Item -Recurse -Force -LiteralPath $reportOutput
            }
            $allureExe = if ($AllureCli) {
                Resolve-InputPath $AllureCli 'Allure CLI' $false
            } else {
                $foundAllure = Get-Command -Name 'allure' -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
                if (-not $foundAllure) { throw 'Allure 3 CLI not found on PATH. Supply -AllureCli.' }
                $foundAllure.Source
            }
            $env:ALLURE_SINGLE_FILE = if ($AllureSingleFile) { '1' } else { '0' }
            Invoke-CheckedNative $allureExe @('generate', $allureResultsPath, '--config', (Join-Path $sourceRoot 'allurerc.mjs'), '--output', $reportOutput) 'Generate Allure 3 report'
            $allureReportPath = $reportOutput
            $resolvedAllureExe = $allureExe
        }
    }

    $totalTimer.Stop()
    $summary = if ($runMission -and -not $luaExe) { 'Other selected checks passed. Mission checks were skipped' } else { 'Offline checks passed' }
    [Console]::Out.WriteLine("$summary in $([math]::Round($totalTimer.Elapsed.TotalSeconds, 2))s (area=$Area, jobs=$workerJobs).")
    if ($allureReportPath) {
        if ($AllureSingleFile) {
            [Console]::Out.WriteLine("Allure single-file report: $(Join-Path $allureReportPath 'index.html')")
        }
        else {
            [Console]::Out.WriteLine("Allure multi-file report: $allureReportPath")
            [Console]::Out.WriteLine('Note: browsers block file:// CORS for multi-file reports; view over local HTTP:')
            [Console]::Out.WriteLine("  & `"$resolvedAllureExe`" open --host 127.0.0.1 `"$allureReportPath`"")
            [Console]::Out.WriteLine("  python -m http.server 8765 --bind 127.0.0.1 --directory `"$allureReportPath`"")
        }
        if ($OpenAllure) {
            [Console]::Out.WriteLine('Opening Allure report over local HTTP (press Ctrl+C to stop)...')
            Invoke-CheckedNative $resolvedAllureExe @('open', '--host', '127.0.0.1', $allureReportPath) 'Open Allure 3 report'
        }
    }
}
finally {
    $env:PATH, $env:TEMP, $env:TMP, $env:TMPDIR = $previousPath, $previousTemp, $previousTmp, $previousTmpDir
    $env:LSS_ALLURE_RESULTS_DIR, $env:ALLURE_SINGLE_FILE = $previousAllureDir, $previousSingleFile
}
