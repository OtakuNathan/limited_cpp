"""Compare the identical business TU with the checker switched on/off (Linux)."""
from pathlib import Path
import os
import statistics
import subprocess
import tempfile
import time

root = Path(__file__).resolve().parents[2]
base = ['clang++-19', '-std=c++14', '@cmake/warnings.rsp', '-O3', '-DNDEBUG', '-Iinclude', '-I../lease/lease',
        '-S', 'examples/swap.cpp']
plugin = ['-fplugin=build/lcpp.so', '-Xclang', '-add-plugin', '-Xclang', 'lcpp',
          f'-fplugin-arg-lcpp-sdk={root}/include', f'-fplugin-arg-lcpp-roots={root}/examples']
with tempfile.TemporaryDirectory() as tmp:
    paths = [Path(tmp)/f'{mode}.s' for mode in ('plain','checked')]
    measurements = [[], []]
    for i in range(6):
        for mode in (i%2, 1-i%2):
            start = time.perf_counter()
            proc = subprocess.Popen(base+(plugin if mode else [])+['-o',str(paths[mode])], cwd=root)
            _, status, usage = os.wait4(proc.pid,0)
            proc.returncode = os.waitstatus_to_exitcode(status)
            if proc.returncode:
                raise SystemExit(proc.returncode)
            measurements[mode].append((time.perf_counter()-start,usage.ru_maxrss))
    if paths[0].read_bytes()!=paths[1].read_bytes():
        raise SystemExit('assembly differs, inspect code generation before accepting')
    print('identical assembly')
    for path, data in zip(paths,measurements):
        print(path.stem,'median seconds, median peak KiB',*(statistics.median(x) for x in zip(*data)))
