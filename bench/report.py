import csv
from collections import defaultdict
from pathlib import Path
from statistics import median
import sys

groups = defaultdict(lambda: defaultdict(list))
for f in sorted(Path(sys.argv[1]).glob("*-*.csv")):
    cases = defaultdict(list)
    with f.open() as stream:
        for row in csv.DictReader(stream):
            cases[row["case"]].append((float(row["base_ns"]), float(row["test_ns"])))
    prefix, _, suffix = f.stem.rpartition("-")
    label = prefix if suffix.isdigit() else f.stem
    for name, pairs in cases.items():
        assert len(pairs) == 13, f"{f}: incomplete {name}"
        groups[label][name].append(pairs)

for label, cases in groups.items():
    repeated = any(len(batches) > 1 for batches in cases.values())
    spread = "across-process range" if repeated else "paired quartiles"
    print(label, "   base ns   test ns   ratio  ", spread)
    for name, batches in cases.items():
        a, b = [median(median(p[k] for p in pairs) for pairs in batches) for k in (0, 1)]
        ratios = [sorted(y/x for x, y in pairs) for pairs in batches]
        centers = list(map(median, ratios))
        low, high = (min(centers), max(centers)) if repeated else (ratios[0][3], ratios[0][9])
        print(f"{name:15} {a:9.3f} {b:9.3f} {median(centers):7.3f}   [{low:.3f}, {high:.3f}]")
