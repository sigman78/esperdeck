"""Run the mosh libFuzzer targets. Mutations and crash files stay in the
build tree, under fuzz-results/TARGET/ (README.md)."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parent
TARGETS = ('wire', 'inflate', 'pb', 'start', 'ssp')


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--build', type=Path, required=True, help='the MOSH_BUILD_FUZZERS build')
    ap.add_argument('--target', choices=TARGETS + ('all',), default='all')
    ap.add_argument('--seconds', type=int, default=60, help='time per target')
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--jobs', type=int, default=2, help='targets run at once')
    ap.add_argument('--rss-limit-mb', type=int, default=1024)
    ap.add_argument('--replay', type=Path, help='run one saved input')
    a = ap.parse_args()
    if a.replay and a.target == 'all':
        ap.error('--replay needs a --target')
    targets = TARGETS if a.target == 'all' else (a.target,)
    suffix = '.exe' if os.name == 'nt' else ''
    exes = {}
    for t in targets:
        exe = a.build.resolve() / 'fuzz' / f'fuzz_{t}{suffix}'
        if not exe.is_file():
            ap.error(f'{exe} missing; configure with -DMOSH_BUILD_FUZZERS=ON')
        exes[t] = exe

    def run(t):
        work = a.build.resolve() / 'fuzz-results' / t
        artifacts, corpus = work / 'artifacts', work / 'corpus'
        artifacts.mkdir(parents=True, exist_ok=True)
        corpus.mkdir(exist_ok=True)
        cmd = [str(exes[t]), '-max_len=65536', '-timeout=10', f'-rss_limit_mb={a.rss_limit_mb}',
               '-print_final_stats=1', '-artifact_prefix=' + artifacts.as_posix() + '/']
        if a.replay:
            cmd.append(str(a.replay.resolve()))
        else:
            cmd += [f'-max_total_time={a.seconds}', f'-seed={a.seed}',
                    str(corpus), str(ROOT / 'corpus' / t)]
        log = work / ('replay.log' if a.replay else 'fuzz.log')
        print(f'{t}: starting; log {log}', flush=True)
        with log.open('wb') as out:
            try:
                code = subprocess.run(cmd, stdout=out, stderr=subprocess.STDOUT,
                                      timeout=a.seconds + 60).returncode
            except subprocess.TimeoutExpired:
                code = 124
        print(f'{t}: exit {code}; artifacts {artifacts}', flush=True)
        return code

    with ThreadPoolExecutor(max_workers=1 if a.replay else a.jobs) as pool:
        return int(any(c != 0 for c in pool.map(run, targets)))


if __name__ == '__main__':
    sys.exit(main())
