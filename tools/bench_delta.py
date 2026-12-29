"""Compare patch payloads for files changed in place; run on trusted local builds only.

Put hdiffz, hpatchz, bsdiff, bspatch and zstd on PATH, then run:
python3 tools/bench_delta.py old.app new.app --rounds 3
Times include file I/O and process launch but not comparison or tree reconstruction.
"""
import argparse
import statistics
import subprocess
import tempfile
import time
from pathlib import Path


def commands(mode, old, new, patch, result):
    if mode == 'bsdiff':
        return ['bsdiff', old, new, patch], ['bspatch', old, result, patch]
    if mode == 'zstd':
        prefix = '--patch-from=' + str(old)
        return (['zstd', '-q', '-16', prefix, new, '-o', patch],
                ['zstd', '-q', '-d', prefix, patch, '-o', result])
    diff = ['hdiffz', '-d', '-m-4', '-p-4']
    if mode == 'hdiff-bsd':
        return diff + ['-BSD', old, new, patch], ['bspatch', old, result, patch]
    if mode == 'hdiff-1':
        diff[-1] = '-p-1'
    return diff + ['-c-zstd-16', old, new, patch], ['hpatchz', old, patch, result]


def timed(cmd):
    start = time.perf_counter()
    proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
    elapsed = time.perf_counter() - start
    if proc.returncode:
        raise RuntimeError(f'{cmd}: {proc.stdout.decode(errors="replace")}')
    return elapsed


def files(root):
    return {f.relative_to(root) for f in root.rglob('*') if not f.is_symlink() and f.is_file()}


def bench(mode, paths, old, new, directory):
    size = 0
    encode = decode = 0.0
    for i, path in enumerate(paths):
        patch = directory / f'{i}.delta'
        result = directory / f'{i}.out'
        make, apply = commands(mode, old/path, new/path, patch, result)
        encode += timed(make)
        size += patch.stat().st_size
        decode += timed(apply)
        if result.read_bytes() != (new/path).read_bytes():
            raise ValueError(f'{mode}: mismatch in {path}')
    return size, encode, decode


def main():
    modes = ['hdiff', 'hdiff-1', 'hdiff-bsd', 'bsdiff', 'zstd']
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('old', type=Path)
    parser.add_argument('new', type=Path)
    parser.add_argument('--rounds', type=int, default=3)
    parser.add_argument('--modes', choices=modes, nargs='+', default=modes)
    args = parser.parse_args()
    a, b = args.old.resolve(), args.new.resolve()
    if files(a) != files(b):
        parser.error('use two trees with the same regular files')
    paths = sorted(p for p in files(b) if (a/p).read_bytes() != (b/p).read_bytes())
    if not paths or args.rounds < 1:
        parser.error('need changed files and at least one round')
    print('Changed:', *paths, flush=True)
    rows = {m: [] for m in args.modes}
    for r in range(args.rounds):
        for mode in args.modes:
            with tempfile.TemporaryDirectory() as tmp:
                row = bench(mode, paths, a, b, Path(tmp))
            rows[mode].append(row)
            print(f'{r+1} {mode}: {row[0]} bytes, diff {row[1]:.4f}s apply {row[2]:.4f}s verified', flush=True)
    for mode, trials in rows.items():
        print(mode, 'median bytes, diff s, apply s:', *map(statistics.median, zip(*trials)))


if __name__ == '__main__':
    main()
