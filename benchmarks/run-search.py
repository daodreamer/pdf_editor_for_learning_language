"""Full-text search on the fixed real textbook; local artifacts only, no uploads.

Needs a full-book OCR store of the textbook (the textbook has no text layer), e.g. the one
benchmarks/run-ocr-book.py left in <run>/workspace-full/ocr-books-v1. Each process copies it
into its own isolated workspace; the source store is never written.

Phases (separate langlern_tests processes, see tests/shell/search_tests.cpp):
  1. cost:   per-page read/verify/decode and match cost over the store; PDFium text-layer
             cost per page on a synthetic text PDF (scan-vs-index evidence).
  2. words:  in the real UI, from page 34: time to the first hit and to the end of the
             whole-book search for several French words (inside the "search" processes).
  3. scroll: scrolling one viewport per second with full-book searches running back to back
             ("search") or no search ("idle"), --repeat rounds each, interleaved; Qt
             frameSwapped intervals.
The PDF is hashed before and after. Results: <run>/summary.json plus per-process traces.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import statistics
import subprocess
import sys

p = argparse.ArgumentParser()
default_exe = 'build/windows/langlern_tests.exe' if sys.platform == 'win32' else 'build/macos/langlern_tests'
p.add_argument('--exe', type=Path, default=Path(default_exe))
p.add_argument('--run', type=Path, required=True, help='new directory under benchmarks/results/')
p.add_argument('--store', type=Path, required=True, help='ocr-books-v1 directory holding the textbook')
p.add_argument('--repeat', type=int, default=3)
p.add_argument('--seconds', type=int, default=20, help='scroll phase length per process')
p.add_argument('--native-pages', type=int, default=300)
a = p.parse_args()
pdf = Path(os.environ.get('LANGLERN_REAL_PDF', 'C:/Users/jiong/Desktop/法语/你好法语3学生用书第二版.pdf'))
exe, run, store = a.exe.resolve(), a.run.resolve(), a.store.resolve()
if not exe.is_file() or not pdf.is_file() or not store.is_dir():
    p.error('existing executable, OCR store and LANGLERN_REAL_PDF required')
run.mkdir(parents=True, exist_ok=False)

def digest(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()

def rows(path):
    return [json.loads(line) for line in path.read_text(encoding='utf-8').splitlines() if line.strip()] if path.exists() else []

pdf_before = digest(pdf)
profiles = [d for d in (store / pdf_before).iterdir() if d.is_dir()] if (store / pdf_before).is_dir() else []
if len(profiles) != 1:
    p.error(f'store must hold exactly one profile of the textbook {pdf_before}')
store_pages = len(list((profiles[0] / 'pages').glob('*.lpo')))
root = Path(__file__).resolve().parents[1]
git = subprocess.run(['git', 'rev-parse', 'HEAD'], cwd=root, capture_output=True, text=True).stdout.strip()
dirty = subprocess.run(['git', 'status', '--porcelain'], cwd=root, capture_output=True, text=True).stdout.strip() != ''
manifest = {'platform': platform.platform(), 'machine': platform.machine(), 'cpu_count': os.cpu_count(),
            'exe_sha256': digest(exe), 'git_head': git, 'worktree_dirty': dirty,
            'pdf_sha256': pdf_before, 'pdf_bytes': pdf.stat().st_size, 'store': str(store), 'store_profile': profiles[0].name,
            'store_pages': store_pages, 'repeat': a.repeat, 'seconds': a.seconds,
            'notes': 'Release build; warm OS cache after hashing; background OCR off during the UI phases; frame times are Qt '
                     'frameSwapped intervals (render loop), not display scanout; memory/CPU are whole test-process figures.'}
(run / 'manifest.json').write_text(json.dumps(manifest, indent=2), encoding='utf-8')
summary = {'manifest': manifest}

def launch(name, test, extra, timeout):
    env = os.environ.copy()
    env['LANGLERN_REAL_PDF'] = str(pdf)
    env['QTEST_FUNCTION_TIMEOUT'] = str(timeout * 1000)
    env.update(extra)
    with (run / f'{name}.log').open('w', encoding='utf-8') as log:
        try:
            code = subprocess.run([str(exe), 'search', test], env=env, stdout=log, stderr=subprocess.STDOUT, timeout=timeout).returncode
        except subprocess.TimeoutExpired:
            code = 'timeout'
    return code, (run / f'{name}.log').read_text(encoding='utf-8', errors='replace')

# 1. cost
code, log = launch('cost', 'measureScanCost', {'LANGLERN_SEARCH_MEASURE_STORE': str(profiles[0]),
                                               'LANGLERN_SEARCH_MEASURE_NATIVE_PAGES': str(a.native_pages)}, 600)
summary['cost'] = {'exit': code, 'rows': [json.loads(m) for m in re.findall(r'(\{"[^\n]*\})', log)]}

# 2+3. words and scroll, interleaved
summary['processes'] = []
words, frames = {}, {'search': [], 'idle': []}
for i in range(a.repeat):
    for mode in ('search', 'idle'):
        name = f'{mode}-{i}'
        trace = run / f'{name}.jsonl'
        code, _ = launch(name, 'benchmarkRealTextbook', {'LANGLERN_SEARCH_TRACE': str(trace), 'LANGLERN_SEARCH_BENCH': mode,
                                                         'LANGLERN_SEARCH_OCR_STORE': str(store), 'LANGLERN_SEARCH_SECONDS': str(a.seconds)}, a.seconds + 300)
        r = rows(trace)
        end = next((x for x in r if x['event'] == 'end'), {})
        summary['processes'].append({'name': name, 'exit': code, 'begin': next((x for x in r if x['event'] == 'begin'), {}),
                                     'scroll': end.get('scroll'), 'searches': end.get('searches'),
                                     'frames_while_searching': end.get('frames_while_searching'),
                                     'peak_resident_bytes': end.get('peak_resident_bytes'), 'cpu_seconds': end.get('cpu_seconds')})
        frames[mode] += end.get('scroll_raw_ms', [])
        for x in r:
            if x['event'] == 'word':
                words.setdefault(x['query'], []).append({k: x[k] for k in ('hits', 'first_hit_ms', 'done_ms', 'searched', 'unrecognized', 'first_page')})

def pct(v, q):
    v = sorted(v)
    return v[max(0, -(-int(q * len(v) * 1000) // 1000) - 1)] if v else None

summary['words'] = {w: {'runs': runs, 'hits': runs[0]['hits'],
                        'first_hit_ms_median': statistics.median([r['first_hit_ms'] for r in runs if r['first_hit_ms'] >= 0]) if any(r['first_hit_ms'] >= 0 for r in runs) else None,
                        'done_ms_median': statistics.median([r['done_ms'] for r in runs])} for w, runs in words.items()}
summary['scroll'] = {m: {'frames': len(v), 'p50_ms': pct(v, .5), 'p95_ms': pct(v, .95), 'p99_ms': pct(v, .99), 'max_ms': max(v) if v else None,
                         'over_16_67': sum(1 for t in v if t > 16.67)} for m, v in frames.items()}
summary['pdf_sha256_after'] = digest(pdf)
summary['pdf_unchanged'] = summary['pdf_sha256_after'] == pdf_before
(run / 'summary.json').write_text(json.dumps(summary, indent=2, ensure_ascii=False), encoding='utf-8')
print(json.dumps({'words': {w: {k: v for k, v in x.items() if k != 'runs'} for w, x in summary['words'].items()},
                  'scroll': summary['scroll'], 'pdf_unchanged': summary['pdf_unchanged'],
                  'exits': [x['exit'] for x in summary['processes']], 'cost': summary['cost']['rows']}, indent=2, ensure_ascii=False))
