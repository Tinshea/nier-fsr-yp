# Mesures finales P6 (SPEC_AMD.md) : FSR 4 et FSR 3.1 x les 5 modes avec génération d'images, puis Quality sans
# génération d'images pour chacune. Échelle de rendu de NAMS à 1, vitesse des objets active (défaut), sauvegarde
# rapide de l'utilisateur. Attente de 120 s après le chargement (le jeu est bridé à 60 images par seconde juste
# après), puis benchmark en trois segments (arrêt, rotation, course). Douze lancements, clavier et souris à ne pas
# toucher. S'arrête au premier incident ; reprend après un arrêt (un essai déjà fait n'est pas refait).
param([string]$Only = '')
$bad = 'interrompu|inattendu|JEU OUVERT|JEU ENCORE|SAUVEGARDES MODIFIÉES|désactivé|FIGÉ'
$runs = @()
foreach ($fsr4 in 'true', 'false') { foreach ($mode in 'native', 'quality', 'balanced', 'performance', 'ultra') { $runs += ,@($fsr4, $mode, 'true') } }
foreach ($fsr4 in 'true', 'false') { $runs += ,@($fsr4, 'quality', 'false') }
foreach ($r in $runs) {
    $fsr4, $mode, $fg = $r
    $name = 'p6m_fsr{0}_{1}_fg{2}' -f $(if ($fsr4 -eq 'true') { '4' } else { '31' }), $mode, $(if ($fg -eq 'true') { 'on' } else { 'off' })
    if ($Only -and $name -notmatch $Only) { continue }
    if (Test-Path "$PSScriptRoot\out\$name.bench.csv") { "=== $name déjà fait"; continue }
    "=== $name  $(Get-Date -Format HH:mm:ss)"
    $out = & "$PSScriptRoot\trial.ps1" -Name $name -Scale 1.0 -Fsr4 $fsr4 -Fg $fg -Mode $mode -Bench -Script 'sleep 120000'
    $out | Where-Object { $_ -match '===|arret|rotation|course|sauvegardes|SAUVEGARDES|réglages|interrompu|inattendu|FIGÉ|JEU|FSR : coût|aucune mesure' }
    if (($out -join "`n") -cmatch $bad) { "ARRÊT de la série sur $name"; exit 1 }
    Start-Sleep 10
}
"série terminée"
