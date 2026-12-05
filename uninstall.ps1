# Retire nier_fsr.dll et son journal des plugins de NAMS.
param(
    [string]$Launcher = 'D:\Download\YoRHa Protocol Launcher (Windows) 772 4.0.1 2026-11-23T12-07Z uhO0pkPVW\YoRHa Protocol Launcher'
)
$ErrorActionPreference = 'Stop'

if (Get-Process NAMS -ErrorAction SilentlyContinue) { throw 'Ferme le jeu avant de désinstaller.' }
$plugins = Join-Path $Launcher 'assets\bins\plugins'
foreach ($name in 'nier_fsr.dll', 'nier_fsr.log') {
    $file = Join-Path $plugins $name
    if (Test-Path -LiteralPath $file) {
        Remove-Item -LiteralPath $file
        Write-Output "Retiré : $file"
    }
}
