# Compile nier_fsr.dll (x64, MSVC) et lance le test hors jeu.
param([string]$Config = 'Release')
$ErrorActionPreference = 'Stop'
$cmake = 'C:\Program Files\CMake\bin'
$build = Join-Path $PSScriptRoot 'build'

& "$cmake\cmake.exe" -S $PSScriptRoot -B $build -G 'Visual Studio 18 2026' -A x64
if ($LASTEXITCODE) { throw 'Configuration CMake en échec' }
& "$cmake\cmake.exe" --build $build --config $Config
if ($LASTEXITCODE) { throw 'Compilation en échec' }
& "$cmake\ctest.exe" --test-dir $build -C $Config --output-on-failure
if ($LASTEXITCODE) { throw 'Test en échec' }
