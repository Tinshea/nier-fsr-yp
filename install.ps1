# Copie nier_fsr.dll dans les plugins de NAMS (à relancer après une mise à jour du launcher).
param(
    [string]$Launcher = 'D:\Download\YoRHa Protocol Launcher (Windows) 772 4.0.1 2026-11-23T12-07Z uhO0pkPVW\YoRHa Protocol Launcher',
    [string]$Dll = (Join-Path $PSScriptRoot 'build\Release\nier_fsr.dll')
)
$ErrorActionPreference = 'Stop'

if (Get-Process NAMS -ErrorAction SilentlyContinue) { throw 'Ferme le jeu avant d''installer.' }
if (-not (Test-Path -LiteralPath $Dll)) { throw "DLL introuvable : $Dll (lance d'abord build.ps1)" }
$plugins = Join-Path $Launcher 'assets\bins\plugins'
if (-not (Test-Path -LiteralPath $plugins)) { throw "Dossier des plugins introuvable : $plugins" }

$target = Join-Path $plugins 'nier_fsr.dll'
if (Test-Path -LiteralPath $target) {
    # Sauvegarde hors du dossier des plugins, pour que NAMS ne la charge jamais.
    $backup = Join-Path $PSScriptRoot 'backup'
    New-Item -ItemType Directory -Force $backup | Out-Null
    $stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
    Copy-Item -LiteralPath $target -Destination (Join-Path $backup "nier_fsr-$stamp.dll.bak")
}
Copy-Item -LiteralPath $Dll -Destination $target -Force
Write-Output "Installé : $target"
# Descripteur des réglages, lu par NAMS à côté de la DLL.
$descriptor = Join-Path $PSScriptRoot 'settings\nier_fsr.config.json'
Copy-Item -LiteralPath $descriptor -Destination $plugins -Force
Write-Output "Installé : $(Join-Path $plugins 'nier_fsr.config.json')"
# FidelityFX : dans un sous-dossier, pour que NAMS ne le prenne pas pour un plugin.
$ffx = Join-Path $PSScriptRoot 'third_party\ffx-1.1.4\PrebuiltSignedDLL\amd_fidelityfx_dx12.dll'
if (-not (Test-Path -LiteralPath $ffx)) { throw "FidelityFX absent : python -I tools/fetch_ffx.py" }
$signature = Get-AuthenticodeSignature -LiteralPath $ffx
if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch 'CN=Advanced Micro Devices') {
    throw "Signature AMD non valide : $ffx ($($signature.Status))"
}
$ffxFolder = Join-Path $plugins 'nier_fsr_ffx'
New-Item -ItemType Directory -Force $ffxFolder | Out-Null
Copy-Item -LiteralPath $ffx -Destination $ffxFolder -Force
Write-Output "Installé : $(Join-Path $ffxFolder 'amd_fidelityfx_dx12.dll') (signature AMD vérifiée)"
# Benchmark : fichiers des scènes et des presets (les sauvegardes des scènes restent celles du joueur, jamais ici).
foreach ($kind in 'scenes', 'presets', 'paths', 'choreographies', 'fights', 'recordings') {
    $folder = Join-Path $plugins "nier_fsr_bench\$kind"
    New-Item -ItemType Directory -Force $folder | Out-Null
    Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot "bench\$kind") -Filter $(if ($kind -eq 'recordings') { '*.tape' } else { '*.toml' }) |
        ForEach-Object { Copy-Item -LiteralPath $_.FullName -Destination $folder -Force }
    Write-Output "Installé : $folder"
}
# Licence de la police de l'interface du benchmark (intégrée à la DLL).
$licence = Join-Path $PSScriptRoot 'third_party\noto-sans\OFL.txt'
if (Test-Path -LiteralPath $licence) {
    Copy-Item -LiteralPath $licence -Destination (Join-Path $plugins 'nier_fsr_bench\NotoSans-OFL.txt') -Force
}
