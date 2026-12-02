/* Menoli - menu de configuracao da frame gen (logica no injetor; desenho no menu.comp).
 * O injetor le o controle (gancho no scePadReadState do jogo), cuida das combinacoes de 3 botoes,
 * monta o texto do menu em mh_state.ui e grava as escolhas em /data/lpz/config.txt.
 * Incluido em main.c (usa kernel_proc_copyin/out, MH_STATE_ADDR e a struct mh_state). */
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* botoes do scePadReadState */
#define BT_UP 0x10u
#define BT_RIGHT 0x20u
#define BT_DOWN 0x40u
#define BT_LEFT 0x80u
#define BT_L1 0x400u
#define BT_R1 0x800u
#define BT_TRI 0x1000u
#define BT_CIRCLE 0x2000u
#define BT_CROSS 0x4000u
#define BT_SQUARE 0x8000u
#define BT_OPTIONS 0x8u
#define BT_TOUCH 0x100000u

struct combo { uint32_t mask; const char *name; };
static const struct combo COMBOS[] = {
  {BT_L1 | BT_R1 | BT_RIGHT, "L1+R1+Right"},
  {BT_L1 | BT_R1 | BT_LEFT, "L1+R1+Left"},
  {BT_L1 | BT_R1 | BT_UP, "L1+R1+Up"},
  {BT_L1 | BT_R1 | BT_DOWN, "L1+R1+Down"},
  {BT_L1 | BT_R1 | BT_SQUARE, "L1+R1+Square"},
  {BT_L1 | BT_R1 | BT_TOUCH, "L1+R1+Touchpad"},
  {BT_L1 | BT_R1 | BT_OPTIONS, "L1+R1+Options"},
};
#define NCOMBOS ((int)(sizeof COMBOS / sizeof COMBOS[0]))

static const char *SHARP_NAME[] = {"Off", "1 (soft)", "2", "3", "4 (default)", "5", "6 (strong)"};
static const float SHARP_VAL[] = {-1.0f, 2.0f, 1.5f, 1.1f, 0.7f, 0.45f, 0.2f};   /* RCAS: escala = 2^-valor */
#define NSHARP 7
static const int RES_VAL[] = {50, 55, 60, 65, 67};
#define NRES 5

struct settings {
  int fg, modo, res, sharp, fila, fps, c_menu, c_fg, fluxo, preset, gfx, fx, blur;   /* fx: chaves do Guard (1 legenda, 2 borda, 4 textos, 16 zona do carro sem conferencia, 32 sem conferencia geral) */   /* res, sharp, c_menu, c_fg, fluxo: indices; gfx: 0 Performance, 1 Native */
};
#ifdef DEFAULT_MGV   /* builds that start on the "Sharp" preset (Guard vectors first) */
static struct settings g_set = {1, 7, 2, 4, 2, 0, 0, 1, 0, 3, 0, 67, 0};
#else
static struct settings g_set = {1, 7, 2, 4, 2, 0, 0, 1, 0, 1, 0, 49, 0};   /* (30/11) padrao: MihawkGen, preset Performance (gerador + personagem + legenda), fila 2, sem FPS na tela */
#endif
static const int FLUXO_PCT[] = {50, 65, 75};
static const char *const MODO_CFG[] = {"mihawk", "lossless", "qualidade", "vetores", "captura", "hibrido", "guard", "mihawkguard"};
static const char *const MODO_NAME[] = {"MihawkGen (no Guard)", "Lossless", "Lossless Quality", "Game vectors", "Capture (test)", "Lossless + vectors", "Lossless + Guard", "MihawkGen + Guard"};
/* ordem no menu (Qualidade e Captura so pelo config) */
static const int MODO_CICLO[] = {6, 7, 1, 0};
#define NCICLO 4
#define NMODO 4   /* o 5o (captura) so pelo config */
#define NFLUXO 3
/* PRESETS: o que a maioria precisa escolher. Mudar algo nas avancadas vira "Personalizado". */
struct preset { const char *name, *d1, *d2; int fx, blur; };
/* O preset so escolhe as correcoes de imagem (chaves do Guard, fx) e o motion blur; o gerador e escolhido a parte. */
static const struct preset PRESETS[] = {
  {"Balanced",    "Best image: all fixes + motion blur.",  "Heavier. Needs SDR.",             23, 2},
  {"Performance", "Lightest: character + subtitle fix.",      "Recommended for most players.",   49, 0},
  {"Custom",      "Changed by hand in the config file.",   "",                                -1, 0},
  /* fx 64 = Guard "vectors first": the game's motion vectors are used wherever the point they describe looks the same in
   * both real frames (the world under a moving camera, signs, road lines at night); elsewhere the Guard checks as usual.
   * Appended after Custom so the saved preset numbers stay the same */
  {"Sharp",       "Game vectors wherever they check out.",  "Sharpest motion, a bit heavier. SDR.", 67, 0},
};
#define NPRESET 4
#define PRESET_CUSTOM 2
#define PRESET_PADRAO 1   /* Performance */
#ifdef NO_LSFG
static int g_has_lsfg = 0;   /* versao de distribuicao: Lossless so com o pacote do jogador (/data/lpz/lossless.pack) */
#else
static int g_has_lsfg = 1;   /* Lossless disponivel (shaders do Lossless.dll do jogador) */
#endif
static void preset_apply(int i) { if (i != PRESET_CUSTOM) { g_set.fx = PRESETS[i].fx; g_set.blur = PRESETS[i].blur; } g_set.preset = i; }
/* O Lossless pode ser escolhido? Hoje: a build traz os shaders do Lossless. (E aqui que entra a conferencia do
 * Lossless.dll do proprio jogador quando o carregamento pelo DLL existir.) */
static char g_pack_msg[96] = "built in";   /* resultado da carga do pacote (vai para o log) */
static int lossless_ready(void) { return g_has_lsfg; }
static int preset_guess(void) {   /* config antigo, sem preset: acha o que bate */
  for (int i = 0; i < NPRESET; i++) if (i != PRESET_CUSTOM && PRESETS[i].fx == g_set.fx) return i;
  return PRESET_CUSTOM;
}
static int g_res_boot = 2, g_gfx_boot;                             /* resolucao com que o jogo abriu */
static int g_vg_stage = 2;   /* vetores do jogo: 1 = so medir/projetar/preencher (gerado = copia do atual), 2 = completo */
static int g_vg_hold = 0;    /* vetores do jogo: frame gen segurada ate achar as texturas definitivas */
#ifdef WITH_CAP
static const int g_has_cap = 1;  /* "Capture (test)" compiled in (config only: modo=captura): colour, vectors, depth for the PC bench */
#else
static const int g_has_cap = 0;
#endif
#ifdef DEV_AUTOCAP
static int g_auto_cap = 1;     /* dev build: automatic capture once per session ("captura_auto=0" turns it off) */
#else
static int g_auto_cap = 0;     /* "captura_auto=1": automatic capture once per session (builds with WITH_CAP only) */
#endif
static int g_dev_phase, g_dev_modo;   /* automatic capture: 0 waiting, 1 capturing, 2 done; mode to go back to */
static int g_cap_key;            /* DEV_CAPKEY: L1+R1+Up held 400 ms asks for the capture burst (1 asked, 2 started) */
static int g_ib = 0;  /* desligado: no PS5 o INDIRECT_BUFFER vindo da lista do jogo travou a abertura */                                   /* lista por INDIRECT_BUFFER (lista_ib=0 desliga) */
static int g_hdr_opt = 1, g_hdr_boot = 1;   /* "hdr=1": frame gen tambem com o jogo em HDR (experimental; o boot3 le ao abrir o jogo) */
static int g_vig_boot = 1;   /* o que valia quando o jogo abriu (o boot3 aplica na abertura) */
static int g_hdr_guard = 1, g_no_vig = 1;   /* em HDR fica o gerador puro (30/11: a textura de vetores do jogo chega com LIXO em HDR; "hdr_guard=1" so para teste); "no_vignette=0": vignette do jogo (o boot3 le) */
static int g_hdr_now = 0;                   /* o jogo esta em HDR nesta sessao (o injetor preenche) */
static int g_modo_saved = 0, g_fluxo_saved = 0;        /* modo/fluxo gravados: so depois de 10 s rodando sem problema */
/* 1440p output (boot3 reads them at game start; the injector only keeps them in the file and follows res_1440):
 * saida=1440 (default 0: the game's 4K), res_1440 = scene scale at 1440p in % of the 4K setup (50..66; 67 or absent =
 * the game's stock 2/3, never above), saida_cb=0 leaves the render-size callback stock. -1 = not in the file */
#ifdef LPZ_NATIVO
/* (native build) nativo=1 also patches the video-out mode table (native 1440p: the game sees a 1440p display); res_1440
 * then = % of the 2560x1440 output (50..100, default 100); saida_cb default: stock with nativo. saida=0 is kept in the file
 * too (the test builds default to saida=1440: dropping it would turn 1440p back on at the next start) */
static int g_saida = -1, g_nativo = -1, g_res1440 = -1, g_saida_cb = -1;
static int g_res_native;   /* the injector found native 1440p: the Render resolution item also offers 67% (= full 2560x1440) */
static int g_rb_hold;      /* tables/lists being rebuilt or a rebuild failed: frame gen paused until a complete one */
static int res_native_of(int pct) { int p = pct * 3 / 2; return p > 100 ? 100 : p; }   /* same render size as pct% of 4K */
/* native scale boot3 used: res_1440 from the config, else the Render resolution the game started with, x 1.5 */
static int res1440n_pct(void) { return g_res1440 >= 50 && g_res1440 <= 100 ? g_res1440 : res_native_of(RES_VAL[g_res_boot]); }
#else
static int g_saida = 0, g_res1440 = -1, g_saida_cb = -1;
#endif
static int res1440_pct(void) { return g_res1440 >= 50 && g_res1440 < 67 ? g_res1440 : 67; }   /* 67 = stock 2/3 (no patch) */

#define CFG_PATH "/data/lpz/config.txt"

static int cfg_int(const char *l, const char *key, int *out) {
  size_t n = strlen(key);
  if (strncmp(l, key, n) || l[n] != '=') return 0;
  *out = atoi(l + n + 1); return 1;
}
static void settings_load(void) {
  FILE *c = fopen(CFG_PATH, "r"); int have_preset = 0, have_blur = 0, have_fx = 0, old_mgv = 0;
  if (c) {
    char l[128]; int v;
    while (fgets(l, sizeof l, c)) {
      if (cfg_int(l, "frame_gen", &v)) g_set.fg = v != 0;
      if (!strncmp(l, "modo=mgvetores", 14)) old_mgv = 1;   /* PR test builds before v1.2: "vectors first" was its own mode; now the Sharp preset */
      if (!strncmp(l, "modo=", 5)) g_set.modo = old_mgv ? 7 : !strncmp(l + 5, "mihawkguard", 11) ? 7 : !strncmp(l + 5, "guard", 5) ? 6 : !strncmp(l + 5, "hibrido", 7) ? 5 : !strncmp(l + 5, "captura", 7) ? 4 : !strncmp(l + 5, "vetores", 7) ? 3 : !strncmp(l + 5, "qualidade", 9) ? 2 : !strncmp(l + 5, "lossless", 8) ? 1 : 0;
      if (cfg_int(l, "fluxo", &v) && v >= 0 && v < NFLUXO) g_set.fluxo = v;
      if (cfg_int(l, "res_pct", &v)) { int best = 0; for (int i = 0; i < NRES; i++) if (abs(RES_VAL[i] - v) < abs(RES_VAL[best] - v)) best = i; g_set.res = best; }
      if (cfg_int(l, "lista_ib", &v)) g_ib = v != 0;
      if (cfg_int(l, "captura_auto", &v)) g_auto_cap = v != 0;
      if (cfg_int(l, "hdr_mode", &v)) g_hdr_opt = v != 0;   /* (a chave antiga "hdr" e ignorada) */
      if (cfg_int(l, "hdr_guard", &v)) g_hdr_guard = v != 0;
      if (cfg_int(l, "no_vignette", &v)) g_no_vig = v != 0;
      if (cfg_int(l, "gfx_leve", &v)) g_set.gfx = v == 0;   /* gfx: 1 = como o jogo vem (padrao), 0 = sombras/volumetricos leves */
      if (cfg_int(l, "vg_etapa", &v)) g_vg_stage = v;
      if (cfg_int(l, "nitidez", &v) && v >= 0 && v < NSHARP) g_set.sharp = v;
      if (cfg_int(l, "fila_max", &v)) g_set.fila = v >= 3 ? 3 : v > 0 ? 2 : 0;
      if (cfg_int(l, "fps_na_tela", &v)) g_set.fps = v != 0;
      if (cfg_int(l, "atalho_menu", &v) && v >= 0 && v < NCOMBOS) g_set.c_menu = v;
      if (cfg_int(l, "atalho_fg", &v) && v >= 0 && v < NCOMBOS) g_set.c_fg = v;
      if (cfg_int(l, "guard_fx", &v) && v >= 0 && v < 128) { g_set.fx = v; have_fx = 1; }
      if (cfg_int(l, "motion_blur", &v) && v >= 0 && v < 4) { g_set.blur = v; have_blur = 1; }
      if (cfg_int(l, "preset_v3", &v) && v >= 0 && v < NPRESET) { g_set.preset = v; have_preset = 1; }   /* (a chave antiga "preset" tinha outra numeracao: ignorada) */
      if (cfg_int(l, "saida", &v)) g_saida = v;
#ifdef LPZ_NATIVO
      if (cfg_int(l, "nativo", &v)) g_nativo = v != 0;
#endif
      if (cfg_int(l, "res_1440", &v)) g_res1440 = v;
      if (cfg_int(l, "saida_cb", &v)) g_saida_cb = v != 0;
    }
    fclose(c);
  }
  if (!g_has_lsfg && g_set.modo != 0 && g_set.modo != 7 && !(g_set.modo == 4 && g_has_cap)) g_set.modo = 7;   /* sem Lossless: MihawkGen + Guard */
#ifdef NO_LSFG
  if (g_set.modo != 0 && g_set.modo != 7 && !(g_set.modo == 6 && g_has_lsfg) && !(g_set.modo == 4 && g_has_cap)) g_set.modo = 7;
#endif
  if (old_mgv && !have_fx && !have_preset) { g_set.preset = 3; have_preset = 1; }   /* the Sharp preset (fx 67) */
  if (!have_preset) g_set.preset = preset_guess();
  if (g_set.preset != PRESET_CUSTOM) { int bl = g_set.blur, hb = have_blur; preset_apply(g_set.preset); if (hb) g_set.blur = bl; }
  g_vig_boot = g_no_vig; g_hdr_boot = g_hdr_opt; g_res_boot = g_set.res; g_gfx_boot = g_set.gfx; g_modo_saved = g_set.modo; g_fluxo_saved = g_set.fluxo;
  if (g_set.c_fg == g_set.c_menu) g_set.c_fg = (g_set.c_menu + 1) % NCOMBOS;
}
static void settings_save(void) {
  FILE *c = fopen(CFG_PATH, "w");
  if (c) {
    fprintf(c, "frame_gen=%d\npreset_v3=%d\nguard_fx=%d\nmotion_blur=%d\nmodo=%s\nres_pct=%d\ngfx_leve=%d\nnitidez=%d\nfila_max=%d\nfps_na_tela=%d\natalho_menu=%d\natalho_fg=%d\nfluxo=%d\nlista_ib=%d\nvg_etapa=%d\nhdr_mode=%d\nhdr_guard=%d\nno_vignette=%d\n",
            g_set.fg, g_set.preset, g_set.fx, g_set.blur, MODO_CFG[g_modo_saved], RES_VAL[g_set.res], !g_set.gfx, g_set.sharp, g_set.fila, g_set.fps, g_set.c_menu, g_set.c_fg, g_fluxo_saved, g_ib, g_vg_stage, g_hdr_opt, g_hdr_guard, g_no_vig);
#ifdef LPZ_NATIVO
    if (g_saida >= 0) fprintf(c, "saida=%d\n", g_saida);         /* 1440p output keys: kept as the file had them */
    if (g_nativo >= 0) fprintf(c, "nativo=%d\n", g_nativo);
#else
    if (g_saida) fprintf(c, "saida=%d\n", g_saida);              /* 1440p output keys: kept as the file had them */
#endif
    if (g_res1440 >= 0) fprintf(c, "res_1440=%d\n", g_res1440);
    if (g_saida_cb >= 0) fprintf(c, "saida_cb=%d\n", g_saida_cb);
    fclose(c);
  }
}

/* ---- texto do menu (UTF-8 no codigo, Latin-1 na tela) */
static uint8_t g_ui[MH_UI_BYTES];
static void ui_line(int row, int style, const char *utf8) {
  uint8_t *t = g_ui + 64 + row * MH_UI_COLS; int c = 0;
  memset(t, ' ', MH_UI_COLS);
  for (const uint8_t *s = (const uint8_t *)utf8; *s && c < MH_UI_COLS; s++) {
    uint32_t ch = *s;
    if ((ch & 0xe0) == 0xc0 && s[1]) { ch = ((ch & 0x1f) << 6) | (s[1] & 0x3f); s++; }
    else if (ch >= 0x80) continue;
    t[c++] = ch < 256 ? (uint8_t)ch : '?';
  }
  g_ui[64 + MH_UI_ROWS * MH_UI_COLS + row] = (uint8_t)style;
}
/* item: rotulo a esquerda, valor a direita; o selecionado ganha setas < valor > */
static void ui_item(int row, int sel, const char *label, const char *value) {
  char l[128]; int n = snprintf(l, sizeof l, "   %s", label);
  int vis = 0; for (const char *p = l; *p; p++) if ((*p & 0xc0) != 0x80) vis++;
  int vv = 0; for (const char *p = value; *p; p++) if ((*p & 0xc0) != 0x80) vv++;
  int col = MH_UI_COLS - 3 - vv - (sel ? 4 : 2);
  while (vis < col && n < (int)sizeof l - 1) { l[n++] = ' '; vis++; }
  snprintf(l + n, sizeof l - n, sel ? "< %s >" : "  %s", value);
  ui_line(row, sel ? 2 : 0, l);
}
static void ui_action(int row, int sel, const char *label) {
  char l[96]; snprintf(l, sizeof l, "   %s", label); ui_line(row, sel ? 2 : 0, l);
}

/* duas paginas: 0 = principal, 1 = mais ajustes. Cada item tem 2 linhas de explicacao no rodape (linhas 12 e 13). */
enum { IT_FG, IT_GEN, IT_PRESET, IT_BLUR, IT_ADV, IT_REPORT, IT_CLOSE, NMAIN };
enum { AV_RES, AV_SHARP, AV_FILA, AV_FPS, AV_GFX, AV_VIG, AV_HDR, AV_CMENU, AV_BACK, NADV };
static const char *gen_name(void) { return g_set.modo == 7 ? "MihawkGen" : g_set.modo == 6 ? "Lossless" : MODO_NAME[g_set.modo]; }
/* no menu: so 50% (com aviso de glitches) e 60% */
static const char *BLUR_NAME[] = {"Off", "Low", "Medium", "High"};
#define FX_PERF 49u   /* legenda + zona + sem conferencia geral */
#ifdef LPZ_NATIVO
#define FXWORD0() (g_hdr_now ? (g_hdr_guard ? (0x40000000u | FX_PERF) : 0x80000000u) : ((uint32_t)g_set.fx | ((uint32_t)g_set.blur << 8)))
/* native 1440p: no "vectors first" (64, the Sharp preset). p31 was the first run where the Guard really worked on the scene at
 * native (in p29 a wrong HUD layer sent most pixels out early): Sharp covered moving scenes in dark specks, the other presets
 * were clean. Off until it is reproduced on the PC bench with a native capture; Sharp then runs as its other bits (3). */
#define FXWORD() (FXWORD0() & (g_res_native ? ~64u : ~0u))
#else
#define FXWORD() (g_hdr_now ? (g_hdr_guard ? (0x40000000u | FX_PERF) : 0x80000000u) : ((uint32_t)g_set.fx | ((uint32_t)g_set.blur << 8)))   /* HDR: so Performance, sem vetores, sem blur; hdr_guard=0: gerador puro */
#endif
static int g_menu_open, g_sel, g_page;
static char g_player_id[12] = "------";   /* ID fixo deste console (aparece no menu e vai no report) */
static int g_report_req;   /* "Report a problem" pedido no menu (o laco principal envia) */
static int g_ovmenu, g_ov_ready, g_ov_dirty;   /* menu bonito (modos com Guard): ativo / imagem enviada / redesenhar */
static char g_h1[64], g_h2[64]; static int g_hwarn;   /* explicacao do item selecionado (2 linhas) */
static int item_hidden(int page, int i) { return (g_ovmenu && (page ? i == AV_BACK : i == IT_CLOSE)) || (!page && i == IT_BLUR && g_hdr_now) || (page && i == AV_HDR); }   /* HDR: funciona sozinho (so avisa); sem opcao no menu */   /* no painel, o rodape ja diz Close/Back */
static char g_msg[64];

static void ui_build(void) {
  memset(g_ui, 0, sizeof g_ui);
  *(uint32_t *)g_ui = g_menu_open ? 1u : 0u;
  ((uint32_t *)g_ui)[3] = (uint32_t)g_hdr_now;   /* HDR: o painel do menu sai com o brilho reduzido */
  ((uint32_t *)g_ui)[2] = (g_ov_ready && g_menu_open) ? 1u : 0u;   /* menu bonito: a imagem do painel ja esta na GPU */
  ((uint32_t *)g_ui)[12] = FXWORD();   /* chaves do Guard + motion blur (os shaders leem a palavra 12) */
  g_ov_dirty = 1;
  char v[64]; const char *h1 = "", *h2 = "";
  ui_line(0, 5, g_page ? "  LPZ FRAMEGEN  >  More settings" : "  LPZ FRAMEGEN");
  ui_line(1, 3, "  60 FPS pauses while this menu is open");
  if (!g_page) {
    const struct preset *pr = &PRESETS[g_set.preset];
    ui_item(3, g_sel == IT_FG, "Frame generation", g_set.fg ? "On" : "Off");
    ui_item(4, g_sel == IT_GEN, "Generator", gen_name());
    ui_item(5, g_sel == IT_PRESET, "Preset", g_hdr_now ? "Performance (HDR)" : pr->name);
    char d[64];
    snprintf(d, sizeof d, "     %s", pr->d1); ui_line(6, 6, d);
    snprintf(d, sizeof d, "     %s", pr->d2); ui_line(7, 6, d);
    ui_item(8, g_sel == IT_BLUR, "Motion blur", g_hdr_now ? "Off (HDR)" : BLUR_NAME[g_set.blur]);
    ui_action(9, g_sel == IT_ADV, "More settings  >");
    ui_action(10, g_sel == IT_REPORT, "Report a problem");
    ui_action(11, g_sel == IT_CLOSE, "Save and close");
    switch (g_sel) {
    case IT_FG: h1 = "Turns 30 FPS into 60 FPS."; snprintf(v, sizeof v, "Quick on/off: hold %s", COMBOS[g_set.c_fg].name); h2 = v; break;
    case IT_GEN: h1 = "MihawkGen: built in, works for everyone.";
      h2 = lossless_ready() ? "Lossless: lighter on the console." : "Lossless: needs your Lossless Scaling files."; break;
    case IT_PRESET: h1 = "Balanced: best image, heavier."; h2 = "Performance: lighter, fewer image fixes."; break;
    case IT_BLUR: h1 = "Blurs moving scenery. Feels smoother."; h2 = "Your character and car always stay sharp."; break;
    case IT_ADV: h1 = "Resolution, sharpness, lag, shortcuts."; break;
    case IT_REPORT: h1 = "Sends the LPZ log to the developer."; { static char idl[48]; snprintf(idl, sizeof idl, "Your ID: %s  (tell it to the dev)", g_player_id); h2 = idl; } break;
    case IT_CLOSE: h1 = "Saves your settings and closes this menu."; break;
    }
  } else {
    snprintf(v, sizeof v, "%d%%%s", RES_VAL[g_set.res], g_set.res != g_res_boot ? " (restart)" : "");
#ifdef LPZ_NATIVO
    if (g_res_native) { int n = res_native_of(RES_VAL[g_set.res]);
      snprintf(v, sizeof v, "%dx%d%s", 2560 * n / 100, 1440 * n / 100, g_set.res != g_res_boot ? " (restart)" : ""); }
#endif
    ui_item(3, g_sel == AV_RES, "Render resolution", v);
    ui_item(4, g_sel == AV_SHARP, "Sharpness", SHARP_NAME[g_set.sharp]);
    ui_item(5, g_sel == AV_FILA, "Input lag", g_set.fila == 3 ? "Smoother" : g_set.fila ? "Lower lag" : "Unlimited");
    ui_item(6, g_sel == AV_FPS, "FPS counter", g_set.fps ? "On" : "Off");
    if (0) ui_item(7, g_sel == AV_HDR, "HDR mode", g_hdr_opt ? (g_hdr_opt != g_hdr_boot ? "Experimental (restart)" : "Experimental") : (g_hdr_opt != g_hdr_boot ? "Off (restart)" : "Off"));
    ui_item(8, g_sel == AV_VIG, "Vignette", g_no_vig ? (g_no_vig != g_vig_boot ? "Off (restart)" : "Off") : (g_no_vig != g_vig_boot ? "On (restart)" : "On"));
    ui_item(9, g_sel == AV_GFX, "Lighter graphics", g_set.gfx ? (g_set.gfx != g_gfx_boot ? "Off (restart)" : "Off") : (g_set.gfx != g_gfx_boot ? "On (restart)" : "On"));
    ui_item(10, g_sel == AV_CMENU, "Menu shortcut", COMBOS[g_set.c_menu].name);
    ui_action(11, g_sel == AV_BACK, "<  Back");
    switch (g_sel) {
    case AV_RES: h1 = "Lower = lighter. Needs a game restart.";
      h2 = RES_VAL[g_set.res] <= 50 ? "WARNING: 50% is unstable, visual glitches." : "60% is the recommended value."; break;
    case AV_SHARP: h1 = "Sharpens the image.  4 is the default."; break;
    case AV_FILA: h1 = "Lower lag: faster controls (default)."; h2 = "Smoother: steadier pacing, a bit more lag."; break;
    case AV_FPS: h1 = "Shows the frame rate in the corner."; break;
    case AV_VIG: h1 = "The dark screen edges when driving/aiming."; h2 = "Off removes them. Needs a game restart."; break;
    case AV_HDR: h1 = "With PS5 HDR on: 60 FPS, fewer fixes."; h2 = "Turn PS5 HDR off for the best image."; break;
    case AV_CMENU: h1 = "Hold these buttons to open this menu."; break;
    case AV_GFX: h1 = "Lighter shadows and fog: smoother 60 FPS."; h2 = "Turn off if another patch sets graphics."; break;
    case AV_BACK: h1 = "Back to the main page."; break;
    }
  }
  { char d[64]; snprintf(d, sizeof d, "  %s", h1); ui_line(12, 6, d); snprintf(d, sizeof d, "  %s", h2); ui_line(13, 6, d); }
  snprintf(g_h1, sizeof g_h1, "%s", h1); snprintf(g_h2, sizeof g_h2, "%s", h2);
  g_hwarn = g_page && ((g_sel == AV_RES && RES_VAL[g_set.res] <= 50) || g_sel == AV_HDR);
  ui_line(14, 3, "  D-pad: select and change  ·  O: close");
  ui_line(15, 4, g_msg[0] ? g_msg : "");
}

/* ---- menu bonito: a vista (linhas do painel) a partir do estado do menu */
#ifndef LPZ_VERSION
#define LPZ_VERSION "v1.2"
#endif
#include "menu_draw.h"
static const char *combo_pretty(int i) {   /* "L1+R1+Right" -> "L1 + R1 + Right" */
  static char b[2][40]; static int k; char *o = b[k ^= 1]; const char *p = COMBOS[i].name; int n = 0;
  for (; *p && n < 36; p++) { if (*p == '+') { o[n++] = ' '; o[n++] = '+'; o[n++] = ' '; } else o[n++] = *p; }
  o[n] = 0; return o;
}
static void menu_view(struct md_view *v) {
  int n = 0; static char val[4][48];
  #define ROW(...) v->r[n++] = (struct md_row){__VA_ARGS__}
  const char *msg = g_msg; while (*msg == ' ') msg++;
  if (!g_page) {
    const struct preset *pr = &PRESETS[g_set.preset];
    int nvis = 0, kvis = -1;   /* pontos: os presets que aparecem (sem Custom; os do Lossless so com ele) */
    for (int i = 0; i < NPRESET; i++) { if (i == PRESET_CUSTOM) continue; if (i == g_set.preset) kvis = nvis; nvis++; }
    ROW(MD_HEADER, 0, 0, 0, 0, 0, 0, "60 FPS pauses while this menu is open", LPZ_VERSION);
    ROW(MD_TOGGLE, g_sel == IT_FG, (uint8_t)g_set.fg, 0, 0, 0, 0, "Frame generation", 0);
    ROW(MD_VALUE, g_sel == IT_GEN, 0, 0, 0, (uint8_t)!lossless_ready(), 0, "Generator", gen_name());   /* cinza: Lossless indisponivel */
    if (g_hdr_now) {   /* HDR: so o Performance existe (as outras correcoes e o blur precisam dos vetores do jogo) */
      ROW(MD_PRESET, g_sel == IT_PRESET, 0, 1, 0, 0, 0, "Performance", 0);
      ROW(MD_DESC, 0, 0, 0, 0, 0, 0, "HDR mode: character + subtitle fix.", 0);
      ROW(MD_DESC, 0, 0, 0, 0, 0, 0, "Balanced and motion blur need SDR.", 0);
      ROW(MD_GAP, 0, 0, 40, 0, 0, 0, 0, 0);
    } else {
      ROW(MD_PRESET, g_sel == IT_PRESET, 0, (int8_t)nvis, (int8_t)kvis, 0, 0, pr->name, 0);
      ROW(MD_DESC, 0, 0, 0, 0, 0, 0, pr->d1, 0);
      ROW(MD_DESC, 0, 0, 0, 0, 0, 0, pr->d2, 0);
      ROW(MD_VALUE, g_sel == IT_BLUR, 0, 3, (int8_t)(g_set.blur - 1), 0, 0, "Motion blur", BLUR_NAME[g_set.blur]);
    }
    ROW(MD_LINK, g_sel == IT_ADV, 0, 0, 0, 0, 0, "More settings", 0);
    ROW(MD_ACTION, g_sel == IT_REPORT, 0, 0, 0, 0, 0, "Report a problem", 0);
    if (*msg) { ROW(MD_HELP, 0, 0, 0, 0, 0, 1, msg, 0); ROW(MD_HELP, 0, 0, 0, 0, 0, 0, "", 0); }
    else { ROW(MD_HELP, 0, 0, 0, 0, 0, 0, g_h1, 0); ROW(MD_HELP, 0, 0, 0, 0, 0, 0, g_h2, 0); }
    ROW(MD_FOOTER, 0, 0, 0, 0, 0, 0, "Close", combo_pretty(g_set.c_menu));
  } else {
    { static char hd[48]; snprintf(hd, sizeof hd, "More settings  -  your ID: %s", g_player_id); ROW(MD_HEADER, 0, 0, 0, 0, 0, 0, hd, LPZ_VERSION); }
    snprintf(val[0], sizeof val[0], "%d%%", RES_VAL[g_set.res]);
#ifdef LPZ_NATIVO
    if (g_res_native) { int n = res_native_of(RES_VAL[g_set.res]); snprintf(val[0], sizeof val[0], "%dx%d", 2560 * n / 100, 1440 * n / 100); }
#endif
    ROW(MD_VALUE, g_sel == AV_RES, 0, 2, (int8_t)(RES_VAL[g_set.res] > 50 ? 1 : 0), 0, (uint8_t)(g_set.res != g_res_boot || RES_VAL[g_set.res] <= 50), "Render resolution", val[0]);
    snprintf(val[1], sizeof val[1], "%s", g_set.sharp ? (char[2]){(char)('0' + g_set.sharp), 0} : "Off");
    ROW(MD_VALUE, g_sel == AV_SHARP, 0, NSHARP - 1, (int8_t)(g_set.sharp - 1), 0, 0, "Sharpness", val[1]);
    ROW(MD_VALUE, g_sel == AV_FILA, 0, 0, 0, 0, 0, "Input lag", g_set.fila == 3 ? "Smoother" : g_set.fila ? "Lower lag" : "Unlimited");
    ROW(MD_TOGGLE, g_sel == AV_FPS, (uint8_t)g_set.fps, 0, 0, 0, 0, "FPS counter", 0);
    ROW(MD_TOGGLE, g_sel == AV_GFX, (uint8_t)!g_set.gfx, 0, 0, 0, 0, "Lighter graphics", 0);
    ROW(MD_TOGGLE, g_sel == AV_VIG, (uint8_t)!g_no_vig, 0, 0, 0, 0, "Vignette", 0);
    ROW(MD_VALUE, g_sel == AV_CMENU, 0, 0, 0, 1, 0, "Menu shortcut", combo_pretty(g_set.c_menu));
    if (*msg) { ROW(MD_HELP, 0, 0, 0, 0, 0, 1, msg, 0); ROW(MD_HELP, 0, 0, 0, 0, 0, 0, "", 0); }
    else { ROW(MD_HELP, 0, 0, 0, 0, 0, 0, g_h1, 0); ROW(MD_HELP, 0, 0, 0, 0, 0, (uint8_t)g_hwarn, g_h2, 0); }
    ROW(MD_FOOTER, 0, 0, 0, 0, 0, 0, "Back", 0);
  }
  #undef ROW
  v->n = n;
}

/* aplica no jogo o que vale na hora */
static void apply_live(pid_t pid) {
  /* menu aberto: frame gen em pausa (o quadro anterior nao e mexido -> o menu nao pisca); volta ao fechar */
  int32_t fg = g_set.fg && !g_vg_hold && !g_menu_open; uint32_t c1 = COMBOS[g_set.c_menu].mask, c2 = COMBOS[g_set.c_fg].mask;
#ifdef LPZ_NATIVO
  if (g_rb_hold) fg = 0;
#endif
  kernel_proc_copyin(pid, &fg, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, fg_on), 4);
  kernel_proc_copyin(pid, &c1, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, mask_c1), 4);
  kernel_proc_copyin(pid, &c2, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, mask_c2), 4);
  int32_t fila = g_set.fila;
  kernel_proc_copyin(pid, &fila, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, fila_max), 4);
  float sc = SHARP_VAL[g_set.sharp] < 0 ? 0.0f : exp2f(-SHARP_VAL[g_set.sharp]);
  kernel_proc_copyin(pid, &sc, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, rc_scale), 4);
  uint32_t fxw = FXWORD();   /* chaves do Guard: valem desde o comeco, mesmo sem abrir o menu */
  kernel_proc_copyin(pid, &fxw, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, ui) + 48, 4);
  uint32_t mo = (uint32_t)g_menu_open;
  kernel_proc_copyin(pid, &mo, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, menu_open), 4);
}
static void ui_push(pid_t pid) {
  ui_build();
  kernel_proc_copyin(pid, g_ui, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, ui), sizeof g_ui);
}

/* ---- maquina do controle: chamada a cada ~10 ms com os botoes crus (antes da mascara) */
static uint32_t g_prev_b;
static uint64_t g_hold_menu_ms, g_hold_fg_ms, g_repeat_ms;
static int g_combo_fired;
static void notify(const char *);
static void menu_tick(pid_t pid, uint32_t b, uint64_t now_ms, FILE *log) {
  uint32_t cm = COMBOS[g_set.c_menu].mask, cf = COMBOS[g_set.c_fg].mask;
  uint32_t pressed = b & ~g_prev_b;
  int changed = 0, live = 0;
  /* combinacoes: segurar 400 ms */
  if ((b & cm) == cm) { if (!g_hold_menu_ms) g_hold_menu_ms = now_ms; }
  else g_hold_menu_ms = 0;
  if ((b & cf) == cf) { if (!g_hold_fg_ms) g_hold_fg_ms = now_ms; }
  else g_hold_fg_ms = 0;
#ifdef DEV_CAPKEY
  { static uint64_t hold; const uint32_t ck = BT_L1 | BT_R1 | BT_UP;
    if ((b & ck) == ck) { if (!hold) hold = now_ms; if (now_ms - hold >= 400 && !g_cap_key) g_cap_key = 1; } else hold = 0; }
#endif
  if (!(b & (cm | cf))) g_combo_fired = 0;
  if (!g_combo_fired && g_hold_menu_ms && now_ms - g_hold_menu_ms >= 400) {
    g_combo_fired = 1; g_menu_open = !g_menu_open; g_msg[0] = 0; g_page = 0; g_sel = 0;
    if (!g_menu_open) settings_save();
    changed = live = 1;
    if (log) fprintf(log, "menu %s\n", g_menu_open ? "aberto" : "fechado");
  } else if (!g_combo_fired && g_hold_fg_ms && now_ms - g_hold_fg_ms >= 400) {
    g_combo_fired = 1; g_set.fg = !g_set.fg; settings_save();
    changed = live = 1;
    notify(g_set.fg ? "LPZ Framegen: frame generation ON" : "LPZ Framegen: frame generation OFF");
    if (log) fprintf(log, "atalho: frame gen %d\n", g_set.fg);
  } else if (g_menu_open && !(b & (BT_L1 | BT_R1))) {
    /* navegacao (com repeticao ao segurar cima/baixo) */
    uint32_t nav = pressed;
    if (b & (BT_UP | BT_DOWN)) {
      if (pressed & (BT_UP | BT_DOWN)) g_repeat_ms = now_ms + 350;
      else if (now_ms >= g_repeat_ms) { nav |= b & (BT_UP | BT_DOWN); g_repeat_ms = now_ms + 120; }
    }
    int nit = g_page ? NADV : NMAIN;
    if (nav & BT_UP) { do g_sel = (g_sel + nit - 1) % nit; while (item_hidden(g_page, g_sel)); changed = 1; }
    if (nav & BT_DOWN) { do g_sel = (g_sel + 1) % nit; while (item_hidden(g_page, g_sel)); changed = 1; }
    int d = (pressed & BT_RIGHT) ? 1 : (pressed & BT_LEFT) ? -1 : (pressed & BT_CROSS) ? 1 : 0;
    if (d) {
      changed = live = 1; g_msg[0] = 0;
      if (!g_page) switch (g_sel) {
      case IT_FG: g_set.fg = !g_set.fg; break;
      case IT_GEN:
        if (!lossless_ready()) snprintf(g_msg, sizeof g_msg, "  Lossless needs your Lossless Scaling files");
        else { g_set.modo = g_set.modo == 6 ? 7 : 6; snprintf(g_msg, sizeof g_msg, "  Generator changes when the menu closes"); }
        break;
      case IT_PRESET: if (g_hdr_now) snprintf(g_msg, sizeof g_msg, "  HDR: Performance only");
        else { int i = g_set.preset; do i = (i + NPRESET + d) % NPRESET; while (i == PRESET_CUSTOM); preset_apply(i); } break;
      case IT_BLUR: if (g_hdr_now) snprintf(g_msg, sizeof g_msg, "  HDR: motion blur needs SDR"); else g_set.blur = (g_set.blur + 4 + d) % 4; break;
      case IT_REPORT: if ((pressed & BT_CROSS) && !g_report_req) { g_report_req = 1; snprintf(g_msg, sizeof g_msg, "  Sending the log..."); } break;
      case IT_ADV: if (pressed & (BT_CROSS | BT_RIGHT)) { g_page = 1; g_sel = 0; } break;
      case IT_CLOSE: if (pressed & BT_CROSS) { g_menu_open = 0; settings_save(); } break;
      } else switch (g_sel) {
      case AV_RES:
#ifdef LPZ_NATIVO
        /* native: 2304x1296 (60%) -> 2560x1440 (67% = full native) -> 1920x1080 (50%) -> 2304x1296; 55/65 from the config -> 60 */
        if (g_res_native) { int was = RES_VAL[g_set.res]; g_set.res = was == 60 ? 4 : was == 67 ? 0 : 2; } else
#endif
        g_set.res = RES_VAL[g_set.res] == 50 ? 2 : 0;   /* 60% <-> 50% */
        if (g_set.res != g_res_boot) snprintf(g_msg, sizeof g_msg, "  Resolution applies after game restart");
        break;
      case AV_SHARP: g_set.sharp = (g_set.sharp + NSHARP + d) % NSHARP; break;
      case AV_FILA: g_set.fila = g_set.fila == 2 ? 3 : 2; break;
      case AV_FPS: g_set.fps = !g_set.fps; break;
      case AV_VIG: g_no_vig = !g_no_vig; if (g_no_vig != g_vig_boot) snprintf(g_msg, sizeof g_msg, "  Vignette applies after game restart"); break;
      case AV_HDR: g_hdr_opt = !g_hdr_opt; snprintf(g_msg, sizeof g_msg, "  HDR option applies after game restart"); break;
      case AV_CMENU: do g_set.c_menu = (g_set.c_menu + NCOMBOS + d) % NCOMBOS; while (g_set.c_menu == g_set.c_fg); break;
      case AV_GFX: g_set.gfx = !g_set.gfx; if (g_set.gfx != g_gfx_boot) snprintf(g_msg, sizeof g_msg, "  Graphics apply after game restart"); break;
      case AV_BACK: if (pressed & (BT_CROSS | BT_LEFT)) { g_page = 0; g_sel = IT_ADV; } break;
      }
      if (g_set.preset != PRESET_CUSTOM && g_set.fx != PRESETS[g_set.preset].fx) g_set.preset = PRESET_CUSTOM;
    }
    if (pressed & BT_CIRCLE) {                         /* O: na pagina avancada volta; na principal salva e fecha */
      if (g_page) { g_page = 0; g_sel = IT_ADV; changed = 1; }
      else { g_menu_open = 0; settings_save(); changed = live = 1; }
    }
    if (!g_menu_open && log) fprintf(log, "menu fechado (salvo)\n");
  }
  g_prev_b = b;
  if (live) apply_live(pid);
  if (changed) ui_push(pid);
}
