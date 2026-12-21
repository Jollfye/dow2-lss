[CmdletBinding()]
param(
    [string]$Compiler = '',
    [string]$GameProfileDir = '',
    [string]$LoadoutHeaderDir = '',
    [string]$CompanionArtTable = '',
    [string]$CompanionCellTable = '',
    [string]$OutputDir = ''
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$out = if ($OutputDir) {
    if ([IO.Path]::IsPathRooted($OutputDir)) { [IO.Path]::GetFullPath($OutputDir) }
    else { [IO.Path]::GetFullPath((Join-Path $root $OutputDir)) }
} else { Join-Path $root 'out/build/powershell' }

# Build the same product graph as the normal CMake preset.
if (-not $GameProfileDir) { throw 'LSS_INPUT_MISSING: GameProfileDir (generated game and hero editor headers)' }
if (-not $LoadoutHeaderDir) { throw 'LSS_INPUT_MISSING: LoadoutHeaderDir (configured_loadout_scar.h)' }
if (-not $CompanionArtTable) { throw 'LSS_RESOURCE_INPUT_MISSING: art; pass -CompanionArtTable' }
if (-not $CompanionCellTable) { throw 'LSS_RESOURCE_INPUT_MISSING: cell; pass -CompanionCellTable' }
$cmake = Get-Command cmake.exe -CommandType Application -TotalCount 1 -ErrorAction SilentlyContinue
if (-not $cmake) { throw 'CMake 3.21 or later is required to build Last Stand Solo.' }
function Resolve-InputPath([string]$path) {
    if ([IO.Path]::IsPathRooted($path)) { return [IO.Path]::GetFullPath($path) }
    return [IO.Path]::GetFullPath((Join-Path (Get-Location).Path $path))
}
function ConvertTo-NativeArgument([string]$value) {
    # Windows command-line quoting: double backslashes before quotes and at
    # the end of a quoted argument, retaining literal spaces and quotes.
    $escaped = [regex]::Replace($value, '(\\*)"', '$1$1\"')
    $escaped = [regex]::Replace($escaped, '(\\+)$', '$1$1')
    return '"' + $escaped + '"'
}
function Invoke-HiddenCMake([string[]]$commandArguments) {
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = $cmake.Source
    $info.Arguments = (($commandArguments | ForEach-Object { ConvertTo-NativeArgument $_ }) -join ' ')
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.WindowStyle = [System.Diagnostics.ProcessWindowStyle]::Hidden
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $process = New-Object System.Diagnostics.Process
    $process.StartInfo = $info
    try {
        if (-not $process.Start()) { throw 'Could not start CMake.' }
        # Drain both pipes concurrently so a verbose build cannot deadlock.
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        $process.WaitForExit()
        [Console]::Out.Write($stdout.GetAwaiter().GetResult())
        [Console]::Error.Write($stderr.GetAwaiter().GetResult())
        return $process.ExitCode
    } finally {
        $process.Dispose()
    }
}
$configure = @('-S', $root, '-B', $out, '-G', 'Ninja',
    "-DCMAKE_TOOLCHAIN_FILE=$(Join-Path $root 'cmake/mingw-x86.cmake')",
    '-DLSS_TESTS_ONLY=OFF',
    "-DLSS_GAME_PROFILE_DIR=$(Resolve-InputPath $GameProfileDir)",
    "-DLSS_LOADOUT_HEADER_DIR=$(Resolve-InputPath $LoadoutHeaderDir)",
    "-DLSS_COMPANION_ART_TABLE=$(Resolve-InputPath $CompanionArtTable)",
    "-DLSS_COMPANION_CELL_TABLE=$(Resolve-InputPath $CompanionCellTable)")
if ($Compiler) { $configure += "-DLSS_CXX_COMPILER=$(Resolve-InputPath $Compiler)" }
$buildTemp = Join-Path $out 'tmp'
New-Item -ItemType Directory -Path $buildTemp -Force | Out-Null
$oldTemp = $env:TEMP
$oldTmp = $env:TMP
try {
    $env:TEMP = $buildTemp
    $env:TMP = $buildTemp
    $configureExit = Invoke-HiddenCMake $configure
    if ($configureExit -ne 0) {
        [Console]::Error.WriteLine("Configure failed (exit $configureExit).")
        exit $configureExit
    }
    $buildExit = Invoke-HiddenCMake @('--build', $out)
    if ($buildExit -ne 0) {
        [Console]::Error.WriteLine("Build failed (exit $buildExit).")
        exit $buildExit
    }
} finally {
    $env:TEMP = $oldTemp
    $env:TMP = $oldTmp
}
