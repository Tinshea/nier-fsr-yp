"""Résumé d'un benchmark et comparaison avec les passages précédents de la même condition.

Usage : python -I bench_report.py <nom de l'essai> <fichier .bench.csv>
L'historique est tools/trial/out/bench_history.csv : une ligne par segment et par passage.
"""
import csv
import datetime
import pathlib
import sys

HISTORY = pathlib.Path(__file__).parent / 'out' / 'bench_history.csv'
FIELDS = ['fps_moyennes', 'fps_1pct', 'fps_01pct', 'pire_ms', 'a_coups']


def main():
    name, source = sys.argv[1], pathlib.Path(sys.argv[2])
    with source.open(newline='', encoding='utf-8') as file:
        rows = list(csv.DictReader(file))
    previous = []
    if HISTORY.exists():
        with HISTORY.open(newline='', encoding='utf-8') as file:
            previous = [r for r in csv.DictReader(file) if r['nom'] == name]
    print(f'=== Benchmark {name}')
    print(f'{"segment":10} {"images":>7} {"FPS moy.":>9} {"1 % bas":>8} {"0,1 % bas":>10} {"pire ms":>8} {"à-coups":>8}   avant (dernier passage)')
    for row in rows:
        older = [r for r in previous if r['segment'] == row['segment']]
        line = (f'{row["segment"]:10} {row["images"]:>7} {float(row["fps_moyennes"]):9.1f} {float(row["fps_1pct"]):8.1f} '
                f'{float(row["fps_01pct"]):10.1f} {float(row["pire_ms"]):8.1f} {row["a_coups"]:>8}')
        if older:
            last = float(older[-1]['fps_moyennes'])
            delta = float(row['fps_moyennes']) - last
            line += f'   {last:.1f} ({delta:+.1f})'
            if len(older) >= 2:
                values = [float(r['fps_moyennes']) for r in older] + [float(row['fps_moyennes'])]
                line += f'  étendue sur {len(values)} passages : {min(values):.1f}–{max(values):.1f}'
        print(line)
    if not previous:
        print('(premier passage de cette condition : rien à comparer)')
    HISTORY.parent.mkdir(exist_ok=True)
    new = not HISTORY.exists()
    with HISTORY.open('a', newline='', encoding='utf-8') as file:
        writer = csv.writer(file)
        if new:
            writer.writerow(['nom', 'date', 'segment', 'images', 'secondes'] + FIELDS)
        stamp = datetime.datetime.now().strftime('%Y-%m-%d %H:%M')
        for row in rows:
            writer.writerow([name, stamp, row['segment'], row['images'], row['secondes']] + [row[f] for f in FIELDS])


if __name__ == '__main__':
    main()
