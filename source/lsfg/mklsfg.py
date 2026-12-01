"""LPZ Framegen - mklsfg: monta, no PC, a sequencia do LSFG (Lossless Scaling, modo performance, 1 quadro
gerado) para rodar dentro do jogo, na mesma ordem e com as mesmas ligacoes do lsfg-vk (lsfg_chain.cpp,
lsfg_mipmaps/alpha/beta/gamma/delta/generate.cpp). Gera lsfg_pipe.h (para o injetor).

Os shaders vem do Lossless.dll do proprio jogador (extract.py -> spv/, compile.sh -> out/).
Historico: o LSFG guarda 3 quadros (frame_count % 3); geramos uma lista de passes para cada um (variante h).
"""
import struct, os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from binds import local_size
from spvinfo import info as spv_info

HERE = os.path.dirname(os.path.abspath(__file__))
# Output = the game's display buffers: 3840x2160, or 2560x1440 with LPZ_OUT=1440 (a 1440p swapchain; MihawkGen + Guard and
# the capture mode only). The 1440p pipes use the shaders built for that output by source/shaders/compile1440.sh.
OUT1440 = os.environ.get('LPZ_OUT', '') == '1440'
W, H = (2560, 1440) if OUT1440 else (3840, 2160)   # buffers de tela do jogo
O = lambda x: x * W // 3840                        # a 4K output distance on this output
FLOW_SCALE = float(os.environ.get('LSFG_FLOW', '0.5'))
QUALITY = os.environ.get('LSFG_QUALITY', '0') == '1'   # modo qualidade (padrao do PC): 4 canais em vez de 2
C = 4 if QUALITY else 2
NAME = os.environ.get('LSFG_NAME', 'LP')
CAPTURE = os.environ.get('LSFG_CAP', '0') == '1'
NONE = os.environ.get('LSFG_NONE', '0') == '1'
MIHAWKG = os.environ.get('LSFG_MIHAWK', '0') == '1'  # MihawkGen + Guard (o MihawkGen gera no lugar do Lossless)
GUARD = os.environ.get('LSFG_GUARD', '0') == '1' or MIHAWKG    # Lossless + Guard (confere e so corrige o pixel inventado)
HYB = os.environ.get('LSFG_HYB', '0') == '1' or GUARD        # hibrido: Lossless + bordas refeitas com os vetores do jogo
VG = os.environ.get('LSFG_VG', '0') == '1'          # frame gen com os vetores do jogo (fg/vg), sem o LSFG      # so captura (bancada da frame gen com vetores do jogo), sem o LSFG   # secao de captura (diagnostico) no fim do generate
# ids dos shaders: qualidade = performance - 23 (lsfg-vk)
SID = (lambda s: s - 23 if QUALITY and s >= 280 else s)
cd = lambda a, b: -(-a // b)

# ---- kernels
MIHAWK = os.path.join(HERE, '..', 'mihawk')
EXTRA = {'overlay': (3, [3]), 'menu': (0, [3, 7]), 'ovmenu': (0, [3, 7, 7]), 'boxcopy': (6, [3, 3]), 'raw32': (2, [3, 3]), 'rawmv': (2, [2, 3]), 'rawdp': (2, [2, 3]), 'down4k': (0, [3, 3]), 'rawcol': (2, [2, 3]), 'rawmvf': (2, [2, 3]), 'rawdpf': (2, [2, 3]), 'vg_clear': (2, [7, 7, 7]), 'vg_ext': (2, [2, 2, 2, 2, 7]), 'vg_splat1': (2, [2, 2, 7, 7]), 'vg_splat2': (2, [2, 2, 7, 7, 7]), 'vg_fill_fg': (2, [2, 7, 7, 7]), 'vg_fill_32': (2, [2, 7, 7, 7]), 'vg_fill_16': (2, [2, 7, 7, 7]), 'vg_fill_8': (2, [2, 7, 7, 7]), 'vg_fill_4': (2, [2, 7, 7, 7]), 'vg_fill_2': (2, [2, 7, 7, 7]), 'vg_fill_1': (2, [2, 7, 7, 7]), 'vg_compose': (2, [0, 2, 2, 2, 2, 2, 2, 7, 7, 3]), 'vg_hybrid': (2, [0, 2, 2, 2, 2, 2, 2, 7, 7, 3]), 'vg_guard': (2, [0, 2, 2, 2, 2, 2, 2, 7, 7, 3, 7]), 'vg_blur': (2, [2, 2, 7, 7, 3, 2]), 'vg_maska': (2, [0, 2, 2, 2, 7, 7]), 'vg_maskb': (2, [7]), 'vg_maskc': (2, [7]), 'vg_pers': (2, [0, 2, 2, 2, 2, 2, 2, 7, 3]), 'vg_savedp': (2, [2, 3]), 'reccol': (2, [2, 3])}           # kernels do LPZ (contador, menu): push dwords, tipos
VGDIR = os.path.join(HERE, '..', 'vg', 'out')
# kernels whose code depends on the output size: their 1440p builds (same bindings and push)
S1440 = {k: k + '_1440' for k in ('vg_maska', 'vg_maskb', 'vg_maskc', 'vg_guard', 'vg_blur', 'ovmenu', 'down4k')}
for _k, _v in S1440.items(): EXTRA[_v] = EXTRA[_k]
OK = (lambda k: S1440.get(k, k)) if OUT1440 else (lambda k: k)   # K() maps the names (MihawkGen's own: mkpipe.py names them)
assert not OUT1440 or os.environ.get('LSFG_MIHAWK', '0') == '1' or os.environ.get('LSFG_NONE', '0') == '1', 'LPZ_OUT=1440: MihawkGen + Guard or capture only'
MH_NZ = {}                                   # kernels do MihawkGen: tamanho do grupo em z (conv)
XPUSH = {}                                   # passe -> push fixos (ate 8 dwords) dos kernels do MihawkGen
def kpath(sid, ext):
    if isinstance(sid, str) and sid.startswith('vg_'): return os.path.join(VGDIR, '%s.%s' % (sid, ext))
    return os.path.join(MIHAWK, '%s.%s' % (sid, ext)) if sid in EXTRA else os.path.join(HERE, 'out', '%d.%s' % (sid, ext))
from cache2bin import extract as cache_code
PSBC = os.environ.get('LSFG_PSBC', '0') == '1'      # shaders do Lossless compilados pelo psbc (o compilador da pagina web / do console)
PSBCDIR = os.path.expanduser(os.environ.get('LSFG_PSBC_DIR', '~/lpzb/sb2'))
def kernel_info_psbc(sid):
    code = open(os.path.join(PSBCDIR, '%d.bin' % sid), 'rb').read()
    r1, r2, lds = map(int, open(os.path.join(PSBCDIR, '%d.meta' % sid)).read().split())
    assert (r2 >> 1) & 31 == 3 and not (r2 & 1), (sid, hex(r2))     # user SGPRs: 0, 0, tabela; sem scratch
    ws = struct.unpack('<%dI' % (len(code) // 4), code)
    return dict(sid=sid, code=code, rsrc1=r1, rsrc2=r2, ls=local_size(os.path.join(HERE, 'spv', '%d.spv' % sid)), npush=0, llvm=False,
                scratch=0, psbc=1, hisent=0x1234, movk=sum(1 for x in ws if (x & 0xff80ffff) == 0xb0001234))
def kernel_info(sid):
    if PSBC and isinstance(sid, int): return kernel_info_psbc(sid)
    d = open(kpath(sid, 'cache'), 'rb').read()
    txt = open(kpath(sid, 'txt')).read()
    llvm = 'Shader disassembly is not supported' not in txt         # RADV com LLVM: disassembly com os bytes
    if llvm:
        code = open(kpath(sid, 'bin'), 'rb').read(); i = d.find(code[:32]); assert i > 0, sid
    else:                                                            # RADV ajustado (sem LLVM): codigo tirado do cache
        code, i = cache_code(kpath(sid, 'cache'))
    dis = txt.split('disasm:', 1)[1]
    assert 'scratch_load' not in dis and 'scratch_store' not in dis, '%s usa scratch flat' % sid
    # COMPUTE_PGM_RSRC1/2 in the cache header: at 0xcc/0xd0 when the code starts at 1320 (the Mesa that built the committed
    # shaders), elsewhere in other Mesa versions (26.0: code at 928, words at 216/220). Found by their pattern instead:
    # RSRC1 with the float-mode/IEEE bits all LPZ shaders have, RSRC2 right after it with a sane user SGPR count.
    # Exactly one pair must match.
    cand = [o for o in range(0, i - 8, 4) if (struct.unpack_from('<I', d, o)[0] & 0xffffffc0) == 0x602c0000
            and 1 <= (struct.unpack_from('<I', d, o + 4)[0] >> 1) & 31 <= 16 and struct.unpack_from('<I', d, o + 4)[0] >> 13 == 0]
    assert len(cand) == 1, (sid, cand)
    base = cand[0] - 0xcc
    assert i != 1320 or base == 0, (sid, base)            # the committed shaders keep their old reading
    w = lambda o: struct.unpack_from('<I', d, o + base)[0]
    r1, r2 = w(0xcc), w(0xd0)
    scratch = w(200) if r2 & 1 else 0                                # bytes de scratch por wave (transbordo por buffer)
    assert (r2 >> 10) & 1 == 0, sid                                  # sem TG_SIZE
    assert not (r2 & 1) or (scratch and scratch % 1024 == 0), (sid, scratch)
    npush = EXTRA[sid][0] if sid in EXTRA else 0
    if str(sid).startswith('vg_'): assert 4 <= (r2 >> 1) & 31 <= 3 + npush, (sid, (r2 >> 1) & 31)   # vg: EW sempre usado (1o push)
    else: assert (r2 >> 1) & 31 == 3 + npush, (sid, (r2 >> 1) & 31)  # user SGPRs: 0, 0, tabela, push
    ls = (8, 8, MH_NZ.get(sid, 1)) if sid in EXTRA else local_size(os.path.join(HERE, 'spv', '%d.spv' % sid))
    return dict(sid=sid, code=code, rsrc1=r1, rsrc2=r2, ls=ls, npush=npush, llvm=llvm, scratch=scratch,
                movk=len(re.findall(r's_movk_i32 imm:-32768', dis)))
kernels = []; kidx = {}
def K(sid):
    if (MIHAWKG or VG or NONE) and isinstance(sid, int): return 0   # MihawkGen + Guard / vetores do jogo / captura: nada do Lossless (nem precisa dos arquivos dele)
    sid = SID(sid) if isinstance(sid, int) else OK(sid)
    if sid not in kidx:
        kidx[sid] = len(kernels); kernels.append(kernel_info(sid))
    return kidx[sid]

# ---- imagens (tiled SW_64KB_R_X: qualquer largura serve; tamanho em blocos de 64 KiB)
FMT_RGBA8, FMT_R8, FMT_RGBA16F, FMT_R32F = 56, 1, 71, 22
BPP = {FMT_RGBA8: 4, FMT_R8: 1, FMT_RGBA16F: 8, FMT_R32F: 4}
BLK = {1: (256, 256), 4: (128, 128), 8: (128, 64)}
images = []
def IMG(w, h, fmt=FMT_RGBA8, lin=False):
    w, h = max(1, w), max(1, h)
    bw, bh = BLK[BPP[fmt]]
    if lin: assert (w * BPP[fmt]) % 256 == 0; size = cd(w * h * BPP[fmt], 0x10000) * 0x10000   # linear (para ler no PC)
    else: size = cd(w, bw) * cd(h, bh) * 0x10000
    off = sum(im['size'] for im in images)
    images.append(dict(off=off, w=w, h=h, fmt=fmt, size=size, sw=0 if lin else 27)); return len(images) - 1
GAME_PREV, GAME_CUR, GAME_GEN = -1, -2, -3
NULL = IMG(1, 1)                       # imagem preta 1x1 (no lugar das entradas que faltam)
OVX, OVY, OVW_, OVH_ = 48, 48, 273, 112                       # caixa do contador
MNX, MNY, MNW_, MNH_ = (W - 1472) // 2, (H - 1088) // 2, 1472, 1088   # caixa do menu
if GUARD: MNX, MNY, MNW_, MNH_ = O(2570), O(340), O(1200), O(1464)   # menu bonito: canto direito (igual ao ovmenu.comp e ao menu_draw.h; 1440p: 2/3)
SAVE_OV, SAVE_MN = IMG(OVW_, OVH_), IMG(MNW_, MNH_)            # pixels limpos embaixo deles
# constantes (buffer uniforme, 48 bytes cada): indice -> (timestamp, first_iter, first_iter_s)
CONSTS = [(0.0, 0, 0), (0.5, 0, 0), (0.5, 1, 0), (0.5, 0, 1)]
def CB(ts=0.0, fi=0, fis=0): return ('U', -100 - CONSTS.index((ts, fi, fis)))
# samplers: 0 = borda preta, 1 = borda branca, 2 = borda (clamp to edge)
SAMP, SAMP_WHITE, SAMP_EDGE = ('P', 0), ('P', 1), ('P', 2)
T = lambda img: ('T', img)
S = lambda img: ('I', img)

# ---- recursos do encadeamento (lsfg_chain.cpp)
flow_w, flow_h = max(1, int(W * FLOW_SCALE)), max(1, int(H * FLOW_SCALE))
MIPS = 7
mip = [IMG(flow_w >> i, flow_h >> i, FMT_R8) for i in range(MIPS)]
half = lambda e: ((e[0] + 1) >> 1, (e[1] + 1) >> 1)
alpha = []
for i in range(MIPS):
    e1 = half((flow_w >> i, flow_h >> i)); e2 = half(e1)
    a = dict(input=mip[i], e1=e1, e2=e2, temp1=[IMG(*e1) for _ in range(C // 2)], temp2=[IMG(*e1) for _ in range(C // 2)],
             temp3=[IMG(*e2) for _ in range(C)], out=[[IMG(*e2) for _ in range(C)] for _ in range(3)])
    alpha.append(a)
be = alpha[0]['e2']
beta = dict(e=be, temp1=[IMG(*be), IMG(*be)], temp2=[IMG(*be), IMG(*be)],
            out=[IMG(be[0] >> i, be[1] >> i, FMT_R8) for i in range(6)])
gamma, delta = [], []
for i in range(MIPS):
    level = MIPS - 1 - i
    e = alpha[level]['e2']
    gamma.append(dict(level=level, e=e, temp1=[IMG(*e) for _ in range(max(3, C))], temp2=[IMG(*e) for _ in range(C)], out=IMG(e[0], e[1], FMT_RGBA16F)))
    if i >= 4:
        delta.append(dict(level=level, e=e, temp1=[IMG(*e) for _ in range(max(3, C))], temp2=[IMG(*e) for _ in range(C)],
                          out1=IMG(e[0], e[1], FMT_RGBA16F), out2=IMG(e[0], e[1], FMT_RGBA16F)))

# ---- passes. mode: 2 = sempre (ao vivo); 5 + h = so na variante de historico h; 4 = lista "so o jogo"
passes = []
def P(sid, gx, gy, binds, mode=2):
    if (MIHAWKG or VG or NONE) and isinstance(sid, int): return   # passes do Lossless
    passes.append(dict(k=K(sid), gx=gx, gy=gy, binds=binds, mode=mode))
g = lambda n, s: (n + (1 << s) - 1) >> s

# DispatchShared: mipmaps (entrada = quadro atual do jogo)
P(255, g(flow_w, 6), g(flow_h, 6), [CB(), SAMP, T(GAME_CUR)] + [S(m) for m in mip])
# alpha: estagio a estagio, todos os niveis
for st in range(4):
    for a in alpha:
        if st == 0: P(290, g(a['e1'][0], 3), g(a['e1'][1], 3), [SAMP, T(a['input'])] + [S(x) for x in a['temp1']])
        elif st == 1: P(291, g(a['e1'][0], 3), g(a['e1'][1], 3), [SAMP] + [T(x) for x in a['temp1']] + [S(x) for x in a['temp2']])
        elif st == 2: P(292, g(a['e2'][0], 3), g(a['e2'][1], 3), [SAMP] + [T(x) for x in a['temp2']] + [S(x) for x in a['temp3']])
        else:
            for h in range(3):
                P(293, g(a['e2'][0], 3), g(a['e2'][1], 3), [SAMP] + [T(x) for x in a['temp3']] + [S(x) for x in a['out'][h]], 5 + h)
# beta
ins = alpha[0]['out']
bx, by = g(be[0], 3), g(be[1], 3)
for h in range(3):
    P(298, bx, by, [SAMP_WHITE] + [T(x) for x in ins[(h + 1) % 3]] + [T(x) for x in ins[(h + 2) % 3]] + [T(x) for x in ins[h]] +
      [S(x) for x in beta['temp1']], 5 + h)
P(299, bx, by, [SAMP] + [T(x) for x in beta['temp1']] + [S(x) for x in beta['temp2']])
P(300, bx, by, [SAMP] + [T(x) for x in beta['temp2']] + [S(x) for x in beta['temp1']])
P(301, bx, by, [SAMP] + [T(x) for x in beta['temp1']] + [S(x) for x in beta['temp2']])
P(302, g(be[0], 5), g(be[1], 5), [CB(0.5), SAMP] + [T(x) for x in beta['temp2']] + [S(x) for x in beta['out']])

# DispatchGeneration (1 quadro gerado: slot 0, timestamp 0.5)
TS = 0.5
for i, G in enumerate(gamma):
    lv = G['level']; ins = alpha[lv]['out']; flow = beta['out'][min(lv, 5)]
    prev = gamma[i - 1]['out'] if i else NULL
    gx, gy = g(G['e'][0], 3), g(G['e'][1], 3)
    cb = CB(TS, 1 if i == 0 else 0, 0)
    for h in range(3):
        P(280, gx, gy, [cb, SAMP_WHITE, SAMP_EDGE] + [T(x) for x in ins[(h + 2) % 3]] + [T(x) for x in ins[h]] + [T(prev)] +
          [S(x) for x in G['temp1'][:3]], 5 + h)
    P(282, gx, gy, [SAMP] + [T(x) for x in G['temp1'][:3]] + [S(x) for x in G['temp2']])
    P(283, gx, gy, [SAMP] + [T(x) for x in G['temp2']] + [S(x) for x in G['temp1'][:C]])
    P(284, gx, gy, [SAMP] + [T(x) for x in G['temp1'][:C]] + [S(x) for x in G['temp2']])
    P(285, gx, gy, [cb, SAMP, SAMP_EDGE] + [T(x) for x in G['temp2']] + [T(prev), T(flow), S(G['out'])])
    if i < 4: continue
    di = i - 4; D = delta[di]
    flow = beta['out'][lv]
    pg = gamma[i - 1]['out'] if di else NULL
    p1 = delta[di - 1]['out1'] if di else NULL
    p2 = delta[di - 1]['out2'] if di else NULL
    cbd = CB(TS, 0, 1 if di == 0 else 0)
    for h in range(3):
        P(280, gx, gy, [cbd, SAMP_WHITE, SAMP_EDGE] + [T(x) for x in ins[(h + 2) % 3]] + [T(x) for x in ins[h]] + [T(pg)] +
          [S(x) for x in D['temp1'][:3]], 5 + h)
    P(286, gx, gy, [SAMP] + [T(x) for x in D['temp1'][:3]] + [S(x) for x in D['temp2']])
    P(287, gx, gy, [SAMP] + [T(x) for x in D['temp2']] + [S(x) for x in D['temp1'][:C]])
    P(288, gx, gy, [SAMP] + [T(x) for x in D['temp1'][:C]] + [S(x) for x in D['temp2']])
    P(289, gx, gy, [cbd, SAMP, SAMP_EDGE] + [T(x) for x in D['temp2']] + [T(pg), T(flow), S(D['out1'])])
    for h in range(3):
        P(281, gx, gy, [cbd, SAMP_WHITE, SAMP_EDGE] + [T(x) for x in ins[(h + 2) % 3]] + [T(x) for x in ins[h]] + [T(pg), T(p1)] + [S(x) for x in D['temp2'][:C // 2]], 5 + h)
    P(294, gx, gy, [SAMP] + [T(x) for x in D['temp2'][:C // 2]] + [S(x) for x in D['temp1'][:C // 2]])
    P(295, gx, gy, [SAMP] + [T(x) for x in D['temp1'][:C // 2]] + [S(x) for x in D['temp2'][:C // 2]])
    P(296, gx, gy, [SAMP] + [T(x) for x in D['temp2'][:C // 2]] + [S(x) for x in D['temp1'][:C // 2]])
    P(297, gx, gy, [cbd, SAMP, SAMP_EDGE] + [T(x) for x in D['temp1'][:C // 2]] + [T(p2), S(D['out2'])])
# o 'anterior' (quadro real que ja foi para a tela com contador/menu) volta a ficar limpo so para o generate
PB = lambda sx, sy, dx, dy, w, h, src, dst, mode=2: passes.append(dict(k=K('boxcopy'), gx=cd(w, 8), gy=cd(h, 8), binds=[S(src), S(dst)], mode=mode, push=[sx, sy, dx, dy, w, h]))
PB(0, 0, OVX, OVY, OVW_, OVH_, SAVE_OV, GAME_PREV); PB(0, 0, MNX, MNY, MNW_, MNH_, SAVE_MN, GAME_PREV)
# generate: anterior, atual, movimento, detalhes -> 3o buffer de tela
P(256, g(W, 4), g(H, 4), [CB(TS), SAMP, SAMP_EDGE, T(GAME_PREV), T(GAME_CUR), T(gamma[-1]['out']), T(delta[-1]['out1']), T(delta[-1]['out2']), S(GAME_GEN)])
CAPW, CAPH = 1600, 1000
CAPX, CAPY = (W - CAPW) // 2, (H - CAPH) // 2
CAP = []
if CAPTURE:   # recorte do centro, resolucao cheia: anterior (limpo), atual (limpo) e gerado (sem contador)
    CAP = [IMG(CAPW, CAPH, lin=True) for _ in range(3)]
    for src, dst in zip((GAME_PREV, GAME_CUR, GAME_GEN), CAP):   # quadros inteiros, 4K -> 1600x900
        passes.append(dict(k=K('down4k'), gx=cd(1600, 8), gy=cd(900, 8), binds=[S(src), S(dst)], mode=2, cap=1))
    # texturas do proprio jogo (achadas na hora pelo injetor): -20 vetores de movimento, -21 profundidade; bits crus
    for ref, kern in ((-20, 'rawmv'), (-21, 'rawdp')):   # lidas pela unidade de textura, com o descritor do proprio jogo (compressao)
        CAP.append(IMG(CAPW, CAPH, lin=True))
        passes.append(dict(k=K(kern), gx=cd(CAPW, 8), gy=cd(CAPH, 8), binds=[T(ref), S(CAP[-1])], mode=2, push=[2560, 1440], cap=1))

if NONE:   # sem LSFG: o 3o buffer recebe uma copia do atual; captura em resolucao cheia dos buffers do jogo
    passes.clear(); del images[3:]; CAP = []
    PB(0, 0, OVX, OVY, OVW_, OVH_, SAVE_OV, GAME_PREV); PB(0, 0, MNX, MNY, MNW_, MNH_, SAVE_MN, GAME_PREV)
    PB(0, 0, 0, 0, W, H, GAME_CUR, GAME_GEN)
    EW, EH = (2560, 1440) if OUT1440 else (2304, 1296)    # buffers de vetores/profundidade do jogo (res 60%; 1440p: up to its stock 2560x1440)
    CAP = [IMG(1600, 1000, lin=True), IMG(1600, 1000, lin=True), IMG(EW, EH, lin=True), IMG(EW, EH, lin=True), IMG(EW, EH, lin=True)]
    PREVD = IMG(EW, EH, lin=True)                         # profundidade do quadro anterior (copiada todo quadro)
    for src, dst in zip((GAME_PREV, GAME_CUR), CAP):
        passes.append(dict(k=K('down4k'), gx=cd(1600, 8), gy=cd(900, 8), binds=[S(src), S(dst)], mode=2, cap=1))
    passes.append(dict(k=K('rawmvf'), gx=cd(EW, 8), gy=cd(EH, 8), binds=[T(-20), S(CAP[2])], mode=2, push=[EW, EH], cap=1))
    passes.append(dict(k=K('rawdpf'), gx=cd(EW, 8), gy=cd(EH, 8), binds=[T(-21), S(CAP[3])], mode=2, push=[EW, EH], cap=1))
    PB(0, 0, 0, 0, EW, EH, PREVD, CAP[4]); passes[-1]['cap'] = 1
    passes.append(dict(k=K('rawdpf'), gx=cd(EW, 8), gy=cd(EH, 8), binds=[T(-21), S(PREVD)], mode=2, push=[EW, EH]))
    CAPW, CAPH = 1600, 1000
if VG:     # frame gen com os vetores e a profundidade do jogo (-20, -21: descritores do proprio jogo)
    passes.clear(); del images[3:]; CAP = []
    MW, MH = 2624, 1452                                    # maior textura do jogo prevista (res 67%)
    KEY, IDXA, IDXB = IMG(MW, MH, FMT_R32F, lin=True), IMG(MW, MH, FMT_R32F, lin=True), IMG(MW, MH, FMT_R32F, lin=True)
    EXTB = IMG(64, 1, FMT_R32F, lin=True)
    PREVD = IMG(MW, MH, FMT_R32F)                         # profundidade do quadro anterior
    EWH = [0xEEEE0001, 0xEEEE0002]                          # trocados na hora pelo tamanho da textura do jogo
    Bf = lambda i: ('B', i)
    def V(name, binds, w=MW, h=MH):
        passes.append(dict(k=K(name), gx=cd(w, 8), gy=cd(h, 8), binds=binds, mode=2, push=list(EWH)))
    PB(0, 0, OVX, OVY, OVW_, OVH_, SAVE_OV, GAME_PREV); PB(0, 0, MNX, MNY, MNW_, MNH_, SAVE_MN, GAME_PREV)
    V('vg_clear', [Bf(KEY), Bf(IDXA), Bf(EXTB)])
    V('vg_ext', [T(-20), T(-21), T(PREVD), T(-26), Bf(EXTB)])   # -26: a outra candidata a profundidade
    V('vg_splat1', [T(-20), T(-21), Bf(KEY), Bf(EXTB)])
    V('vg_splat2', [T(-20), T(-21), Bf(KEY), Bf(IDXA), Bf(EXTB)])
    a, b = IDXA, IDXB
    V('vg_fill_fg', [T(-21), Bf(a), Bf(b), Bf(EXTB)]); a, b = b, a       # buracos pequenos dentro da silhueta (cabelo)
    for st in (32, 16, 8, 4, 2, 1):
        V('vg_fill_%d' % st, [T(-21), Bf(a), Bf(b), Bf(EXTB)]); a, b = b, a
    PB(0, 0, 0, 0, W, H, GAME_CUR, GAME_GEN); passes[-1]['mode'] = 8      # etapa 1 (teste): o gerado e uma copia do atual
    V('vg_compose', [SAMP_EDGE, T(GAME_PREV), T(GAME_CUR), T(-20), T(-21), T(PREVD), T(-22), Bf(a), Bf(EXTB), S(GAME_GEN)], W, H)
    passes[-1]['mode'] = 9                                                  # etapa 2: a montagem de verdade
    CAP = []                                                                # captura (diagnostico), 960x540
    for ref in (GAME_PREV, GAME_CUR, GAME_GEN, -22, -23, -24, -25):                                       # candidatas a cena sem HUD (texturas 4K do jogo)
        CAP.append(IMG(960, 540, lin=True))
        passes.append(dict(k=K('rawcol'), gx=cd(960, 8), gy=cd(540, 8), binds=[T(ref), S(CAP[-1])], mode=2, push=[3840, 2160], cap=1))
    CAPW, CAPH = 1600, 1000
    VG_TAIL = lambda: V('vg_savedp', [T(-21), S(PREVD)])
WINIT = None
if MIHAWKG:   # o MihawkGen (rede neural de fluxo, fg/mihawk/mkpipe.py) gera o quadro no lugar do Lossless
    import runpy
    mp = runpy.run_path(os.path.join(MIHAWK, 'mkpipe.py'))
    passes.clear(); del images[3:]; CAP = []; kernels.clear(); kidx.clear()   # sem nenhum kernel do Lossless
    wts = bytes(mp['weights'])
    WIMG = len(images); images.append(dict(off=sum(im['size'] for im in images), w=len(wts) // 4, h=1, fmt=FMT_R32F, size=cd(len(wts), 0x10000) * 0x10000, sw=0))
    WINIT = (WIMG, wts)
    imap = {}
    def MI(i):                                            # imagem do MihawkGen -> nossa (linear, com camadas)
        if i < 0: return i
        if i not in imap:
            im = mp['images'][i]
            imap[i] = len(images)
            images.append(dict(off=sum(x['size'] for x in images), w=im['w'], h=im['h'], fmt=im['fmt'] | (im['layers'] << 16) if im['layers'] > 1 else im['fmt'],
                               size=cd(im['size'], 0x10000) * 0x10000, sw=0))
        return imap[i]
    PB(0, 0, OVX, OVY, OVW_, OVH_, SAVE_OV, GAME_PREV); PB(0, 0, MNX, MNY, MNW_, MNH_, SAVE_MN, GAME_PREV)   # anterior limpo
    for q in mp['passes']:
        if q['mode'] != 0: continue                       # so o nucleo (contador/menu/captura sao os nossos)
        mk = mp['kernels'][q['k']]; name = mk['name']
        EXTRA.setdefault(name, (len(q['push']), None)); MH_NZ[name] = mk['nz']
        assert EXTRA[name][0] == len(q['push']) <= 8, name
        binds = [('B', WIMG) if (t == 'B' and i == -10) else (t, MI(i)) for t, i in q['binds']]
        XPUSH[len(passes)] = list(q['push'])
        if name.startswith('rcas'): XPUSH[len(passes)] = [struct.unpack('<I', struct.pack('<f', 2.0 ** -0.35))[0]]   # mais nitidez: o gerado saia ~10% mais macio que o real (gravacao)
        passes.append(dict(k=K(name), gx=q['gx'], gy=q['gy'], binds=binds, mode=2, cap=2))
if HYB:    # depois do generate do Lossless: so as bordas de profundidade sao refeitas com os vetores do jogo
    MW, MH = 2304, 1296                                    # res 60% (o injetor confere o tamanho da textura do jogo)
    # 1440p swapchain: the game's stock 2/3 scene is 2560x1440 (boot3 saida=1440 keeps the scale at 2/3 or below); the
    # 8x8-block mask grid follows (vg/common.glsl MTW/MTH and its plane offsets, up to 1000000 floats)
    MTW, MTH, MSKH = 288, 162, 832
    if OUT1440: MW, MH, MTW, MTH, MSKH = 2560, 1440, 320, 180, 977
    EXTB = IMG(64, 1, FMT_R32F, lin=True)
    PREVD = IMG(MW, MH, FMT_R32F)
    EWH = [0xEEEE0001, 0xEEEE0002]
    Bf = lambda i: ('B', i)
    def V(name, binds, w=MW, h=MH):
        passes.append(dict(k=K(name), gx=cd(w, 8), gy=cd(h, 8), binds=binds, mode=2, push=list(EWH)))
    if False:     # (vg_pers fora do pipe: trocar o fundo pelo vetor quebrava as sombras) MIHAWKGEN + PERSONAGEM (30/11): o gerador puro + um passe so na personagem; sem projecao, sem Guard
        DUM = IMG(MW, 8, FMT_R32F, lin=True)               # o vg_clear so zera as medidas (as 8 primeiras linhas dele)
        V('vg_clear', [Bf(DUM), Bf(DUM), Bf(EXTB)], 8, 1)
        V('vg_ext', [T(-20), T(-21), T(PREVD), T(-26), Bf(EXTB)])   # -26: a outra candidata a profundidade
        V('vg_pers', [SAMP_EDGE, T(GAME_PREV), T(GAME_CUR), T(-20), T(-21), T(PREVD), T(-22), Bf(EXTB), S(GAME_GEN)], W, H)
    else:
        # SEM PROJECAO (30/11): o Guard acha sozinho a origem do pixel; saem vg_splat1/2 e os 7 vg_fill
        DUM = IMG(MW, 8, FMT_R32F, lin=True)               # o vg_clear so zera as medidas (as 8 primeiras linhas dele)
        V('vg_clear', [Bf(DUM), Bf(DUM), Bf(EXTB)], 8, 1)
        V('vg_ext', [T(-20), T(-21), T(PREVD), T(-26), Bf(EXTB)])   # -26: a outra candidata a profundidade
        b = IMG(1024, MSKH, FMT_R32F, lin=True)            # mascara em blocos de 8x8 (288x162): resumo, horizontal, vertical
        V('vg_maska', [SAMP_EDGE, T(-20), T(-21), T(-22), Bf(EXTB), Bf(b)], MTW, MTH)
        V('vg_maskb', [Bf(b)], MTW, MTH)
        V('vg_maskc', [Bf(b)], MTW, MTH)
        V('vg_guard', [SAMP_EDGE, T(GAME_PREV), T(GAME_CUR), T(-20), T(-21), T(PREVD), T(-22), Bf(b), Bf(EXTB), S(GAME_GEN), ('B', -11)], W, H)   # -11: buffer do menu (chaves na palavra 12)
        V('vg_blur', [T(-20), T(-22), Bf(EXTB), ('B', -11), S(GAME_GEN), T(-21)], W, H)   # motion blur no gerado (liga pelos bits 8-9 da palavra 12)
    VG_TAIL = lambda: V('vg_savedp', [T(-21), S(PREVD)])
    # gravacao (diagnostico), 640x360 cada, memoria propria (o que ficasse no espaco reusado seria sobrescrito no quadro
    # seguinte, antes da copia): anterior, atual e gerado inteiros (reduzidos 6x) + gerado em resolucao cheia no carro
    CAP = []
    REC = ((GAME_PREV, 0, 0, 6, 0), (GAME_CUR, 0, 0, 6, 0), (GAME_GEN, 0, 0, 6, 0), (GAME_GEN, 1600, 1300, 1, 0))
    if MIHAWKG: REC = ((GAME_GEN, 0, 0, 6, 0), (GAME_GEN, 0, 1440, 2, 0), (GAME_CUR, 0, 1440, 2, 0), (GAME_PREV, 0, 1440, 2, 0))   # 4 capturas, como no publicado (memoria: o pipe tem que ficar em 94 MB)   # + centro da tela em resolucao cheia (a personagem)
    if MIHAWKG: REC += ((-21, 0, 0, 4, 2), (-20, 0, 0, 4, 1))   # (30/11) sem a projecao sobrou memoria: profundidade e vetores tambem no MihawkGen
    if not MIHAWKG: REC += ((-21, 0, 0, 4, 2), (-20, 0, 0, 4, 1))       # profundidade e vetores do jogo (so no Lossless + Guard: memoria)
    # (30/11) capturas iguais nos dois modos com Guard: gerado inteiro + recorte de BAIXO/CENTRO da tela (a legenda), reduzido 2x:
    # gerado, atual, anterior e a camada do HUD (alfa no vermelho) + vetores
    REC = ((GAME_GEN, 0, 0, 6, 0), (GAME_GEN, 1600, 500, 1, 0), (GAME_CUR, 1600, 500, 1, 0), (GAME_GEN, 1280, 1440, 2, 0), (-22, 1280, 1440, 2, 3), (-21, 0, 0, 4, 2))   # centro (personagem) em resolucao cheia + baixo/centro (legenda)
    # 1440p: the same 6 captures (640x360 each): whole frame / 4, centre crop, bottom-centre / 2, the HUD layer, depth / 4.
    # The HUD layer whole / 4 from its top-left: at native 1440p (boot3 nativo=1) it is 2560x1440, over the whole frame
    # capture (it shows whether the injector picked the HUD layer or a scene texture of the same size); with a 4K display it
    # is 4K, this shows its top-left 2560x1440.
    if OUT1440: REC = ((GAME_GEN, 0, 0, 4, 0), (GAME_GEN, 960, 333, 1, 0), (GAME_CUR, 960, 333, 1, 0), (GAME_GEN, 640, 720, 2, 0), (-22, 0, 0, 4, 3), (-21, 0, 0, 4, 2))
    for ref, x0, y0, st, md in REC:
        CAP.append(IMG(640, 360, lin=True))
        passes.append(dict(k=K('reccol'), gx=cd(640, 8), gy=cd(360, 8), binds=[T(ref), S(CAP[-1])], mode=2, push=[x0 | (y0 << 16) | (md << 28) | (1 << 31), st], cap=1))
# contador de FPS e menu do LPZ (no quadro gerado e no real; e a lista "so o jogo" com a frame gen desligada)
OVW, OVH = 9 * 28 + 28 - 7, 2 * 49 + 28 - 14
MNW, MNH = 44 * 32 + 64, 16 * 64 + 64
UIB = ('B', -11)
OVIMG = IMG(1216, 1464, lin=True) if GUARD else None   # imagem do painel do menu (1200x1464 RGBA8), enviada pelo injetor
def MENU(target, mode=2):   # modos com Guard: menu bonito (imagem pronta do injetor); os outros: menu de texto
    if GUARD: P('ovmenu', cd(MNW_, 8), cd(MNH_, 8), [S(target), UIB, ('B', OVIMG)], mode)
    else: P('menu', cd(MNW, 8), cd(MNH, 8), [S(target), UIB], mode)
P('overlay', cd(OVW, 8), cd(OVH, 8), [S(GAME_GEN)])
MENU(GAME_GEN)
P('overlay', cd(OVW, 8), cd(OVH, 8), [S(GAME_PREV)])          # de novo no anterior (limpo antes do generate)
MENU(GAME_PREV)
if GUARD: V('vg_blur', [T(-20), T(-22), Bf(EXTB), ('B', -11), S(GAME_CUR), T(-21)], W, H)   # motion blur no real, depois de usado na geracao
PB(OVX, OVY, 0, 0, OVW_, OVH_, GAME_CUR, SAVE_OV); PB(MNX, MNY, 0, 0, MNW_, MNH_, GAME_CUR, SAVE_MN)
P('overlay', cd(OVW, 8), cd(OVH, 8), [S(GAME_CUR)])
MENU(GAME_CUR)
PB(OVX, OVY, 0, 0, OVW_, OVH_, GAME_CUR, SAVE_OV, 4); PB(MNX, MNY, 0, 0, MNW_, MNH_, GAME_CUR, SAVE_MN, 4)
P('overlay', cd(OVW, 8), cd(OVH, 8), [S(GAME_CUR)], 4)
MENU(GAME_CUR, 4)

if VG or HYB: VG_TAIL()                                           # depois de tudo: profundidade deste quadro para o proximo
# confere as ligacoes com os tipos de cada shader
TYPE = {'U': 6, 'P': 0, 'T': 2, 'I': 3, 'B': 7, 'S': 1}
for p in passes:
    sid = kernels[p['k']]['sid']
    got = [TYPE[b[0]] for b in p['binds']]
    if sid in EXTRA:
        if EXTRA[sid][1] is not None: assert got == EXTRA[sid][1], (sid, got)
        continue
    want = [{'U': 6, 'P': 0, 'T': 2, 'I': 3}[x[0]] for x in spv_info(os.path.join(HERE, 'spv', '%d.spv' % sid))[0]]
    assert got == want, (sid, got, want)

# ---- layout da memoria de GPU
code = bytearray(); koff = []; hipatch = []
for k in kernels:
    while len(code) % 256: code += b'\0'
    koff.append(len(code))
    if not k['llvm']:                         # sem disassembly com bytes: procura o s_movk_i32 sN, 0x8000 no binario
        ws = struct.unpack('<%dI' % (len(k['code']) // 4), k['code'])
        hits = [j for j, x in enumerate(ws) if (x & 0xff80ffff) == (0xb0000000 | k.get('hisent', 0x8000))]
        assert len(hits) == k['movk'], (k['sid'], hits, k['movk'])
        hipatch += [len(code) // 4 + j for j in hits]
        code += k['code']; continue
    dis = open(kpath(k['sid'], 'txt')).read().split('disasm:', 1)[1]; idx = 0
    _n0 = 1 + sum(len(_m.group(1).split()) for _m in (re.search(r';\s*([0-9a-f]{8}(?:\s+[0-9a-f]{8})*)\s*$', _l) for _l in dis.split('s_endpgm')[0].splitlines()[:-1]) if _m)
    COM_REP = _n0 * 4 != len(k['code'])
    for line in dis.splitlines():
        m = re.search(r';\s*([0-9a-f]{8}(?:\s+[0-9a-f]{8})*)\s*$', line)
        if not m:
            rp = re.search(r'\(then repeated (\d+) times\)', line)
            if rp and COM_REP: idx += lastw * int(rp.group(1))
            continue
        lastw = len(m.group(1).split())
        if re.search(r's_movk_i32 s\d+, 0x8000\b', line):
            assert (int(m.group(1).split()[0], 16) & 0xff80ffff) == 0xb0008000
            hipatch.append(len(code) // 4 + idx)
        idx += len(m.group(1).split())
        if 's_endpgm' in line: break
    assert idx * 4 == len(k['code']), (k['sid'], idx * 4, len(k['code']))
    code += k['code']
NPASS = len(passes)
TABLE_SZ = 0x400 if QUALITY else 0x300
NVAR = 3                                   # variantes de historico
L = dict(CODE=0)
L['TABLES'] = cd(len(code), 0x10000) * 0x10000
L['MARK'] = L['TABLES'] + cd(2 * NVAR * NPASS * TABLE_SZ, 0x10000) * 0x10000      # (k, h, passe)
L['CONST'] = L['MARK'] + 0x1000
L['STREAM'] = L['MARK'] + 0x10000
L['UI'] = L['STREAM'] + 8 * 0x8000          # listas: (k, h) = 6 + "so o jogo" k = 2
L['IMAGES'] = cd(L['UI'] + 4096 + 98304, 0x200000) * 0x200000
SCR_WAVE = max(k['scratch'] for k in kernels)            # bytes por wave (0 = nenhum shader transborda)
SCR_WAVES = 32 * 36 if SCR_WAVE else 0                 # PS5: 36 CUs (como o RADV: 32 waves por CU)
L['SCRATCH'] = cd(L['IMAGES'] + sum(im['size'] for im in images), 0x10000) * 0x10000
L['TOTAL'] = cd(L['SCRATCH'] + SCR_WAVES * SCR_WAVE, 0x200000) * 0x200000

consts = b''.join(struct.pack('<IIIIIIfff III', 0, 0, fi, fis, 0, 0, 1.0 / FLOW_SCALE, ts, 0.5, 0, 0, 0) for ts, fi, fis in CONSTS)
assert len(consts) == 48 * len(CONSTS)

N = NAME
with open(os.path.join(HERE, 'lsfg_pipe_%s.h' % N.lower()), 'w', newline='\n') as f:
    f.write('/* gerado por mklsfg.py - nao editar (LSFG %s, fluxo %.2f) */\n#pragma once\n#include <stdint.h>\n' % ('qualidade' if QUALITY else 'performance', FLOW_SCALE))
    f.write('#include "lsfg_types.h"\n')
    f.write('static const struct lp_kernel %s_KERNELS[] = {\n' % N + ''.join('  {%#x, %#x, %#x, %d, %d, %d, %d, %d, %d}, /* %s */\n' % ((koff[i], k['rsrc1'], k['rsrc2']) + k['ls'] + (k['npush'], k['scratch'], k.get('psbc', 0), k['sid'])) for i, k in enumerate(kernels)) + '};\n')
    f.write('static const struct lp_image %s_IMAGES[] = {\n' % N + ''.join('  {%#x, %#x, %d, %d, %d, %d},\n' % (im['off'], im['size'], im['w'], im['h'], im['fmt'], im['sw']) for im in images) + '};\n')
    rows = []
    for p in passes:
        t = ''.join(b[0] for b in p['binds']); r = [b[1] for b in p['binds']] + [0] * (16 - len(p['binds']))
        assert len(p['binds']) <= 16
        pu = (p.get('push', []) + [0] * 6)[:6]
        rows.append('  {%d, %d, %d, %d, %d, %d, "%s", {%s}, {%s}}, /* %s */' % (p['k'], p['mode'], len(p['binds']), p.get('cap', 0), p['gx'], p['gy'], t, ','.join(map(str, r)), ','.join(map(str, pu)), kernels[p['k']]['sid']))
    f.write('static const struct lp_pass %s_PASSES[] = {\n' % N + '\n'.join(rows) + '\n};\n')
    f.write('static const uint32_t %s_HIPATCH[%d] = {%s};\n' % (N, len(hipatch), ','.join(map(str, hipatch))))
    f.write('static const unsigned char %s_CONSTS[%d] = {%s};\n' % (N, len(consts), ','.join(str(x) for x in consts)))
    f.write('static const unsigned char %s_CODE[%d] = {%s};\n' % (N, len(code), ','.join(str(x) for x in code)))
    if WINIT:
        f.write('static const uint32_t %s_XPUSH[%d] = {%s};\n' % (N, len(passes) * 8, ','.join('%#x' % x for i in range(len(passes)) for x in (XPUSH.get(i, []) + [0] * 8)[:8])))
        f.write('static const unsigned char %s_INIT[%d] = {%s};\n' % (N, len(WINIT[1]), ','.join(str(x) for x in WINIT[1])))
    f.write('static const struct lp_pipe %s = {\n' % N)
    f.write('  %s_KERNELS, %s_IMAGES, %s_PASSES, %s_HIPATCH, %s_CONSTS, %s_CODE,\n' % ((N,) * 6))
    f.write('  %d, %d, %d, %d, %d, %d,\n' % (len(kernels), len(images), NPASS, len(hipatch), len(consts), len(code)))
    f.write('  %#x, %#x, %#x, %#x, %#x, %#x, %#x,\n' % (L['TABLES'], L['MARK'], L['CONST'], L['STREAM'], L['UI'], L['IMAGES'], L['TOTAL']))
    f.write('  %d, %d, %d, %d, %d, %d,\n' % (flow_w, flow_h, NULL, NVAR, TABLE_SZ, int(round(FLOW_SCALE * 100))))
    f.write('  %#x, %d, %d, %d,\n' % (L['SCRATCH'], SCR_WAVES, SCR_WAVE, 1 if QUALITY else 0))
    f.write('  {%s}, %d, %d, %d, %d, %d' % (','.join(str(c) for c in (CAP + [0] * 8)[:8]), CAPW if CAP else 0, CAPH if CAP else 0, CAPX, CAPY, 1 if (VG or NONE or HYB) else 0))
    if WINIT: f.write(',\n  %s_XPUSH, %s_INIT, %d, %d' % (N, N, len(WINIT[1]), WINIT[0]))
    f.write('\n};\n')
if os.environ.get('LSFG_PACK', '0') == '1':   # pacote binario do pipe (o elf publico carrega de /data/lpz/lossless.pack)
    assert not WINIT, 'pacote: so pipes sem dados iniciais (Lossless)'
    def al4(b): return b + b'\0' * (-len(b) % 4)
    head = struct.pack('<8sII', b'LPZPACK1', 2, 0)
    head += struct.pack('<6I', len(kernels), len(images), NPASS, len(hipatch), len(consts), len(code))
    head += struct.pack('<7Q', L['TABLES'], L['MARK'], L['CONST'], L['STREAM'], L['UI'], L['IMAGES'], L['TOTAL'])
    head += struct.pack('<6i', flow_w, flow_h, NULL, NVAR, TABLE_SZ, int(round(FLOW_SCALE * 100)))
    head += struct.pack('<Q4I', L['SCRATCH'], SCR_WAVES, SCR_WAVE, 1 if QUALITY else 0, 0)
    head += struct.pack('<8i', *((CAP + [0] * 8)[:8])) + struct.pack('<6i', CAPW if CAP else 0, CAPH if CAP else 0, CAPX, CAPY, 1 if (VG or NONE or HYB) else 0, 0)
    body = b''.join(struct.pack('<9I', koff[i], k['rsrc1'], k['rsrc2'], k['ls'][0], k['ls'][1], k['ls'][2], k['npush'], k['scratch'], k.get('psbc', 0)) for i, k in enumerate(kernels))
    body += b''.join(struct.pack('<6I', im['off'], im['size'], im['w'], im['h'], im['fmt'], im['sw']) for im in images)
    for p in passes:
        t = ''.join(b[0] for b in p['binds']).encode(); r = [b[1] for b in p['binds']] + [0] * (16 - len(p['binds'])); pu = (p.get('push', []) + [0] * 6)[:6]
        body += struct.pack('<4B2H16s16h6I', p['k'], p['mode'], len(p['binds']), p.get('cap', 0), p['gx'], p['gy'], t, *r, *[x & 0xffffffff for x in pu])
    body += b''.join(struct.pack('<I', x) for x in hipatch)
    body = al4(body) + al4(bytes(consts)) + al4(bytes(code))
    with open(os.path.join(HERE, 'lsfg_pipe_%s.pack' % N.lower()), 'wb') as pf: pf.write(head + body)
    print('pacote: %d bytes (cabecalho %d)' % (len(head) + len(body), len(head)))
img_total = sum(im['size'] for im in images)
print('kernels', len(kernels), 'codigo', len(code), 'imagens', len(images), '%.1f MiB' % (img_total / 2 ** 20), 'passes', NPASS,
      'por quadro', sum(1 for p in passes if p['mode'] in (2, 5)), 'consts', len(CONSTS))
print('fluxo %dx%d' % (flow_w, flow_h), 'layout', {k: hex(v) for k, v in L.items()}, '-> %.1f MiB' % (L['TOTAL'] / 2 ** 20))
