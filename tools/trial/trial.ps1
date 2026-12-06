param([string]$Name, [string]$Scale = '0.6667', [string]$Fsr4 = 'true', [switch]$Dump, [int]$Sharp = 2, [string]$Fg = 'false', [switch]$AltTab, [switch]$Move)
# Lance le jeu, charge la sauvegarde dans la grotte, capture (et relève des images), puis ferme et restaure.
if (Get-Process NAMS -ErrorAction SilentlyContinue) { "JEU OUVERT : arrêt"; exit 1 }
$S = Join-Path $PSScriptRoot "out"; New-Item -ItemType Directory -Force $S | Out-Null
$bins = 'D:\Download\YoRHa Protocol Launcher (Windows) 772 4.0.1 2026-11-23T12-07Z uhO0pkPVW\YoRHa Protocol Launcher\assets\bins'
$plug = "$bins\plugins"
$toml = 'C:\Program Files (x86)\Steam\steamapps\common\NieRAutomata\nams\lodmod.toml'
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$bak = "D:\Projet\nier-fsr-yp\backup\lodmod-$stamp.toml"
Copy-Item -LiteralPath $toml -Destination $bak
# Réglages du plugin, partagés avec le launcher YP (absent tant que rien n'a été réglé).
$set = 'C:\Program Files (x86)\Steam\steamapps\common\NieRAutomata\nams\_internal\nier_fsr.json'
$setExisted = Test-Path -LiteralPath $set
$setBefore = if ($setExisted) { [IO.File]::ReadAllText($set) } else { $null }
$utf8 = New-Object Text.UTF8Encoding($false)
$py = 'C:\Users\malek\AppData\Local\Programs\Python\Python312\python.exe'
$g = 'D:\Projet\nier-fsr-yp\tools\gamectl.py'
try {
    $text = [IO.File]::ReadAllText($toml)
    [IO.File]::WriteAllText($toml, ($text -replace '(?m)^render_scale = [0-9.]+(\r?)$', "render_scale = $Scale`$1"), $utf8)
    $up = if ($Fsr4 -eq 'true') { '4' } else { '3.1' }
    [IO.File]::WriteAllText($set, "{`n  `"fsr`": true,`n  `"upscaler`": `"$up`",`n  `"sharpness`": `"$($Sharp * 25)`",`n  `"frame_generation`": $Fg`n}`n", $utf8)
    Start-Process (Join-Path ([Environment]::GetFolderPath('Desktop')) 'NieR Automata (YoRHa Protocol).lnk')
    Start-Sleep 65
    & $py $g "focus; sleep 3000; tap enter; sleep 6000; tap enter; sleep 4000; tap enter; sleep 4000; tap enter; sleep 2000; tap a; sleep 600; shot $S/$($Name)_confirm.png"
    if ($LASTEXITCODE) { "navigation interrompue"; return }
    # La boîte de confirmation se reconnaît à son bandeau sombre au centre : sinon on n'appuie sur rien.
    Add-Type -AssemblyName System.Drawing
    $img = New-Object Drawing.Bitmap "$S\$($Name)_confirm.png"
    $bar = $img.GetPixel(800, 256); $box = $img.GetPixel(600, 350); $img.Dispose()
    if (-not ($bar.R -lt 110 -and $box.R -gt 170)) {
        # Un appui perdu : on est encore sur la liste des sauvegardes.
        & $py $g "focus; tap enter; sleep 2500; tap a; sleep 600; shot $S/$($Name)_confirm.png"
        $img = New-Object Drawing.Bitmap "$S\$($Name)_confirm.png"
        $bar = $img.GetPixel(800, 256); $box = $img.GetPixel(600, 350); $img.Dispose()
    }
    if (-not ($bar.R -lt 110 -and $box.R -gt 170)) { "écran inattendu (bandeau $($bar.R), boîte $($box.R)) : arrêt"; return }
    & $py $g "focus; tap enter; sleep 45000; tap enter; sleep 60000; shot $S/$($Name).png full"
    if ($LASTEXITCODE) { "chargement interrompu"; return }
    if ($AltTab) { $env:PYTHONIOENCODING='utf-8'; & $py "$PSScriptRoot\alttab.py" }
    if ($Move) { & $py "$PSScriptRoot\move.py" "$S\$Name" }
    if ($Dump) {
        New-Item -ItemType File "$plug\nier_fsr_dump.flag" -Force | Out-Null
        Start-Sleep 25
        $d = "$S\$Name"; New-Item -ItemType Directory -Force $d | Out-Null
        Move-Item -Path "$plug\nier_fsr_dump_*.bmp" -Destination $d -Force
        "images relevées : $((Get-ChildItem $d -Filter *.bmp).Count)"
    }
    & $py $g "focus; mouse 500 0 600; shot $S/$($Name)_rotation.png full"
}
finally {
    $p = Get-Process NAMS -ErrorAction SilentlyContinue
    if ($p) { $p.CloseMainWindow() | Out-Null; $p.WaitForExit(30000) | Out-Null }
    $log = Get-Content -LiteralPath "$plug\nier_fsr.log" -Encoding UTF8
    $log | Where-Object { $_ -match 'saccades|masquée' } | Select-Object -Last 6
    $log | Where-Object { $_ -match 'coût|Present :' } | Select-Object -Last 3
    if (-not (Get-Process NAMS -ErrorAction SilentlyContinue)) {
        Copy-Item -LiteralPath $bak -Destination $toml -Force
        if ($setExisted) { [IO.File]::WriteAllText($set, $setBefore, $utf8) } else { Remove-Item -LiteralPath $set -Force }
        "réglages restaurés"
    } else { "JEU ENCORE OUVERT : réglages non restaurés ($bak)" }
}
