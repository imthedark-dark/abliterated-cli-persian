param(
    [ValidateSet('Debug','Release')][string]$Configuration = 'Release',
    [switch]$CleanOnly,
    [switch]$Rebuild
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$msys = if ($env:MSYS2_ROOT) { $env:MSYS2_ROOT } else { 'C:\msys64' }
$prefix = Join-Path $msys 'ucrt64'
$cmake = Join-Path $prefix 'bin\cmake.exe'
if (!(Test-Path $cmake)) { throw 'Install MSYS2 UCRT64 binary packages listed in WINDOWS.md first.' }
$env:PATH = "$prefix\bin;$msys\usr\bin;$env:PATH"
$build = Join-Path $root "build-windows-$($Configuration.ToLowerInvariant())"
if (($CleanOnly -or $Rebuild) -and (Test-Path (Join-Path $build 'CMakeCache.txt'))) {
    & $cmake --build $build --target clean
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
if ($CleanOnly) { exit 0 }
& $cmake -S $root -B $build -G Ninja "-DCMAKE_BUILD_TYPE=$Configuration" "-DCMAKE_CXX_COMPILER=$prefix/bin/g++.exe"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $cmake --build $build --parallel 1
exit $LASTEXITCODE
