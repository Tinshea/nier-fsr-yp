param([string]$Name, [string]$SwitchTo = '', [string]$Scale = '0.6667', [string]$Fsr4 = 'true', [int]$Sharp = 2, [string]$Fg = 'false', [switch]$AltTab, [switch]$Move, [switch]$Views, [switch]$Inventory, [switch]$Menu, [switch]$P5, [switch]$P5Async, [string]$P5Format = '', [switch]$P4, [switch]$Run, [switch]$Bench, [string]$Region = '', [string]$Skip = '', [string]$Mode = '', [switch]$Check, [switch]$Passtime, [switch]$P3, [int]$Slot = 0, [string]$Script = '', [switch]$Park, [switch]$Toggle, [switch]$Strafe, [switch]$BlurOff, [int]$Segment = 0, [switch]$Cost)
# Lance le jeu, charge la partie (camp de la Résistance), capture (et relève des images), puis ferme et restaure.
# Les sauvegardes sont copiées avant et comparées après. Mesures et journal : out\<Name>.txt et .log.
# -SwitchTo 3.1|4 : version de FSR changée en cours de partie.
# -Views : captures des vues de débogage d'AMD (fichiers drapeaux), une par une.
# -Bench : benchmark en trois segments (arrêt 20 s, rotation, course) ; résumé comparé aux passages précédents.
# -Region : retiré (la zone de rendu suit -Mode).
# -Mode off|native|quality|balanced|performance|ultra : mode FSR écrit dans nier_fsr.json (sans -Region).
# -Skip "a;b c;d" : recherche de cause P2 (avec -Region) : ignore tour à tour des groupes de shaders (débuts d'empreinte) et mesure la luminance des quatre quarts d'écran.
# -Passtime : comme -Inventory, avec le temps GPU par passe (nier_fsr_passtime_N.txt, dans out\<Name>\).
# -Inventory : inventaire des passes à l'arrêt, après rotation et en courant ; fichiers dans out\<Name>\.
# -Segment n : benchmark B1 : un segment de n s (plus 10 s de mise en route) lancé par nier_fsr_bench\command.json, après la
#   fin du plafond à 60 FPS détectée par le plugin ; résultat dans out\<Name>.results.json (DLL avec le module de benchmark).
# -Cost : coût du module de benchmark au repos : 30 s à l'arrêt mesurées par diag/bench (présent dans toutes les DLL), après
#   la fin du plafond à 60 FPS lue dans le journal ; out\<Name>.bench.csv, à comparer entre la DLL avec et sans le module.
# -Menu : inventaire des passes en jeu, puis avec le menu pause ouvert (touche Échap, refermé ensuite), pour repérer l'interface (P5).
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
# Dossier des sauvegardes : le dossier Documents connu de Windows (il suit OneDrive), comme tools/bench/paths.py.
$saves = Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'My Games\NieR_Automata'
$savesBak = "D:\Projet\nier-fsr-yp\backup\saves-$stamp"
Copy-Item -LiteralPath $saves -Destination $savesBak -Recurse
if ($setExisted) { Copy-Item -LiteralPath $set -Destination "D:\Projet\nier-fsr-yp\backup\settings-$stamp.json" }
$still = $null  # fin de la période à l'arrêt, d'où viennent les mesures
$py = (Get-Command python -ErrorAction Stop).Source
$g = 'D:\Projet\nier-fsr-yp\tools\gamectl.py'
try {
    $text = [IO.File]::ReadAllText($toml)
    [IO.File]::WriteAllText($toml, ($text -replace '(?m)^render_scale = [0-9.]+(\r?)$', "render_scale = $Scale`$1"), $utf8)
    $up = if ($Fsr4 -eq 'true') { '4' } else { '3.1' }
    $maskValue = if ($P3) { 'on' } else { 'off' }  # sans -P3, le masque reste coupé comme avant le menu
    $modeLine = if ($Mode) { ",`n  `"mode`": `"$Mode`"" } else { '' }
    if ($P4) { $modeLine += ",`n  `"object_velocity`": true" }
    [IO.File]::WriteAllText($set, "{`n  `"fsr`": true,`n  `"upscaler`": `"$up`",`n  `"sharpness`": `"$($Sharp * 25)`",`n  `"frame_generation`": $Fg$modeLine,`n  `"reactive_mask`": `"$maskValue`"`n}`n", $utf8)
    # Doit exister avant que le jeu crée son device.
    if ($Check) { [IO.File]::WriteAllText((Join-Path $plug 'nier_fsr_debugcheck.flag'), '') }
    # -BlurOff : option Blur du jeu coupée le temps de l'essai (octet 40 de SystemData.dat), fichier d'origine remis à la fin.
    if ($BlurOff) { $sys = Join-Path $saves 'SystemData.dat'; $bytes = [IO.File]::ReadAllBytes($sys); if ($bytes.Length -eq 72) { $bytes[40] = 0; [IO.File]::WriteAllBytes($sys, $bytes); "Blur coupé pour l'essai" } }
    if ($P5Async) { $P5 = [switch]$true; New-Item -ItemType File "$plug\nier_fsr_p5_async.flag" -Force | Out-Null }
    if ($P5) { [IO.File]::WriteAllText((Join-Path $plug 'nier_fsr_p5.flag'), $P5Format) }
    if ($Passtime) { $Inventory = [switch]$true; New-Item -ItemType File "$plug\nier_fsr_passtime.flag" -Force | Out-Null }
    if ($Menu) { $Inventory = [switch]$true }
    if ($Inventory -or $Skip) { New-Item -ItemType File "$plug\nier_fsr_inventory.flag" -Force | Out-Null }
    Start-Process (Join-Path ([Environment]::GetFolderPath('Desktop')) 'NieR Automata (YoRHa Protocol).lnk')
    Start-Sleep 65
    # Emplacement de sauvegarde : -Slot n appuie n fois sur « bas » dans la liste avant de valider.
    $down = ("tap s; sleep 700; " * $Slot)
    & $py $g "focus; sleep 3000; tap enter; sleep 6000; tap enter; sleep 4000; tap enter; sleep 4000; $down tap enter; sleep 2000; tap a; sleep 600; shot $S/$($Name)_confirm.png"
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
    $still = Get-Date
    # Actions libres de gamectl (touches, attentes, captures) après le chargement : $S est le dossier des sorties.
    # -Park : marche du point d'accès jusqu'au point de vue des feux d'artifice (boucle fermée sur le journal).
    if ($Park) { & $py -I "$PSScriptRoot\goto_spot.py" $plug "$S/$($Name)_spot.png"; if ($LASTEXITCODE) { "marche interrompue"; return } }
    if ($Segment) {
        $bdir = "$plug\nier_fsr_bench"; New-Item -ItemType Directory -Force $bdir | Out-Null
        Remove-Item -LiteralPath "$bdir\status.json" -ErrorAction SilentlyContinue
        $cmd = "{`"command`": `"segment`", `"run_id`": `"$Name`", `"scene`": `"park_fireworks`", `"name`": `"fireworks_static`", `"duration_s`": $Segment, `"warmup_s`": 10, `"wait_uncapped`": true, `"uncap_timeout_s`": 240}"
        [IO.File]::WriteAllText("$bdir\command.json", $cmd, $utf8)
        $deadline = (Get-Date).AddSeconds($Segment + 10 + 300); $state = ''; $st = $null
        while ((Get-Date) -lt $deadline) {
            Start-Sleep 2
            if (-not (Get-Process NAMS -ErrorAction SilentlyContinue)) { "JEU FERMÉ pendant le segment"; break }
            try { $st = Get-Content -LiteralPath "$bdir\status.json" -Raw -Encoding UTF8 | ConvertFrom-Json } catch { continue }
            if ($st.state -eq 'error' -or ($st.run_id -eq $Name -and $st.state -in 'done', 'aborted')) { $state = $st.state; break }
        }
        "segment : état '$state' $($st.code) $($st.message)"
        if ($state -eq 'done') { Copy-Item -LiteralPath "$bdir\$($st.result)" -Destination "$S\$Name.results.json" -Force }
    }
    if ($Cost) {
        # Fin du plafond : la dernière ligne « Present : » du journal dépasse 62 FPS (au plus 4 minutes d'attente).
        $deadline = (Get-Date).AddSeconds(240)
        do {
            Start-Sleep 5
            $fpsLine = Get-Content -LiteralPath "$plug\nier_fsr.log" -Encoding UTF8 -Tail 40 | Where-Object { $_ -match 'Present :' } | Select-Object -Last 1
            $fps = if ($fpsLine -match '([\d.]+) FPS sur') { [double]$Matches[1] } else { 0 }
        } while ($fps -le 62 -and (Get-Date) -lt $deadline)
        "plafond levé : $fps FPS"
        & $py $g "focus; sleep 3000; bench cout $plug; sleep 30000; benchend $plug"
    }
    # -Toggle : en un seul lancement, deux fois (masque coupé puis actif), une rafale de 30 captures à la même place.
    if ($Toggle) {
        $pause = "$plug\nier_fsr_p3_pause.flag"
        foreach ($round in 1..2) {
            foreach ($state in 'off', 'on') {
                if ($state -eq 'off') { New-Item -ItemType File $pause -Force | Out-Null } else { Remove-Item -LiteralPath $pause -ErrorAction SilentlyContinue }
                $burst = 'sleep 2500; ' + ((1..30 | ForEach-Object { 'shot ' + $S + '/' + $Name + '_' + $state + $round + '_' + $_.ToString('00') + '.png; sleep 400' }) -join '; ')
                & $py $g ("focus; " + $burst)
                if ($LASTEXITCODE) { "rafale interrompue"; return }
            }
        }
    }
    # -Run : en un seul lancement, quatre fois (vitesse des objets coupée, active, coupée, active), 2B court en tournant
    # pendant une rafale de captures.
    if ($Run) {
        $pause = "$plug\nier_fsr_p4_pause.flag"
        foreach ($round in 1..2) {
            foreach ($state in 'off', 'on') {
                if ($state -eq 'off') { New-Item -ItemType File $pause -Force | Out-Null } else { Remove-Item -LiteralPath $pause -ErrorAction SilentlyContinue }
                $burst = 'sleep 2500; hold w; mouse 1800 0 2600; ' + ((1..10 | ForEach-Object { 'shot ' + $S + '/' + $Name + '_' + $state + $round + '_' + $_.ToString('00') + '.png full; sleep 120' }) -join '; ') + '; release w; sleep 800'
                & $py $g ("focus; " + $burst)
                if ($LASTEXITCODE) { "rafale interrompue"; return }
            }
        }
    }
    # -Strafe : 2B court de côté, caméra fixe (D puis A en alternance pour rester sur place), quatre fois :
    # vitesse des objets coupée, active, coupée, active ; une rafale de 10 captures pendant chaque course.
    if ($Strafe) {
        $pause = "$plug\nier_fsr_p4_pause.flag"
        $side = 'd'
        foreach ($round in 1..2) {
            foreach ($state in 'off', 'on') {
                if ($state -eq 'off') { New-Item -ItemType File $pause -Force | Out-Null } else { Remove-Item -LiteralPath $pause -ErrorAction SilentlyContinue }
                $burst = "sleep 2500; hold $side; sleep 900; " + ((1..10 | ForEach-Object { 'shot ' + $S + '/' + $Name + '_' + $state + $round + '_' + $_.ToString('00') + '.png full; sleep 120' }) -join '; ') + "; release $side; sleep 800"
                & $py $g ("focus; " + $burst)
                if ($LASTEXITCODE) { "rafale interrompue"; return }
                $side = if ($side -eq 'd') { 'a' } else { 'd' }
            }
        }
        Remove-Item -LiteralPath $pause -ErrorAction SilentlyContinue
    }
    # -SwitchTo 3.1|4 : version de FSR changée en cours de partie dans nier_fsr.json (effet immédiat attendu).
    if ($SwitchTo) {
        & $py $g "focus; sleep 2000; shot $S/$($Name)_avant_bascule.png full"
        $now = [IO.File]::ReadAllText($set)
        [IO.File]::WriteAllText($set, ($now -replace '"upscaler": "[^"]*"', "`"upscaler`": `"$SwitchTo`""), $utf8)
        "version de FSR passée à $SwitchTo en cours de partie"
        Start-Sleep 15
        & $py $g "focus; shot $S/$($Name)_apres_bascule.png full"
    }
    if ($Script) { & $py $g ("focus; " + $Script.Replace('{S}', $S).Replace('{N}', $Name)) }
    if ($Views) {
        $flags = @('upscale_debug')
        if ($Fg -eq 'true') { $flags += 'fg_debug', 'fg_tearlines', 'fg_resets', 'fgonly' }
        foreach ($f in $flags) {
            New-Item -ItemType File "$plug\nier_fsr_$f.flag" -Force | Out-Null
            & $py $g "focus; sleep 3000; shot $S/$($Name)_$f.png full"
            Remove-Item -LiteralPath "$plug\nier_fsr_$f.flag"
            Start-Sleep 2
        }
        # Vue de débogage d'AMD pendant un déplacement (mouvements, zones découvertes).
        New-Item -ItemType File "$plug\nier_fsr_upscale_debug.flag" -Force | Out-Null
        & $py $g "focus; hold w; sleep 900; shot $S/$($Name)_upscale_debug_marche.png full; sleep 400; release w; mouse 1500 0 1500; shot $S/$($Name)_upscale_debug_rotation.png full"
        Remove-Item -LiteralPath "$plug\nier_fsr_upscale_debug.flag"
    }
    if ($Skip) {
        Add-Type -AssemblyName System.Drawing
        $n = 0
        foreach ($skipSet in @('') + ($Skip -split ';')) {
            [IO.File]::WriteAllText((Join-Path $plug 'nier_fsr_p2skip.txt'), $skipSet, $utf8)
            & $py $g "focus; sleep 22000; shot $S/$($Name)_skip$n.png full"
            # Une fenêtre de 10 s entièrement postérieure au changement d'ensemble (22 s d'attente).
            $fpsLine = Get-Content -LiteralPath "$plug\nier_fsr.log" -Encoding UTF8 -Tail 40 | Where-Object { $_ -match 'Present :' } | Select-Object -Last 1
            $fps = if ($fpsLine -match '([\d.]+) FPS sur') { $Matches[1] } else { '?' }
            $img = New-Object Drawing.Bitmap "$S\$($Name)_skip$n.png"
            $q = @()
            foreach ($box in @(@(0, 0), @(1280, 0), @(0, 720), @(1280, 720))) {
                $sum = 0.0; $count = 0
                for ($y = $box[1] + 20; $y -lt $box[1] + 700; $y += 40) {
                    for ($x = $box[0] + 20; $x -lt $box[0] + 1260; $x += 40) {
                        if ($x -gt 2350 -and $y -lt 220) { continue }
                        $c = $img.GetPixel($x, $y); $sum += 0.3 * $c.R + 0.6 * $c.G + 0.1 * $c.B; $count++
                    }
                }
                $q += [math]::Round($sum / $count, 1)
            }
            $img.Dispose()
            "skip[$n] '$skipSet' : $fps FPS, haut-gauche $($q[0]), haut-droit $($q[1]), bas-gauche $($q[2]), bas-droit $($q[3])"
            $n++
        }
        [IO.File]::WriteAllText((Join-Path $plug 'nier_fsr_p2skip.txt'), '', $utf8)
    }
    if ($Menu) {
        # Relevé 1 en jeu, relevé 2 avec le menu pause ouvert ; on ne choisit rien dans le menu et on le referme.
        & $py $g "focus; flag $plug; sleep 8000"
        & $py $g "focus; tap esc; sleep 3000; shot $S/$($Name)_menu.png full; flag $plug; sleep 8000; shot $S/$($Name)_menu2.png full"
        & $py $g "focus; tap esc; sleep 2000; shot $S/$($Name)_ferme.png full"
    } elseif ($Inventory) {
        # Un relevé par point de vue. Le plugin supprime le drapeau quand il le prend.
        & $py $g "focus; flag $plug; sleep 8000"
        & $py $g "focus; mouse 700 0 800; sleep 2000; shot $S/$($Name)_vue2.png full; flag $plug; sleep 8000"
        & $py $g "focus; hold w; sleep 700; flag $plug; sleep 2500; release w; sleep 6000; shot $S/$($Name)_vue3.png full"
    }
    if ($Bench) {
        Remove-Item -LiteralPath "$plug\nier_fsr_bench.csv" -ErrorAction SilentlyContinue
        & $py $g "focus; bench arret $plug; sleep 20000; benchend $plug"
        & $py $g "focus; bench rotation $plug; mouse 2500 0 4000; mouse -2500 0 4000; benchend $plug"
        & $py $g "focus; bench course $plug; hold w; sleep 5000; release w; hold s; sleep 5000; release s; benchend $plug"
    }
    if ($AltTab) { $env:PYTHONIOENCODING='utf-8'; & $py "$PSScriptRoot\alttab.py" }
    if ($Move) { & $py "$PSScriptRoot\move.py" "$S\$Name" $Fg }
    & $py $g "focus; mouse 500 0 600; shot $S/$($Name)_rotation.png full"
}
finally {
    $p = Get-Process NAMS -ErrorAction SilentlyContinue
    # Jeu figé (le journal avance toutes les 10 s quand tout va bien) : relever les piles AVANT de fermer.
    if ($p -and ((Get-Date) - (Get-Item -LiteralPath "$plug\nier_fsr.log").LastWriteTime).TotalSeconds -gt 25) {
        "JEU FIGÉ : piles dans out\$($Name)_piles.txt"
        & $py "$PSScriptRoot\stacks.py" $p.Id "$PSScriptRoot\..\..\build\Release" $p.MainWindowHandle |
            Set-Content -LiteralPath "$S\$($Name)_piles.txt" -Encoding utf8
    }
    if ($p) { $p.CloseMainWindow() | Out-Null; $p.WaitForExit(30000) | Out-Null }
    Remove-Item -Path "$plug\nier_fsr_*.flag", "$plug\nier_fsr_p2skip.txt" -Force -ErrorAction SilentlyContinue
    if (($Bench -or $Cost) -and (Test-Path "$plug\nier_fsr_bench.csv")) {
        Move-Item -LiteralPath "$plug\nier_fsr_bench.csv" -Destination "$S\$Name.bench.csv" -Force
        $env:PYTHONIOENCODING = 'utf-8'
        & $py -I "$PSScriptRoot\bench_report.py" $Name "$S\$Name.bench.csv"
    } elseif ($Bench -or $Cost) { "BENCHMARK : aucune mesure écrite" }
    if ($Inventory) {
        $d = "$S\$Name"; New-Item -ItemType Directory -Force $d | Out-Null
        Get-ChildItem -LiteralPath $plug -Filter 'nier_fsr_*' |
            Where-Object { $_.Name -match '^nier_fsr_(frame_|passes_|passtime_|shader|dump_|cb_)' } |
            ForEach-Object { Move-Item -LiteralPath $_.FullName -Destination $d -Force }
        "relevés : $(@(Get-ChildItem $d -Filter 'nier_fsr_passes_*').Count) inventaires, $(@(Get-ChildItem "$d\nier_fsr_shaders" -ErrorAction SilentlyContinue).Count) shaders"
    }
    $log = Get-Content -LiteralPath "$plug\nier_fsr.log" -Encoding UTF8
    Copy-Item -LiteralPath "$plug\nier_fsr.log" -Destination "$S\$Name.log" -Force
    $summary = @("$Name : render_scale $Scale, FSR4 $Fsr4, génération $Fg, netteté $($Sharp * 25) %")
    $summary += $log | Where-Object { $_ -match 'contexte|désactivé|refus|erreur|avertissement|essai P2|P2 :|FSR :' }
    if ($still) {
        # Les 30 secondes à l'arrêt qui précèdent la première capture.
        $summary += $log | Where-Object {
            if ($_ -notmatch '^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3}) .*(coût|Present :|intercalées|saccades)') { return $false }
            $at = [datetime]::ParseExact($Matches[1], 'yyyy-MM-dd HH:mm:ss.fff', $null)
            $at -le $still -and $at -ge $still.AddSeconds(-30)
        }
    }
    $summary | Set-Content -LiteralPath "$S\$Name.txt" -Encoding utf8
    $summary
    if (-not (Get-Process NAMS -ErrorAction SilentlyContinue)) {
        Copy-Item -LiteralPath $bak -Destination $toml -Force
        if ($setExisted) { [IO.File]::WriteAllText($set, $setBefore, $utf8) } else { Remove-Item -LiteralPath $set -Force }
        if ($BlurOff) { Copy-Item -LiteralPath (Join-Path $savesBak 'SystemData.dat') -Destination (Join-Path $saves 'SystemData.dat') -Force }
        "réglages restaurés"
    } else { "JEU ENCORE OUVERT : réglages non restaurés ($bak)" }
    $changed = @(Get-ChildItem -LiteralPath $savesBak -File | Where-Object {
        $now = Join-Path $saves $_.Name
        -not (Test-Path -LiteralPath $now) -or (Get-FileHash -LiteralPath $now).Hash -ne (Get-FileHash -LiteralPath $_.FullName).Hash
    } | ForEach-Object Name)
    if ($changed) { "SAUVEGARDES MODIFIÉES : $($changed -join ', ') (copie : $savesBak)" } else { "sauvegardes identiques" }
}
