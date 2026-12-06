# Comparaison avec P0 (SPEC_AMD.md, P2) : FSR 4 et 3.1 x les 5 modes sans génération d'images, puis Quality avec
# génération d'images. Échelle de rendu de NAMS à 1, mêmes conditions que notes/reference.md (camp, 2560x1440).
# Douze lancements du jeu, environ 50 minutes, clavier et souris à ne pas toucher. S'arrête au premier incident.
# Résultats : tools\trial\out\p2c_*. Reprend après un arrêt (un essai déjà fait n'est pas refait).
$bad = 'interrompu|inattendu|JEU OUVERT|JEU ENCORE|SAUVEGARDES MODIFIÉES|désactivé|FIGÉ'
$runs = @()
foreach ($fsr4 in 'true', 'false') { foreach ($mode in 'native', 'quality', 'balanced', 'performance', 'ultra') { $runs += ,@($fsr4, $mode, 'false') } }
foreach ($fsr4 in 'true', 'false') { $runs += ,@($fsr4, 'quality', 'true') }
foreach ($r in $runs) {
    $fsr4, $mode, $fg = $r
    $name = 'p2c_fsr{0}_{1}_fg{2}' -f $(if ($fsr4 -eq 'true') { '4' } else { '31' }), $mode, $(if ($fg -eq 'true') { 'on' } else { 'off' })
    if (Test-Path "$PSScriptRoot\out\$($name)_rotation.png") { "=== $name déjà fait"; continue }
    "=== $name  $(Get-Date -Format HH:mm:ss)"
    $out = & "$PSScriptRoot\trial.ps1" -Name $name -Scale 1.0 -Fsr4 $fsr4 -Fg $fg -Mode $mode -Move
    $out
    if (($out -join "`n") -cmatch $bad) { "ARRÊT de la série sur $name"; exit 1 }
    Start-Sleep 10
}
"série terminée"
