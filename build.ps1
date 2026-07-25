param(
    [ValidateSet('Debug', 'Release', 'MinSizeRel')]
    [string]$Config = 'MinSizeRel',
    [switch]$Test
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$RepoRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$BuildDir = Join-Path $RepoRoot ("build/" + $Config.ToLowerInvariant())

$GccExe = $env:CC
if (-not $GccExe) {
    $GccCmd = Get-Command gcc -ErrorAction SilentlyContinue
    if ($GccCmd) {
        $GccExe = $GccCmd.Source
    } else {
        $GccExe = Join-Path $env:LOCALAPPDATA 'Programs\CLion\bin\mingw\bin\gcc.exe'
        if (-not (Test-Path $GccExe)) {
            throw 'GCC not found. Put gcc in PATH or set CC.'
        }
    }
}

$GccDir = Split-Path -Parent $GccExe
if (($env:PATH -split [IO.Path]::PathSeparator) -notcontains $GccDir) {
    $env:PATH = "$GccDir$([IO.Path]::PathSeparator)$env:PATH"
}

$NinjaCmd = Get-Command ninja -ErrorAction SilentlyContinue
$NinjaExe = if ($NinjaCmd) { $NinjaCmd.Source } else {
    Join-Path $env:LOCALAPPDATA 'Programs\CLion\bin\ninja\win\x64\ninja.exe'
}
if (-not (Test-Path $NinjaExe)) {
    throw 'Ninja not found. Put ninja in PATH.'
}

$ConfigureArgs = @(
    '-S', $RepoRoot,
    '-B', $BuildDir,
    '-G', 'Ninja',
    "-DCMAKE_C_COMPILER=$GccExe",
    "-DCMAKE_MAKE_PROGRAM=$NinjaExe",
    "-DCMAKE_BUILD_TYPE=$Config",
    '-DBUILD_TESTING=ON'
)

& cmake @ConfigureArgs
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& cmake --build $BuildDir
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($Test) {
    & ctest --test-dir $BuildDir --output-on-failure
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

Write-Host "Built $Config in $BuildDir"
