# Essais en jeu de la phase B1 du benchmark (SPEC_BENCH.md § 14). Sauvegarde rapide du parc (point d'accès), échelle
# de rendu 1, caméra immobile. Sept lancements, clavier et souris à ne pas toucher :
#   1. b1_seg : DLL avec le module, FSR 3.1 Quality + génération d'images + vérificateur d'AMD, un segment de 30 s
#      lancé par le fichier de commande -> out\b1_seg.results.json ;
#   2-7. coût du module au repos : 30 s à l'arrêt mesurées par diag/bench, DLL avec puis sans le module, en alternance,
#      trois fois chacune (FSR 4 Quality, sans génération d'images).
# DLL sans le module : build\nobench (cmake -S . -B build\nobench -DNIER_FSR_BENCH=OFF ; lors de l'essai du 2026-12-08,
# c'était build\Release, le module étant alors désactivé par défaut). À la fin, la DLL sans le module est réinstallée. S'arrête au premier incident ; un essai déjà fait
# n'est pas refait.
param([string]$Only = '')
$root = Resolve-Path "$PSScriptRoot\..\.."
$with = "$root\build\bench\Release\nier_fsr.dll"
$without = "$root\build\nobench\Release\nier_fsr.dll"
foreach ($dll in $with, $without) { if (-not (Test-Path -LiteralPath $dll)) { "DLL absente : $dll"; exit 1 } }
$bad = 'interrompu|inattendu|JEU OUVERT|JEU ENCORE|SAUVEGARDES MODIFIÉES|désactivé|FIGÉ|JEU FERMÉ'
$runs = @(, @('b1_seg', $with, @('-Fsr4', 'false', '-Fg', 'true', '-Check', '-Segment', '30')))
foreach ($i in 1..3) {
    $runs += , @("b1_cost_with_$i", $with, @('-Fsr4', 'true', '-Fg', 'false', '-Cost'))
    $runs += , @("b1_cost_without_$i", $without, @('-Fsr4', 'true', '-Fg', 'false', '-Cost'))
}
try {
    foreach ($r in $runs) {
        $name, $dll, $extra = $r
        if ($Only -and $name -notmatch $Only) { continue }
        if ((Test-Path "$PSScriptRoot\out\$name.results.json") -or (Test-Path "$PSScriptRoot\out\$name.bench.csv")) { "=== $name déjà fait"; continue }
        "=== $name  $(Get-Date -Format HH:mm:ss)  ($(Split-Path (Split-Path $dll) -Parent | Split-Path -Leaf))"
        & "$root\install.ps1" -Dll $dll | Out-Null
        $params = @{ Name = $name; Scale = '1.0'; Mode = 'quality' }
        for ($k = 0; $k -lt $extra.Count; $k++) {
            $key = $extra[$k].TrimStart('-')
            if ($k + 1 -lt $extra.Count -and -not $extra[$k + 1].StartsWith('-')) { $params[$key] = $extra[$k + 1]; $k++ } else { $params[$key] = $true }
        }
        $out = & "$PSScriptRoot\trial.ps1" @params
        $out | Where-Object { $_ -match 'segment|cout|plafond|sauvegardes|SAUVEGARDES|réglages|interrompu|inattendu|FIGÉ|JEU|avertissement|erreur|aucune mesure' }
        if (($out -join "`n") -cmatch $bad) { "ARRÊT de la série sur $name"; exit 1 }
        Start-Sleep 10
    }
    "série terminée"
}
finally {
    if (-not (Get-Process NAMS -ErrorAction SilentlyContinue)) {
        & "$root\install.ps1" -Dll $without | Out-Null
        "DLL sans le module réinstallée"
    }
}
