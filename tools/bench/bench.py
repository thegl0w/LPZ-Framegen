"""LPZ Framegen - PC bench for the game-vector shaders (source/vg), skip-one scoring.

    python tools/bench/bench.py [--out DIR] [--set FILE:OLD=>NEW ...] [--crop X,Y,W] [--scene k=v,...]

Runs the same GLSL that runs on the PS5 (compiled with glslangValidator to SPIR-V) on this PC's Vulkan GPU, through
tools/bench/vkrun.c. Skip-one: from frames N-1 and N+1 it generates the middle frame and compares it with the real
frame N. Motion is doubled, so scores are pessimistic, but they rank variants.

Input today: a synthetic scene with exact motion vectors and depth (tools/bench/scene.comp: panning camera with a
slow roll, a box moving at its own speed, a thin pole, a static HUD). Console captures plug in at the same place once
the capture build exists (same resources: colour 4K rgba8, HUD 4K rgba8, MV rg32f and depth r32f at render size).

--set changes a shader's source text before compiling, for sweeps without editing the tree, e.g.
    --set "vg_compose.comp:1.15 + 1e-5=>1.30 + 1e-5"
Prints PSNR, edge-weighted mean error, % of pixels with visible error (> 0.1), and per-pass GPU time on this PC.
Writes <out>/sbs.png (previous | generated / real | error x4), sbs_crop.png, and sbs_guard_crop.png (draft | Guard /
real | error). Guard runs on a stand-in draft (50/50 blend) until the MihawkGen network runs on the PC.
Only the Python standard library is used. GPL-3.0-or-later.
"""
import argparse, math, os, re, shutil, struct, subprocess, sys, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
VG = os.path.join(ROOT, 'source', 'vg')
W4, H4 = 3840, 2160
cd = lambda a, b: -(-a // b)
fbits = lambda f: struct.unpack('<i', struct.pack('<f', f))[0]


def tool(name, env, default):
    p = os.environ.get(env) or shutil.which(name) or default
    if not p or not os.path.exists(p) and not shutil.which(p): sys.exit('%s not found (set %s)' % (name, env))
    return p


def compile_all(out, sets, defs=()):
    """vg shaders + bench shaders -> SPIR-V. vg_fill gets one module per (STEP, FG) like vg/compile.sh."""
    glslang = tool('glslangValidator', 'GLSLANG', r'C:\VulkanSDK\1.4.363.1\Bin\glslangValidator.exe')
    src = os.path.join(out, 'src'); os.makedirs(src, exist_ok=True)
    shutil.copy(os.path.join(VG, 'common.glsl'), src)
    files = {f: os.path.join(VG, f) for f in os.listdir(VG) if f.endswith('.comp')}
    files.update({f: os.path.join(HERE, f) for f in ('scene.comp', 'score.comp', 'sbs.comp', 'blend.comp', 'up.comp')})
    texts = {f: open(p, encoding='utf-8').read() for f, p in files.items()}
    for s in sets:
        f, rest = s.split(':', 1); old, new = rest.split('=>', 1)
        assert texts[f].count(old) >= 1, 'not found in %s: %r' % (f, old)
        texts[f] = texts[f].replace(old, new)
    fill = texts.pop('vg_fill.comp')
    for step, fg in ((1, 1), (32, 0), (16, 0), (8, 0), (4, 0), (2, 0), (1, 0)):
        t = fill.replace('const int STEP = 1;', 'const int STEP = %d;' % step).replace('const int FG = 0;', 'const int FG = %d;' % fg)
        texts['vg_fill_%s.comp' % ('fg' if fg else step)] = t
    spv = {}
    for f, t in texts.items():
        p = os.path.join(src, f); open(p, 'w', encoding='utf-8', newline='\n').write(t)
        o = os.path.join(out, f.replace('.comp', '.spv'))
        r = subprocess.run([glslang, '-V', '--target-env', 'vulkan1.1'] + list(defs) + [p, '-o', o], capture_output=True, text=True)   # defs: -DOUT_W=2560 ... (mgbench --output 1440)
        if r.returncode: sys.exit('glslang %s:\n%s%s' % (f, r.stdout, r.stderr))
        spv[f[:-5]] = o
    return spv


def scene_params(spec):
    p = dict(cam_v=24.0, box_v=60.0, rot=0.004, rw=2304, rh=1296)   # output px per frame; rot in rad per frame
    for kv in filter(None, (spec or '').split(',')):
        k, v = kv.split('='); p[k] = float(v)
    p['rw'], p['rh'] = int(p['rw']), int(p['rh'])
    return p


def job(spv, out, sp, crop, cap=None):
    RW, RH = sp['rw'], sp['rh']; EW, EH = RW, RH
    L = []
    for n in ('C0', 'C1', 'C2', 'GEN', 'CX', 'DRAFT', 'GUARD'): L.append('image %s %d %d rgba8' % (n, W4, H4))
    for n in ('H0', 'H1', 'H2'): L.append('image %s %d %d rgba8' % (n, W4, H4))
    if cap:   # console capture: raw RG16F vectors, R32F depths, colour 1600x900 upscaled to 4K
        L.append('image MV2 %d %d rg16f %s' % (RW, RH, cap + 'vetores.rgba'))
        L.append('image MVX %d %d rg32f' % (RW, RH))
    else:
        for n in ('MV2', 'MVX'): L.append('image %s %d %d rg32f' % (n, RW, RH))
    for n in ('DP2', 'DP0', 'DPX', 'DPZ'): L.append('image %s %d %d r32f' % (n, RW, RH))
    for n in ('KEY', 'IDXA', 'IDXB'): L.append('buffer %s %d' % (n, EW * EH * 4))
    L.append('buffer EXTB 256')
    ng = cd(W4, 8) * cd(H4, 8)
    for n in ('SCG', 'SCR', 'SCD', 'SCGD'): L.append('buffer %s %d' % (n, ng * 16))
    L += ['image SBS 1920 1080 rgba8', 'image SBSC 1920 1080 rgba8', 'image SBSG 1920 1080 rgba8']
    def scene(which, t, dt, col, hud, mv, dp):
        push = [which, fbits(t), fbits(dt), fbits(sp['cam_v']), fbits(sp['box_v']), RW, RH, fbits(sp['rot'])]
        grid = (cd(W4, 8), cd(H4, 8)) if which == 0 else (cd(RW, 8), cd(RH, 8))
        L.append('pass %s %d %d %s I:%s,I:%s,I:%s,I:%s' % (spv['scene'], grid[0], grid[1], ','.join(map(str, push)), col, hud, mv, dp))
    # frames: 0 = previous (N-1), 1 = real middle (N), 2 = current (N+1); vectors of frame 2 point back to frame 0
    if cap:
        # no real middle frame in a capture: C1 = the current frame (scores are then only a sanity check)
        L.append('image CPS 1600 1000 rgba8 %s' % (cap + 'anterior.rgba')); L.append('image CCS 1600 1000 rgba8 %s' % (cap + 'atual.rgba'))
        L.append('image DPF %d %d r32f %s' % (RW, RH, cap + 'profundidade.rgba')); L.append('image DPP %d %d r32f %s' % (RW, RH, cap + 'prof_anterior.rgba'))
        for src, dst in (('CPS', 'C0'), ('CCS', 'C2'), ('CCS', 'C1')):
            L.append('pass %s %d %d - S,T:%s,I:%s' % (spv['up'], cd(W4, 8), cd(H4, 8), src, dst))
        L.append('pass %s %d %d %d,%d T:DPF,I:DP2' % (spv['vg_savedp'], cd(RW, 8), cd(RH, 8), RW, RH))   # copies into the r32f images used below
        L.append('pass %s %d %d %d,%d T:DPP,I:DP0' % (spv['vg_savedp'], cd(RW, 8), cd(RH, 8), RW, RH))
    else:
        for i in range(3): scene(0, float(i), 1.0, 'C%d' % i, 'H%d' % i, 'MVX', 'DPX')
        scene(1, 0.0, 1.0, 'CX', 'H0', 'MVX', 'DP0')
        scene(1, 2.0, 2.0, 'CX', 'H0', 'MV2', 'DP2')
    g = '%d %d %d,%d' % (cd(EW, 8), cd(EH, 8), EW, EH)
    V = lambda name, binds, grid=g: L.append('pass %s %s %s' % (spv[name], grid, binds))
    V('vg_clear', 'B:KEY,B:IDXA,B:EXTB')
    V('vg_ext', 'T:MV2,T:DP2,T:DP0,T:DPZ,B:EXTB')
    V('vg_splat1', 'T:MV2,T:DP2,B:KEY,B:EXTB')
    V('vg_splat2', 'T:MV2,T:DP2,B:KEY,B:IDXA,B:EXTB')
    a, b = 'IDXA', 'IDXB'
    for f in ('fg', 32, 16, 8, 4, 2, 1):
        V('vg_fill_%s' % f, 'T:DP2,B:%s,B:%s,B:EXTB' % (a, b)); a, b = b, a
    V('vg_compose', 'S,T:C0,T:C2,T:MV2,T:DP2,T:DP0,T:H2,B:%s,B:EXTB,I:GEN' % a, '%d %d %d,%d' % (cd(W4, 8), cd(H4, 8), EW, EH))
    # Guard on a stand-in draft (50/50 blend): the same index buffer as compose, as in Balanced (HYB)
    L.append('pass %s %d %d - T:C0,T:C2,I:DRAFT' % (spv['blend'], cd(W4, 8), cd(H4, 8)))
    L.append('pass %s %d %d - T:C0,T:C2,I:GUARD' % (spv['blend'], cd(W4, 8), cd(H4, 8)))
    V('vg_guard', 'S,T:C0,T:C2,T:MV2,T:DP2,T:DP0,T:H2,B:%s,B:EXTB,I:GUARD' % a, '%d %d %d,%d' % (cd(W4, 8), cd(H4, 8), EW, EH))
    L.append('pass %s %d %d - T:GEN,T:C1,B:SCG' % (spv['score'], cd(W4, 8), cd(H4, 8)))
    L.append('pass %s %d %d - T:DRAFT,T:C1,B:SCD' % (spv['score'], cd(W4, 8), cd(H4, 8)))
    L.append('pass %s %d %d - T:GUARD,T:C1,B:SCGD' % (spv['score'], cd(W4, 8), cd(H4, 8)))
    L.append('pass %s %d %d - T:C2,T:C1,B:SCR' % (spv['score'], cd(W4, 8), cd(H4, 8)))
    L.append('pass %s 240 135 0,0,0 S,T:C0,T:GEN,T:C1,I:SBS' % spv['sbs'])
    L.append('pass %s 240 135 %d,%d,%d S,T:C0,T:GEN,T:C1,I:SBSC' % ((spv['sbs'],) + crop))
    L.append('pass %s 240 135 %d,%d,%d S,T:DRAFT,T:GUARD,T:C1,I:SBSG' % ((spv['sbs'],) + crop))
    for n in ('SCG', 'SCR', 'SCD', 'SCGD', 'SBS', 'SBSC', 'SBSG', 'EXTB'): L.append('save %s %s' % (n, os.path.join(out, n.lower() + '.bin')))
    p = os.path.join(out, 'job.txt'); open(p, 'w').write('\n'.join(L) + '\n'); return p


def png(path, w, h, rgba):
    rows = b''.join(b'\0' + rgba[y * w * 4:(y + 1) * w * 4] for y in range(h))
    chunk = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) +
                           chunk(b'IDAT', zlib.compress(rows, 6)) + chunk(b'IEND', b''))


def score(path):
    d = open(path, 'rb').read(); v = struct.unpack('<%df' % (len(d) // 4), d)
    se, we, ws, bad = (math.fsum(v[i::4]) for i in range(4))
    n = W4 * H4; mse = se / n
    return dict(psnr=10 * math.log10(1 / mse) if mse > 0 else 99.0, edge_err=we / ws if ws else 0.0, bad_pct=100.0 * bad / n)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--out', default=os.path.join(ROOT, 'build', 'bench'))
    ap.add_argument('--set', action='append', default=[], help='FILE:OLD=>NEW source edit before compiling')
    ap.add_argument('--scene', default='', help='scene parameters, e.g. cam_v=24,box_v=60,rot=0.004')
    ap.add_argument('--crop', default='1500,700,1200', help='crop for sbs_crop.png: X,Y,W in 4K pixels')
    ap.add_argument('--capture', default=None, help='prefix of a console capture (e.g. console-tests/cap1/cap3_) instead of the synthetic scene')
    a = ap.parse_args(argv)
    os.makedirs(a.out, exist_ok=True)
    vkrun = tool('vkrun', 'VKRUN', os.path.join(ROOT, 'build', 'vkrun.exe'))
    spv = compile_all(os.path.join(a.out, 'spv'), a.set)
    sp = scene_params(a.scene)
    if a.capture: sp.update(rw=2304, rh=1296)
    jp = job(spv, a.out, sp, tuple(int(x) for x in a.crop.split(',')), os.path.abspath(a.capture) if a.capture else None)
    r = subprocess.run([vkrun, jp], capture_output=True, text=True)
    if r.returncode: sys.exit('vkrun failed:\n' + r.stdout + r.stderr)
    times = {}
    for line in r.stdout.splitlines():
        m = re.match(r'pass \d+ (\S+) ([\d.]+) ms', line)
        if m: k = os.path.basename(m.group(1))[:-4]; times[k] = times.get(k, 0.0) + float(m.group(2))
    ext = struct.unpack('<6I', open(os.path.join(a.out, 'extb.bin'), 'rb').read()[:24])
    sc = {k: score(os.path.join(a.out, f)) for k, f in (('Game vectors (vg)', 'scg.bin'), ('stand-in draft (blend)', 'scd.bin'),
                                                          ('draft + Guard', 'scgd.bin'), ('repeat current frame', 'scr.bin'))}
    for n, f in (('sbs', 'sbs.png'), ('sbsc', 'sbs_crop.png'), ('sbsg', 'sbs_guard_crop.png')):
        png(os.path.join(a.out, f), 1920, 1080, open(os.path.join(a.out, n + '.bin'), 'rb').read())
    print('scene %s  drawn area %dx%d, depth changes %d (static-scene threshold %d)' % (
        ','.join('%s=%g' % kv for kv in sp.items()), ext[0], ext[1], ext[2], ext[0] * ext[1] // 4000))
    print('%-22s %8s %10s %8s' % ('', 'PSNR dB', 'edge err', 'bad %'))
    for k, v in sc.items(): print('%-22s %8.2f %10.4f %8.2f' % (k, v['psnr'], v['edge_err'], v['bad_pct']))
    vg_ms = sum(v for k, v in times.items() if k.startswith('vg_'))
    print('GPU on this PC: vg passes %.2f ms (%s)' % (vg_ms, ', '.join('%s %.2f' % (k, v) for k, v in times.items() if k.startswith('vg_'))))
    print('images: %s' % os.path.join(a.out, 'sbs.png'))
    return 0


if __name__ == '__main__':
    sys.exit(main())
