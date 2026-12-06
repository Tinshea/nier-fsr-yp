# Mesures de référence (P0) : agrandissement 0,75x et natif, FSR 4 et 3.1, génération d'images coupée et
# active. Huit lancements du jeu, environ 35 minutes, clavier et souris à ne pas toucher.
# S'arrête au premier essai anormal. Résultats : tools\trial\out\p0_*.
$bad = 'interrompu|inattendu|JEU OUVERT|JEU ENCORE|SAUVEGARDES MODIFIÉES|désactivé'
foreach ($scale in '0.75', '1.0') {
    foreach ($fsr4 in 'true', 'false') {
        foreach ($fg in 'false', 'true') {
            $name = 'p0_s{0}_fsr{1}_fg{2}' -f ($scale -replace '\.', ''), $(if ($fsr4 -eq 'true') { '4' } else { '31' }), $(if ($fg -eq 'true') { 'on' } else { 'off' })
            # Reprise après un arrêt : un essai complet (avec sa capture de rotation) n'est pas refait.
            if (Test-Path "$PSScriptRoot\out\$($name)_rotation.png") { "=== $name déjà fait"; continue }
            "=== $name  $(Get-Date -Format HH:mm:ss)"
            $views = $scale -eq '0.75' -and (($fsr4 -eq 'true' -and $fg -eq 'false') -or ($fsr4 -eq 'false' -and $fg -eq 'true'))
            $out = & "$PSScriptRoot\trial.ps1" -Name $name -Scale $scale -Fsr4 $fsr4 -Fg $fg -Move -Views:$views
            $out
            if (($out -join "`n") -cmatch $bad) { "ARRÊT de la série sur $name"; exit 1 }
            Start-Sleep 10
        }
    }
}
"série terminée"
