# Retire nier_fsr.dll et son journal des plugins de NAMS.
param(
    [string]$Launcher = 'D:\Download\YoRHa Protocol Launcher (Windows) 772 4.0.1 2026-11-23T12-07Z uhO0pkPVW\YoRHa Protocol Launcher'
)
$ErrorActionPreference = 'Stop'

if (Get-Process NAMS -ErrorAction SilentlyContinue) { throw 'Ferme le jeu avant de désinstaller.' }
$plugins = Join-Path $Launcher 'assets\bins\plugins'
foreach ($name in 'nier_fsr.dll', 'nier_fsr.config.json', 'nier_fsr.log', 'nier_fsr.settings.json', 'nier_fsr_jitter.on') {
    $file = Join-Path $plugins $name
    if (Test-Path -LiteralPath $file) {
        Remove-Item -LiteralPath $file
        Write-Output "Retiré : $file"
    }
}
$ffxFolder = Join-Path $plugins 'nier_fsr_ffx'
if (Test-Path -LiteralPath $ffxFolder) {
    Remove-Item -LiteralPath $ffxFolder -Recurse
    Write-Output "Retiré : $ffxFolder"
}
# Relevés d'image produits par le plugin.
Get-ChildItem -LiteralPath $plugins -Filter 'nier_fsr_frame_*.txt' | ForEach-Object { Remove-Item -LiteralPath $_.FullName }
Get-ChildItem -LiteralPath $plugins -Filter 'nier_fsr_dump_*.raw' | ForEach-Object { Remove-Item -LiteralPath $_.FullName }
Get-ChildItem -LiteralPath $plugins -Filter 'nier_fsr_shader_*.cso' | ForEach-Object { Remove-Item -LiteralPath $_.FullName }
Get-ChildItem -LiteralPath $plugins -Filter 'nier_fsr_cb_*.bin' | ForEach-Object { Remove-Item -LiteralPath $_.FullName }
