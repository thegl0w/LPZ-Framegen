"""LPZ Framegen - bench regression: replay console captures through each Guard preset and compare with recorded results.

    python tools/bench/regress.py --captures ../console-tests --golden ../console-tests/golden.json [--update] [--fx 49,23,67]

For each capture (default set: night garage, daylight balustrade, highway, turning car with a road sign, BREAK IN prompt) and
each preset it runs tools/bench/mgbench.py, hashes the generated frame and records its mean brightness and the Guard pass
time on this PC. Without --update it compares with the golden file: a changed hash is reported with the brightness change,
so an edit meant for one preset that moves another (Performance/Balanced must stay bit-identical to upstream) shows at once.
--update writes the current results as the new golden file. Needs the GPU (ask first) and the console captures.
"""
import argparse, hashlib, json, os, re, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
SET = ['cap1/cap3_', 'cap2/cap3_', 'cap3/cap5_', 'cap4/cap5_', 'cap5/cap2_', 'cap5/cap5_']


def run(cap, fx, out, output=2160):
    r = subprocess.run([sys.executable, '-B', os.path.join(HERE, 'mgbench.py'), '--capture', cap, '--out', out, '--fx', str(fx), '--output', str(output)],
                       capture_output=True, text=True)
    if r.returncode: raise SystemExit('mgbench failed on %s fx %d:\n%s' % (cap, fx, r.stdout[-2000:] + r.stderr[-2000:]))
    m = re.search(r'network\+Guard\s+([\d.]+)', r.stdout); tm = re.search(r'all passes ([\d.]+) ms', r.stdout)
    vk = subprocess.run([os.path.join(ROOT, 'build', 'vkrun.exe'), os.path.join(out, 'job.txt')], capture_output=True, text=True).stdout
    g = [float(l.split()[-2]) for l in vk.splitlines() if 'vg_guard' in l and l.startswith('pass')]
    # the passes the console runs per generated frame (network, RCAS, the Guard chain): not the bench's own colour upscale,
    # input depth copies (vg_savedp) and side-by-side views
    fg = sum(float(l.split()[-2]) for l in vk.splitlines() if l.startswith('pass') and not any(x in l for x in ('up.spv', 'sbs.spv', 'blend.spv', 'vg_savedp')))
    h = hashlib.sha256(open(os.path.join(out, 'gen.bin'), 'rb').read()).hexdigest()[:16]
    return dict(hash=h, bright=float(m.group(1)) if m else None, guard_ms=g[0] if g else None, total_ms=float(tm.group(1)) if tm else None, fg_ms=fg)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--captures', required=True); ap.add_argument('--golden', required=True)
    ap.add_argument('--update', action='store_true'); ap.add_argument('--fx', default='49,23,67')
    ap.add_argument('--output', type=int, default=2160, choices=(2160, 1440), help='1440: the 1440p-swapchain pipe (use its own golden file)')
    ap.add_argument('--out', default=os.path.join(ROOT, 'build', 'regress'))
    a = ap.parse_args()
    gold = json.load(open(a.golden)) if os.path.exists(a.golden) else {}
    cur, changed = {}, 0
    for c in SET:
        cap = os.path.join(a.captures, c)
        if not os.path.exists(cap + 'atual.rgba'): print('skip %s (missing)' % c); continue
        for fx in (int(x) for x in a.fx.split(',')):
            k = '%s fx%d' % (c, fx); r = run(cap, fx, os.path.join(a.out, k.replace('/', '-').replace(' ', '-') + ('-1440' if a.output == 1440 else '')), a.output)
            cur[k] = r; g = gold.get(k)
            if g is None: st = 'new'
            elif g['hash'] == r['hash']: st = 'same'
            else: st = 'CHANGED (brightness %+.2f)' % ((r['bright'] or 0) - (g['bright'] or 0)); changed += 1
            print('%-22s %-34s Guard %5s ms  frame gen %5.2f ms  %s' % (k, st, '%.2f' % r['guard_ms'] if r['guard_ms'] else '-', r['fg_ms'], r['hash']))
    if a.update:
        json.dump(cur, open(a.golden, 'w'), indent=1); print('golden written: %s (%d entries)' % (a.golden, len(cur)))
    else:
        print('%d changed of %d' % (changed, len(cur)))
    return 1 if changed and not a.update else 0


if __name__ == '__main__':
    sys.exit(main())
