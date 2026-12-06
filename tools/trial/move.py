"""Captures pendant la course et la rotation : images normales, puis images générées seules."""
import pathlib, subprocess, sys, time
plug = pathlib.Path(r'D:\Download\YoRHa Protocol Launcher (Windows) 772 4.0.1 2026-11-23T12-07Z uhO0pkPVW\YoRHa Protocol Launcher\assets\bins\plugins')
out = pathlib.Path(sys.argv[1]); out.mkdir(exist_ok=True)
game = r'D:\Projet\nier-fsr-yp\tools\gamectl.py'
def run(name):
    d = out.as_posix()
    subprocess.run([sys.executable, game, f'focus; sleep 2000; hold w; sleep 1200; shot {d}/{name}_course.png full; sleep 300; release w; sleep 500; hold s; sleep 1500; release s; sleep 1500'])
    subprocess.run([sys.executable, game, f'focus; mouse 2500 0 4000; shot {d}/{name}_apres.png full'])
run('normal')
# Second argument « true » : la génération d'images est active, on refait le parcours en images générées seules.
if sys.argv[2:] == ['true']:
    flag = plug / 'nier_fsr_fgonly.flag'
    flag.touch()
    time.sleep(3)
    try:
        run('generees')
    finally:
        flag.unlink()
print('captures :', len(list(out.glob('*.png'))))
