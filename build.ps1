param(
    [ValidateSet('Debug', 'Release', 'MinSizeRel')]
    [string]$Config = 'MinSizeRel',
    [ValidateSet('Windows', 'Linux')]
    [string]$Target = 'Windows'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$RepoRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$Triple = @{
    Windows = 'x86_64-windows-gnu'
    Linux   = 'x86_64-linux-gnu'
}[$Target]
$BuildDir = Join-Path $RepoRoot ("build/$Triple-" + $Config.ToLowerInvariant())

if (-not (Get-Command zig -ErrorAction SilentlyContinue)) {
    throw 'Zig not found on PATH (https://ziglang.org/).'
}

$NinjaCmd = Get-Command ninja -ErrorAction SilentlyContinue
$NinjaExe = if ($NinjaCmd) { $NinjaCmd.Source } else {
    Join-Path $env:LOCALAPPDATA 'Programs\CLion\bin\ninja\win\x64\ninja.exe'
}
if (-not (Test-Path $NinjaExe)) {
    throw 'Ninja not found on PATH.'
}

$ConfigureArgs = @(
    '-S', $RepoRoot,
    '-B', $BuildDir,
    '-G', 'Ninja',
    '--toolchain', (Join-Path $RepoRoot 'cmake\zig.cmake'),
    "-DTINYFM_ZIG_TARGET=$Triple",
    "-DCMAKE_MAKE_PROGRAM=$NinjaExe",
    "-DCMAKE_BUILD_TYPE=$Config"
)
& cmake @ConfigureArgs
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& cmake --build $BuildDir
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$Binary = Join-Path $BuildDir $(if ($Target -eq 'Linux') { 'tinyfm' } else { 'tinyfm.exe' })
Write-Host "Built $Binary"
