/* Menoli boot3 - na abertura: 3o buffer de tela (intercepta o registro dos buffers do jogo,
 * acrescentando um nosso no mesmo conjunto) + reduz o heap de render ("transient") do jogo na abertura, para sobrar
 * memoria direta livre (para a frame gen). Nao altera arquivos: so a memoria do processo.
 *
 * Fluxo: rodar com o jogo FECHADO -> espera o jogo abrir (ate 10 min) -> congela o processo
 * (SIGSTOP) -> confere os bytes originais e que o heap ainda nao foi criado -> troca
 * 0x2d80 paginas (728 MB) por HEAP_PAGES -> descongela. Log em /data/lpz/boot3.txt
 * Baseado nos enderecos publicados pelo an FPS unlocker for PS5 (base_highres). */
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <time.h>
#include <ps5/kernel.h>
#ifdef FOUR_BUF
#include "cave4.h"   /* versao Private: 3o e 4o buffer (quadro extra quando o jogo atrasa) */
#else
#include "cave.h"
#endif
typedef struct { uint32_t app_id; uint64_t u1; uint32_t app_type; char title_id[10]; char u2[0x3c]; } app_info_t;
int sceKernelGetAppInfo(pid_t pid, app_info_t *info);
int sceNotificationSend(int userId, bool isLogged, const char *payload);
static void notify(const char *msg) {
  char buf[512];
  snprintf(buf, sizeof buf, "{\"rawData\":{\"viewTemplateType\":\"InteractiveToastTemplateB\",\"channelType\":\"Downloads\",\"useCaseId\":\"IDC\",\"toastOverwriteType\":\"No\",\"isImmediate\":true,\"priority\":100,\"viewData\":{\"message\":{\"body\":\"%s\"}},\"platformViews\":{}},\"createdDateTime\":\"2026-01-01T00:00:00.000Z\",\"expirationDuration\":0,\"queueType\":\"NotificationQueue\",\"viewTemplateType\":\"InteractiveToastTemplateB\",\"localNotificationId\":\"lpzfg\"}", msg);
  sceNotificationSend(0xFE, true, buf);
}
#define BASE            0x400000UL
#ifndef LPZ_VERSION
#define LPZ_VERSION "dev"   /* build.sh passes the git version */
#endif
#define HEAP_IMM        (BASE + 0x3e0fb70)   /* b8 50350000 (Pro) bb 802d0000 (base) */
#define HEAP_CREATED    (BASE + 0xe3d1f20)   /* qword: paginas do heap, 0 ate ser criado */
#define HEAP_PAGES_STOCK 0x2d80u             /* 728 MB em paginas de 64 KB */
#ifdef FOUR_BUF
#define POOL_CUT         0xA000000ULL        /* 160 MB: 2 buffers de tela (64) + MihawkGen (94) */
#else
#define POOL_CUT         0x8000000ULL        /* 128 MB tirados do pool principal */
#endif
static const uint8_t STOCK[10] = {0xb8, 0x50, 0x35, 0x00, 0x00, 0xbb, 0x80, 0x2d, 0x00, 0x00};

static FILE *g_log;
static long ms_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000L; }

static pid_t find_game(void) {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0}; size_t sz = 0; pid_t found = -1;
  if (sysctl(mib, 4, NULL, &sz, NULL, 0)) return -1;
  sz += 16 * 1024;
  void *buf = malloc(sz); if (!buf) return -1;
  if (sysctl(mib, 4, buf, &sz, NULL, 0)) { free(buf); return -1; }
  for (char *p = buf; p < (char *)buf + sz;) { struct kinfo_proc *ki = (struct kinfo_proc *)p; if (ki->ki_structsize <= 0) break; p += ki->ki_structsize;
    if (strcmp(ki->ki_comm, "eboot.bin")) continue;
    app_info_t ai; memset(&ai, 0, sizeof ai);
    if (!sceKernelGetAppInfo(ki->ki_pid, &ai) && strstr(ai.title_id, "38500")) { found = ki->ki_pid; break; } }
  free(buf); return found;
}
static int read_no_vignette(void) {
  int v = 1; FILE *c = fopen("/data/lpz/config.txt", "r");
  if (c) { char l[128]; while (fgets(l, sizeof l, c)) if (!strncmp(l, "no_vignette=", 12)) v = atoi(l + 12); fclose(c); }
  return v != 0;
}
static int read_hdr_opt(void) {   /* com o HDR do PS5 ligado, roda no modo HDR experimental; "hdr_mode=0" no config faz o LPZ ficar de fora */
  int v = 1; FILE *c = fopen("/data/lpz/config.txt", "r");
  if (c) { char l[128]; while (fgets(l, sizeof l, c)) if (!strncmp(l, "hdr_mode=", 9)) v = atoi(l + 9); fclose(c); }
  return v != 0;
}
static int write_code(pid_t pid, intptr_t addr, const void *buf, size_t len) {
  if (!kernel_proc_copyin(pid, buf, addr, len)) return 0;
  uint8_t probe;   /* process gone or address not mapped: do not touch its memory map */
  if (kernel_proc_copyout(pid, addr, &probe, 1)) return -1;
  intptr_t pg = addr & ~0x3fffL; size_t n = ((addr + len + 0x3fff) & ~0x3fffL) - pg;
  int old = kernel_get_vmem_protection(pid, pg, n);
  if (kernel_mprotect(pid, pg, n, PROT_READ | PROT_WRITE | PROT_EXEC)) return -1;
  int rc = kernel_proc_copyin(pid, buf, addr, len);
  kernel_mprotect(pid, pg, n, old);
  return rc;
}
/* 1440p OUTPUT ("saida=1440" in the LPZ config; default off = the game's 4K). The game's swapchain becomes 2560x1440: the
 * three loads of the settings' width/height in CSettingsManager::ApplySettings become immediates. Sites as published by
 * HSgod (github.com/HSgod/ps5-fpsunlocker-gta6, output_res); no code from that project, these bytes are our own.
 * Console run "c, round 3" (2026-12-01, exp-1440): with the render-size callback also forced to 2560x1440 (it changed
 * nothing visible; "saida_cb=0" leaves it stock) and the game's own 2/3 scene scale, stable: swapchain 2560x1440, scene
 * 2560x1440, post/UI still 3840x2160 (the game scales down to the swapchain itself). A scale above 2/3 crashes (0.67 at
 * run a): res_1440 (50..66, default 67 = stock 2/3) sets it. The injector reads the swapchain size and runs its 1440p pipes. */
static int g_saida;   /* 1440 once applied */
static int read_cfg(const char *key, int def) {
  int v = def; size_t n = strlen(key); FILE *c = fopen("/data/lpz/config.txt", "r");
  if (c) { char l[128]; while (fgets(l, sizeof l, c)) if (!strncmp(l, key, n) && l[n] == '=') v = atoi(l + n + 1); fclose(c); }
  return v;
}
#ifndef SAIDA_DEFAULT
#define SAIDA_DEFAULT 0   /* test builds: BOOT3_CFLAGS="-DWAIT_FOREVER -DSAIDA_DEFAULT=1440" (then "saida=0" in the config turns it off) */
#endif
static int read_saida(void) { return read_cfg("saida", SAIDA_DEFAULT); }
/* NATIVE 1440p ("nativo=1"; with saida=1440 only). Console run "exp1440-f" (2026-12-01): the game takes its display size
 * from the video-out mode table (static at 0xe3bd480, entries {W,H,60,1,format} x {1080p,4K} x {SDR,HDR}), filled by the
 * static initializer 0x8504940 from the rodata constant 0x9aaacc0 = {3840,2160,60,1} (its only reader). With that constant
 * (and any entry already filled from it: SDR 0xe3bd4ac, HDR 0xe3bd504) at 2560x1440 the whole game sees a 1440p display, as
 * on a 1080p TV: setup output, post/UI and the device's display size all 2560x1440, the scene scale relative to it. Scene
 * scale 1.0 (2560x1440) on the stock 728 MB render memory ran 271 s, stable; it crashed in 6-7 s without the table patch.
 * The render-size callback stays stock there (it reads the device's display size, now 1440p).
 * Build flag: only built with -DNATIVO_DEFAULT=0|1 (build.sh NATIVO=0|1: the default when the config has no "nativo=");
 * without it boot3 is byte-identical to the 1440p-output-only build. */
#ifdef NATIVO_DEFAULT
static int g_nativo;   /* 1 once the mode table is patched */
static int modetab_check(pid_t pid, int filled[2]) {   /* 0 = stock (patchable), <0 = unknown bytes: leave it */
  static const uint8_t K4[16] = {0x00, 0x0f, 0, 0, 0x70, 0x08, 0, 0, 0x3c, 0, 0, 0, 0x01, 0, 0, 0};   /* {3840,2160,60,1} */
  static const uint32_t ENT[2] = {0xe3bd4acu, 0xe3bd504u};
  uint8_t k[16]; uint32_t t[4];
  if (kernel_proc_copyout(pid, BASE + 0x9aaacc0, k, 16) || memcmp(k, K4, 16)) return -1;
  for (int i = 0; i < 2; i++) {   /* each entry: all zero (static initializer not run yet) or exactly the 4K entry */
    if (kernel_proc_copyout(pid, BASE + ENT[i], t, 16)) return -2;
    filled[i] = !memcmp(t, K4, 16);
    if (!filled[i] && (t[0] | t[1] | t[2] | t[3])) return -3;
  }
  return 0;
}
static int modetab_write(pid_t pid, const int filled[2], uint32_t w, uint32_t h) {
  static const uint32_t SITE[3] = {0x9aaacc0u, 0xe3bd4acu, 0xe3bd504u};
  for (int i = 0; i < 3; i++) {
    if (i && !filled[i - 1]) continue;
    uint32_t wh[2] = {w, h}, chk[2];
    if (write_code(pid, BASE + SITE[i], wh, 8) || kernel_proc_copyout(pid, BASE + SITE[i], chk, 8) || chk[0] != w || chk[1] != h) {
      static const uint32_t K4WH[2] = {3840, 2160};   /* undo: a half-patched table is the 1080p fallback of run d */
      for (int j = 0; j <= i; j++) if (!j || filled[j - 1]) write_code(pid, BASE + SITE[j], K4WH, 8);
      return -1 - i;
    }
  }
  return 0;
}
/* Screen viewports and UI size at native 1440p ("ui_1440=0" leaves them stock). Sites, check bytes and new bytes as
 * released in gta6-true-1440p v0.3.0-beta (patches 4 and 5, console-verified; docs/how-it-works.md there):
 *  4. the 12 vmovsd loads of the screen viewport size pair 0xe7bbaa4 (filled with the TV's 3840x2160 at run time) read
 *     the patched mode constant 0x9aaacc0 = {2560,1440} instead (rel32 only): fixes the small loading screen.
 *  5. the UI is authored in 4K: (a) the UI screen GetWidth/GetHeight return 3840/2160, (b) the UI root update lays the
 *     roots out at 3840x2160, (c) the root measure sets the roots' render scale to the game's own 2/3 constant 0x9c7b9ec
 *     instead of 1.0. HUD and menus come out at their 4K proportions on the 2560x1440 UI target.
 * All or nothing: every byte is checked before any write; a failed write puts back what was written. */
static const struct { uint32_t rva; uint8_t op[4]; uint32_t old, neu; } VP[12] = {
  {0x44a3343u, {0xc5,0xfb,0x10,0x05}, 0x0a318759u, 0x05607975u}, {0x44a3552u, {0xc5,0xfb,0x10,0x05}, 0x0a31854au, 0x05607766u},
  {0x44a3768u, {0xc5,0xfb,0x10,0x05}, 0x0a318334u, 0x05607550u}, {0x44a397eu, {0xc5,0xfb,0x10,0x05}, 0x0a31811eu, 0x0560733au},
  {0x44a3b94u, {0xc5,0xfb,0x10,0x05}, 0x0a317f08u, 0x05607124u}, {0x44a3daau, {0xc5,0xfb,0x10,0x05}, 0x0a317cf2u, 0x05606f0eu},
  {0x853ec26u, {0xc5,0xfb,0x10,0x0d}, 0x0627ce76u, 0x0156c092u}, {0x853ee73u, {0xc5,0xfb,0x10,0x0d}, 0x0627cc29u, 0x0156be45u},
  {0x853f0c0u, {0xc5,0xfb,0x10,0x0d}, 0x0627c9dcu, 0x0156bbf8u}, {0x853f30du, {0xc5,0xfb,0x10,0x0d}, 0x0627c78fu, 0x0156b9abu},
  {0x853f55au, {0xc5,0xfb,0x10,0x0d}, 0x0627c542u, 0x0156b75eu}, {0x853f7a7u, {0xc5,0xfb,0x10,0x0d}, 0x0627c2f5u, 0x0156b511u},
};
/* the UI sites as one list (5a getters, 5b root layout, 5c render scale rel32) */
static const struct fix_ui { uint32_t rva; uint8_t len, old[9], neu[9]; } UI5[7] = {
  {0x1963f30u, 6, {0x8b, 0x05, 0x2a, 0xa3, 0x3e, 0x0b}, {0xb8, 0x00, 0x0f, 0x00, 0x00, 0xc3}},               /* mov eax,3840; ret */
  {0x1963f40u, 6, {0x8b, 0x05, 0x1e, 0xa3, 0x3e, 0x0b}, {0xb8, 0x70, 0x08, 0x00, 0x00, 0xc3}},               /* mov eax,2160; ret */
  {0x1c8ac97u, 7, {0x44, 0x8b, 0x2d, 0xc2, 0x35, 0x0c, 0x0b}, {0x41, 0xbd, 0x00, 0x0f, 0x00, 0x00, 0x90}},   /* mov r13d,3840 */
  {0x1c8acb2u, 6, {0x8b, 0x05, 0xac, 0x35, 0x0c, 0x0b},       {0xb8, 0x70, 0x08, 0x00, 0x00, 0x90}},         /* mov eax,2160 */
  {0x1c8b12au, 7, {0x44, 0x8b, 0x25, 0x2f, 0x31, 0x0c, 0x0b}, {0x41, 0xbc, 0x00, 0x0f, 0x00, 0x00, 0x90}},   /* mov r12d,3840 */
  {0x1c8b145u, 6, {0x8b, 0x05, 0x19, 0x31, 0x0c, 0x0b},       {0xb8, 0x70, 0x08, 0x00, 0x00, 0x90}},         /* mov eax,2160 */
  {0x1c8a400u, 9, {0xc4, 0xe2, 0x79, 0x18, 0x05, 0xd3, 0xfe, 0xfe, 0x07}, {0xc4, 0xe2, 0x79, 0x18, 0x05, 0xe3, 0x15, 0xff, 0x07}},   /* vbroadcastss [1.0] -> [2/3] */
};
static int ui_check(pid_t pid) {   /* 0 = all stock */
  uint8_t cur[9]; uint32_t rel, k23 = 0;
  for (int i = 0; i < 12; i++)
    if (kernel_proc_copyout(pid, BASE + VP[i].rva, cur, 8) || memcmp(cur, VP[i].op, 4) || (memcpy(&rel, cur + 4, 4), rel != VP[i].old)) return -1 - i;
  for (int i = 0; i < 7; i++)
    if (kernel_proc_copyout(pid, BASE + UI5[i].rva, cur, UI5[i].len) || memcmp(cur, UI5[i].old, UI5[i].len)) return -20 - i;
  if (kernel_proc_copyout(pid, BASE + 0x9c7b9ecu, &k23, 4) || k23 != 0x3f2aaaabu) return -30;   /* the game's 2/3 */
  return 0;
}
static int ui_write(pid_t pid) {
  int i, j, rc = 0; uint8_t chk[9];
  for (i = 0; i < 12 && !rc; i++)
    if (write_code(pid, BASE + VP[i].rva + 4, &VP[i].neu, 4) || kernel_proc_copyout(pid, BASE + VP[i].rva + 4, chk, 4) || memcmp(chk, &VP[i].neu, 4)) rc = -1 - i;
  for (j = 0; j < 7 && !rc; j++)
    if (write_code(pid, BASE + UI5[j].rva, UI5[j].neu, UI5[j].len) || kernel_proc_copyout(pid, BASE + UI5[j].rva, chk, UI5[j].len) || memcmp(chk, UI5[j].neu, UI5[j].len)) rc = -20 - j;
  if (rc) {   /* put back everything attempted (the failed site included) */
    for (int q = 0; q < i; q++) write_code(pid, BASE + VP[q].rva + 4, &VP[q].old, 4);
    for (int q = 0; q < j; q++) write_code(pid, BASE + UI5[q].rva, UI5[q].old, UI5[q].len);
  }
  return rc;
}
#endif
static int apply_saida(pid_t pid) {   /* frozen, before the swapchain exists: 1440 = applied, 0 = left 4K */
  static const uint32_t OUT_RVA[3] = {0x3f73db4u, 0x3f73dc9u, 0x3f73dd7u};   /* mov eax,[rbx+0xe10] / mov eax,[rbx+0xe14] / mov ecx,[rbx+0xe14] */
  static const uint8_t OUT_ORIG[3][6] = {{0x8b, 0x83, 0x10, 0x0e, 0, 0}, {0x8b, 0x83, 0x14, 0x0e, 0, 0}, {0x8b, 0x8b, 0x14, 0x0e, 0, 0}};
  static const uint8_t S1[6] = {0x8b, 0x88, 0x08, 0x06, 0, 0}, S2[6] = {0x8b, 0x90, 0x0c, 0x06, 0, 0};   /* render-size callback */
  static const uint8_t C1[7] = {0x0f, 0x45, 0x88, 0xf0, 0x05, 0, 0}, C2[7] = {0x0f, 0x45, 0x90, 0xf4, 0x05, 0, 0};
  static const uint8_t NOP7[7] = {0x0f, 0x1f, 0x80, 0, 0, 0, 0};
#ifdef NATIVO_DEFAULT
  const uint32_t w = 2560, h = 1440;
  int nat = read_cfg("nativo", NATIVO_DEFAULT) != 0, filled[2] = {0, 0}, ui = read_cfg("ui_1440", 1) != 0;
  for (int i = 0; i < 3; i++) {
    uint8_t c6[6]; if (kernel_proc_copyout(pid, BASE + OUT_RVA[i], c6, 6) || memcmp(c6, OUT_ORIG[i], 6)) { fprintf(g_log, "saida 1440p: local %d diferente, saida 4K\n", i); return 0; }
  }
  if (nat) { int rc = modetab_check(pid, filled);
    if (rc) { fprintf(g_log, "1440p nativo: tabela de modos de video diferente (rc=%d), fica a saida 1440p sem ela\n", rc); nat = 0; } }
  if (nat && ui) { int rc = ui_check(pid);
    if (rc) { fprintf(g_log, "1440p nativo: viewports/HUD com bytes diferentes (rc=%d): ficam como vem\n", rc); ui = 0; } }
  int cb = read_cfg("saida_cb", nat ? 0 : 1) != 0;   /* native (as run f): the callback stays stock */
#else
  const uint32_t w = 2560, h = 1440; int cb = read_cfg("saida_cb", 1) != 0;
  for (int i = 0; i < 3; i++) {
    uint8_t c6[6]; if (kernel_proc_copyout(pid, BASE + OUT_RVA[i], c6, 6) || memcmp(c6, OUT_ORIG[i], 6)) { fprintf(g_log, "saida 1440p: local %d diferente, saida 4K\n", i); return 0; }
  }
#endif
  if (cb) {
    uint8_t a[6], b[6], c[7], d[7];
    if (kernel_proc_copyout(pid, BASE + 0x64fe33f, a, 6) || kernel_proc_copyout(pid, BASE + 0x64fe352, b, 6) ||
        kernel_proc_copyout(pid, BASE + 0x64fe368, c, 7) || kernel_proc_copyout(pid, BASE + 0x64fe375, d, 7) ||
        memcmp(a, S1, 6) || memcmp(b, S2, 6) || memcmp(c, C1, 7) || memcmp(d, C2, 7)) { fprintf(g_log, "saida 1440p: callback diferente, fica como vem\n"); cb = 0; }
  }
  for (int i = 0; i < 3; i++) {
    uint32_t v = i == 0 ? w : h; uint8_t p[6] = {(uint8_t)(i == 2 ? 0xb9 : 0xb8), 0, 0, 0, 0, 0x90}; memcpy(p + 1, &v, 4);
    if (write_code(pid, BASE + OUT_RVA[i], p, 6)) {   /* a partial write would leave width and height mismatched: undo */
      for (int j = 0; j < i; j++) write_code(pid, BASE + OUT_RVA[j], OUT_ORIG[j], 6);
      fprintf(g_log, "saida 1440p: escrita %d falhou, saida 4K\n", i); return 0;
    }
  }
#ifdef NATIVO_DEFAULT
  if (nat) {   /* after the output sites (a failed table write leaves the run c setup: output 1440p, display 4K) */
    int rc = modetab_write(pid, filled, w, h);
    if (rc) { fprintf(g_log, "1440p nativo: escrita da tabela falhou (rc=%d), desfeita: saida 1440p sem ela\n", rc); nat = 0; }
    else fprintf(g_log, "1440p nativo: tabela de modos de video 2560x1440 (constante; ja preenchidas: SDR %s, HDR %s)\n",
                 filled[0] ? "sim" : "nao", filled[1] ? "sim" : "nao");
    g_nativo = nat;
    if (nat && ui) {   /* the viewport loads point at the mode constant: only once it says 2560x1440 */
      int r2 = ui_write(pid);
      if (r2) fprintf(g_log, "1440p nativo: escrita viewports/HUD falhou (rc=%d), desfeita\n", r2);
      else fprintf(g_log, "1440p nativo: 12 viewports de tela -> 2560x1440, HUD/menus em 3840x2160 na escala 2/3 (true-1440p v0.3.0 patches 4 e 5)\n");
    } else if (nat) fprintf(g_log, "1440p nativo: viewports/HUD como vem (ui_1440=0 ou bytes diferentes)\n");
  }
#endif
  if (cb) {   /* mov ecx,[rax+0x608] / mov edx,[rax+0x60c] -> mov ecx,w / mov edx,h; its two "override size" cmovne -> nop */
    uint8_t pa[6] = {0xb9, 0, 0, 0, 0, 0x90}, pb[6] = {0xba, 0, 0, 0, 0, 0x90}; memcpy(pa + 1, &w, 4); memcpy(pb + 1, &h, 4);
    int rc = write_code(pid, BASE + 0x64fe33f, pa, 6) | write_code(pid, BASE + 0x64fe352, pb, 6) |
             write_code(pid, BASE + 0x64fe368, NOP7, 7) | write_code(pid, BASE + 0x64fe375, NOP7, 7);
    fprintf(g_log, "saida 1440p: callback de tamanho rc=%d\n", rc);
  }
#ifdef NATIVO_DEFAULT
  fprintf(g_log, "saida 1440p: swapchain 2560x1440 (sites publicados por HSgod), callback %s, %s\n", cb ? "2560x1440" : "como vem",
          g_nativo ? "nativo (tela 1440p)" : "tela 4K");
#else
  fprintf(g_log, "saida 1440p: swapchain 2560x1440 (sites publicados por HSgod), callback %s\n", cb ? "2560x1440" : "como vem");
#endif
  return 1440;
}
/* com o processo congelado: 1 = aplicado, 0 = ainda nao carregado (tentar de novo), <0 = desistir */
static int try_patch(pid_t pid) {
  uint8_t cur[10]; uint64_t created = 0;
  if (kernel_proc_copyout(pid, HEAP_IMM, cur, sizeof cur)) return 0;      /* eboot ainda nao mapeado */
  if (cur[0] == 0 && cur[5] == 0) return 0;
  if (memcmp(cur, STOCK, 10)) {
    fprintf(g_log, "bytes do heap diferentes: "); for (int i = 0; i < 10; i++) fprintf(g_log, "%02x", cur[i]);
    fprintf(g_log, "\n"); return -1;
  }
  if (kernel_proc_copyout(pid, HEAP_CREATED, &created, 8)) return 0;
  if (created) { fprintf(g_log, "tarde demais: heap ja criado (%lu paginas)\n", created); return -2; }
  /* the third-buffer record must be free (zero) before anything is changed: another game patch keeping data there would
   * be overwritten, and would overwrite ours (LPZ PR #12 found one at the old address 0xE7C7F00) */
  { uint8_t rec[0x80]; int used = 0;
    if (kernel_proc_copyout(pid, CAVE_STATE, rec, sizeof rec)) return 0;
    for (size_t i = 0; i < sizeof rec; i++) used |= rec[i];
    if (used) { fprintf(g_log, "registro do 3o buffer (%#llx) em uso por outra coisa: nada aplicado\n", (unsigned long long)CAVE_STATE); return -8; } }
  /* memoria para a frame gen: tirada do POOL PRINCIPAL do jogo (streaming, 6236 MB), como o
   * unlocker faz no base_highres; o heap de render fica no tamanho original (resolucao maior). */
  static const uint32_t POOL_RVAS[10] = {0xc7a3e1u, 0xc7a627u, 0x148f3b7u, 0x64a230eu, 0x67a2cf2u,
                                         0x8480de4u, 0x84811d7u, 0x85443a4u, 0x8b032ecu, 0x8b03968u};
  const uint64_t POOL_STOCK = 0x185c00000ULL, POOL_NEW = POOL_STOCK - POOL_CUT;
  for (int i = 0; i < 10; i++) {
    uint64_t v = 0; kernel_proc_copyout(pid, BASE + POOL_RVAS[i], &v, 8);
    if (v != POOL_STOCK) { fprintf(g_log, "pool: local %d diferente (%#lx)\n", i, v); return -7; }
  }
  int rc = 0;
  for (int i = 0; i < 10 && !rc; i++) {
    rc = write_code(pid, BASE + POOL_RVAS[i], &POOL_NEW, 8);
    uint64_t v = 0; kernel_proc_copyout(pid, BASE + POOL_RVAS[i], &v, 8);
    if (v != POOL_NEW) rc = -1;
  }
  fprintf(g_log, "pool principal: %lu -> %lu MB rc=%d (heap de render original, %u MB)\n",
          POOL_STOCK >> 20, POOL_NEW >> 20, rc, HEAP_PAGES_STOCK / 16);
  if (rc != 0) return -3;
  /* rotina do 3o buffer + troca da chamada do registro */
  uint8_t h[5]; kernel_proc_copyout(pid, CAVE_HOOK, h, 5);
  if (memcmp(h, CAVE_ORIG, 5)) { fprintf(g_log, "chamada do registro diferente: %02x%02x%02x%02x%02x\n", h[0], h[1], h[2], h[3], h[4]); return -5; }
  static const uint8_t zero[0x28];
  kernel_proc_copyin(pid, zero, CAVE_STATE, sizeof zero);
  uint32_t opts = read_hdr_opt() ? 1u : 0u;              /* bit 0: 3o buffer tambem em HDR */
  kernel_proc_copyin(pid, &opts, CAVE_STATE + 0x24, 4);
  fprintf(g_log, "HDR experimental: %s (hdr_mode no config)\n", opts ? "ligado" : "desligado");
  int r1 = write_code(pid, CAVE_ADDR, CAVE_CODE, sizeof CAVE_CODE);
  int r2 = write_code(pid, CAVE_HOOK, CAVE_CALL, 5);
  uint8_t c1[16], c2[5]; kernel_proc_copyout(pid, CAVE_ADDR, c1, 16); kernel_proc_copyout(pid, CAVE_HOOK, c2, 5);
  int ok = !memcmp(c1, CAVE_CODE, 16) && !memcmp(c2, CAVE_CALL, 5);
  fprintf(g_log, "3o buffer: rotina rc=%d gancho rc=%d confere=%d\n", r1, r2, ok);
  if (ok && read_saida() == 1440) g_saida = apply_saida(pid);   /* 1440p swapchain (same frozen moment: before ApplySettings) */
  return ok ? 1 : -6;
}
/* Correcoes do jogo trazidas do FPS Unlocker (leomars32012-cyber) (PPSA38500 01.002.001), so as correcoes:
 *  close_fix   - CE-108255-1 ao fechar o jogo: pula a checagem sincrona SAVEDATAA00/SPACECHECK00.dat
 *  weather_fix - devolve a variacao de clima
 * Cada trecho so e escrito se estiver com os bytes originais; se ja estiver corrigido (pelo desbloqueador),
 * fica como esta. Grupo com bytes desconhecidos ou misturados: nao mexe. */
struct fix_site { uint32_t rva; uint8_t len; uint8_t orig[20], patch[20]; };
static const struct fix_site CLOSE_FIX[] = {
  {0x65742c0u, 7, {0x48,0x8d,0x9d,0x54,0xfe,0xff,0xff}, {0x31,0xdb,0xe9,0x49,0x04,0x00,0x00}},   /* lea rbx,[rbp-0x1ac] -> xor ebx,ebx; jmp */
};
static const struct fix_site WEATHER_FIX[] = {
  {0x14e749fu, 4, {0x41,0x8b,0x0c,0x90}, {0x89,0xd1,0x66,0x90}},
  {0x14e744du, 3, {0x8d,0x42,0xff}, {0x8d,0x42,0x72}},
  {0x14e7445u, 4, {0x41,0x8b,0x04,0x90}, {0x89,0xd0,0x66,0x90}},
  {0x14e7439u, 5, {0x4c,0x8b,0x44,0xfe,0x08}, {0x0f,0x1f,0x44,0x00,0x00}},
  {0x14e7435u, 4, {0x41,0x89,0x57,0x08}, {0x0f,0x1f,0x40,0x00}},
  {0x14e742cu, 6, {0x44,0x0f,0xb7,0x4c,0xfe,0x10}, {0x41,0xb9,0xb5,0x00,0x00,0x00}},
  {0x14e7421u, 9, {0x48,0x8b,0x74,0xd6,0x08,0x48,0x8d,0x3c,0xbf}, {0x6b,0xc0,0x43,0x66,0x0f,0x1f,0x44,0x00,0x00}},
};
/* graficos para a frame gen (enderecos do jogo 01.002.001; so aplica se o original bater):
 *   motion blur desligado (o borrao estraga o quadro gerado), sombras e volumetricos mais leves (folga de GPU
 *   para a frame gen manter os 30 FPS do jogo). Achados publicados pelo FPS Unlocker (leomars32012-cyber). */
static const struct fix_site MB_FIX[] = {
  {0x4067792u, 6, {0x8a,0x80,0x28,0x05,0x00,0x00}, {0x30,0xc0,0x90,0x90,0x90,0x90}},   /* motion blur: mov al,[rax+0x528] -> xor al,al */
  {0x64bbf36u, 6, {0x8a,0x80,0x28,0x05,0x00,0x00}, {0x30,0xc0,0x90,0x90,0x90,0x90}},   /* motion blur (2o) */
};
/* vignette (bordas escurecidas ao dirigir/mirar): os 2 pontos achados pelo FPS Unlocker (leomars32012-cyber). Em HDR o escurecido fica
 * bem mais evidente. "no_vignette=0" no config do LPZ deixa como o jogo vem. */
static const struct fix_site VIG_FIX[] = {
  {0x00a722afu, 6, {0x0f,0x85,0xa3,0x00,0x00,0x00}, {0xe9,0xa4,0x00,0x00,0x00,0x90}},
  {0x00a724cdu, 6, {0x0f,0x85,0x30,0x01,0x00,0x00}, {0xe9,0x31,0x01,0x00,0x00,0x90}},
};
/* modo Performance (padrao; menu: Graphics): sombras e volumetricos mais leves. Native: como o jogo vem */
static const struct fix_site GFX_FIX[] = {
  {0x3f74417u, 6, {0x8b,0x83,0x64,0x0c,0x00,0x00}, {0xb8,0x01,0x00,0x00,0x00,0x90}},   /* sombras: mapa tier 1 (1280) */
  {0x3f741b9u, 6, {0x8b,0x83,0xa8,0x0d,0x00,0x00}, {0x31,0xc0,0x90,0x90,0x90,0x90}},   /* volumetricos (raymarch) tier 0 */
  {0x3f741c5u, 6, {0x8b,0x83,0xa4,0x0d,0x00,0x00}, {0x31,0xc0,0x90,0x90,0x90,0x90}},   /* volumetricos (luz) tier 0 */
};
/* resolucao interna: TAA2U::Update() vira "escala fixa" (18 bytes): mov eax,<escala>; mov [rdi+0x90],eax;
 * mov [rdi+0x94],eax; ret. A frame gen foi feita para 60% (2304x1296 numa saida 4K). */
static struct fix_site g_res_fix = {0x62eadc0u, 18,
  {0xc4,0xe2,0x79,0x18,0x05,0x23,0x0c,0x99,0x03,0xc5,0xf8,0x13,0x87,0x90,0x00,0x00,0x00,0xc3}, {0}};
static int read_res_pct(void) {   /* "res_pct=" no config do LPZ (menu: Render resolution); padrao 60 */
  int v = 60; FILE *c = fopen("/data/lpz/config.txt", "r");
  if (c) { char l[128]; while (fgets(l, sizeof l, c)) if (!strncmp(l, "res_pct=", 8)) v = atoi(l + 8); fclose(c); }
  return v >= 50 && v <= 67 ? v : 60;
}
static int read_native_gfx(void) {   /* (30/11) padrao: graficos como o jogo vem (muita gente ja usa outros patches).
   * "gfx_leve=1" no config do LPZ liga sombras e volumetricos mais leves. (A chave antiga graficos_nativos e ignorada.) */
  int v = 1; FILE *c = fopen("/data/lpz/config.txt", "r");   /* padrao: ligado (folga de GPU para a frame gen); o menu desliga */
  if (c) { char l[128]; while (fgets(l, sizeof l, c)) if (!strncmp(l, "gfx_leve=", 9)) v = atoi(l + 9); fclose(c); }
  return v == 0;
}
static void build_res_fix(int pct) {
  float f = pct / 100.0f; uint32_t b; memcpy(&b, &f, 4);
  static const uint8_t tail[13] = {0x89,0x87,0x90,0x00,0x00,0x00, 0x89,0x87,0x94,0x00,0x00,0x00, 0xc3};
  g_res_fix.patch[0] = 0xb8; memcpy(g_res_fix.patch + 1, &b, 4); memcpy(g_res_fix.patch + 5, tail, 13);
}
static void apply_fix_group(pid_t pid, const struct fix_site *s, int n, const char *name) {
  int orig = 1, done = 1; uint8_t cur[sizeof s->orig];   /* mesmo tamanho dos bytes guardados (antes 10: o de 18 estourava) */
  for (int i = 0; i < n; i++) {
    if (s[i].len > sizeof cur) { fprintf(g_log, "%s: tamanho invalido\n", name); return; }
    if (kernel_proc_copyout(pid, BASE + s[i].rva, cur, s[i].len)) { fprintf(g_log, "%s: leitura falhou\n", name); return; }
    if (memcmp(cur, s[i].orig, s[i].len)) orig = 0;
    if (memcmp(cur, s[i].patch, s[i].len)) done = 0;
  }
  if (done) { fprintf(g_log, "%s: ja estava aplicada\n", name); return; }
  if (!orig) { fprintf(g_log, "%s: bytes diferentes do esperado, nao aplicada\n", name); return; }
  int rc = 0;
  for (int i = 0; i < n && !rc; i++) {
    rc = write_code(pid, BASE + s[i].rva, s[i].patch, s[i].len);
    if (!rc && (kernel_proc_copyout(pid, BASE + s[i].rva, cur, s[i].len) || memcmp(cur, s[i].patch, s[i].len))) rc = -1;
  }
  fprintf(g_log, "%s: aplicada rc=%d\n", name, rc);
}
int main(void) {
  mkdir("/data/lpz", 0777);
  rename("/data/lpz/boot3.txt", "/data/lpz/boot3_anterior.txt");   /* keep the last launch's log: this one waits for the next */
  g_log = fopen("/data/lpz/boot3.txt", "w"); if (!g_log) return 1;
  setvbuf(g_log, NULL, _IONBF, 0);
  fprintf(g_log, "lpz framegen boot3 %s: esperando o jogo abrir\n", LPZ_VERSION);
  if (find_game() > 0) { fprintf(g_log, "o jogo ja esta aberto: feche e rode de novo\n"); fclose(g_log); notify("LPZ Framegen: close the game and run again"); return 1; }
#ifndef WAIT_FOREVER
  notify("LPZ Framegen: ready. Start the game");
#endif
  long start = ms_now(); pid_t pid = -1;
#ifdef WAIT_FOREVER
  for (;;) { pid = find_game(); if (pid > 0) break; usleep(2000); }   /* modo automatico: espera o jogo para sempre */
#else
  while (ms_now() - start < 600000) { pid = find_game(); if (pid > 0) break; usleep(1000); }
#endif
  if (pid <= 0) { fprintf(g_log, "o jogo nao abriu em 10 min\n"); fclose(g_log); notify("LPZ Framegen: timed out"); return 1; }
  fprintf(g_log, "pid=%d achado em %ld ms\n", pid, ms_now() - start);
  int r = 0, tries = 0;
  int idle = 0;
  for (; tries < 5000; tries++) {                       /* ate ~5 s de tentativas */
    /* while the game is still being created (eboot not mapped yet) only LOOK at its memory: stopping and resuming a
     * process that is still loading, 1000 times a second, is the likeliest cause of the console hanging at game launch.
     * The process is frozen once, when its code is there and the patch can go in. */
    uint8_t pr[10];
    if (kernel_proc_copyout(pid, HEAP_IMM, pr, sizeof pr) || (pr[0] == 0 && pr[5] == 0)) { idle++; usleep(1000); continue; }
    int frozen = !kill(pid, SIGSTOP);
    r = try_patch(pid);
    if (frozen) kill(pid, SIGCONT);
    if (r != 0) break;
    usleep(1000);
  }
  fprintf(g_log, "resultado=%d tentativas=%d (sem congelar, esperando o eboot: %d)\n", r, tries, idle);
  if (r != 0) { int frozen = !kill(pid, SIGSTOP);         /* correcoes do jogo (do desbloqueador) */
    apply_fix_group(pid, CLOSE_FIX, 1, "close_fix (fechar o jogo)");
    apply_fix_group(pid, WEATHER_FIX, 7, "weather_fix (clima)");
    apply_fix_group(pid, MB_FIX, 2, "motion blur");
    if (read_no_vignette()) apply_fix_group(pid, VIG_FIX, 2, "vignette (bordas escuras)");
    else fprintf(g_log, "vignette: como o jogo vem (no_vignette=0)\n");
    if (read_native_gfx()) fprintf(g_log, "graficos: como o jogo vem (gfx_leve=1 no config liga sombras e volumetricos leves)\n");
    else apply_fix_group(pid, GFX_FIX, 3, "graficos (sombras, volumetricos)");
#ifdef NATIVO_DEFAULT
    if (g_saida == 1440 && g_nativo) {   /* native 1440p: res_1440 = % of the 2560x1440 output, 50..100 */
      /* without res_1440 the menu's Render resolution decides, as the same render size as at 4K: res_pct x 1.5 (60% of 4K =
       * 2304x1296 = 90%, 67% = full 2560x1440). p29: native 1.0 + frame gen put the game at 36.7 ms (57-82% late) */
      int p = read_cfg("res_1440", -1); if (p < 50 || p > 100) { p = read_res_pct() * 3 / 2; if (p > 100) p = 100; }
      build_res_fix(p); fprintf(g_log, "resolucao interna (1440p nativo): %d%% = %dx%d (res_1440)\n", p, 2560 * p / 100, 1440 * p / 100);
      apply_fix_group(pid, &g_res_fix, 1, "resolucao interna (TAA2U)");
    } else
#endif
    if (g_saida == 1440) {   /* 1440p swapchain: the scene scale stays the game's 2/3 (2560x1440) unless res_1440 asks lower */
      int p = read_cfg("res_1440", 67);
      if (p >= 50 && p < 67) { build_res_fix(p); fprintf(g_log, "resolucao interna (saida 1440p): %d%% (res_1440)\n", p);
                               apply_fix_group(pid, &g_res_fix, 1, "resolucao interna (TAA2U)"); }
      else fprintf(g_log, "resolucao interna (saida 1440p): como o jogo vem, 2/3 = 2560x1440 (acima de 2/3 o jogo cai)\n");
    } else {
    int pct = read_res_pct(); build_res_fix(pct);
    fprintf(g_log, "resolucao interna: %d%%\n", pct);
    apply_fix_group(pid, &g_res_fix, 1, "resolucao interna (TAA2U)");
    }
    if (frozen) kill(pid, SIGCONT); }
  fclose(g_log);
#ifdef NATIVO_DEFAULT
  notify(r != 1 ? "LPZ Framegen: not applied, see heap.txt" : g_saida == 1440 ? (g_nativo ? "LPZ Framegen: third buffer + 128 MB pool ready, native 1440p"
                                                                                                     : "LPZ Framegen: third buffer + 128 MB pool ready, 1440p output")
                                                                                 : "LPZ Framegen: third buffer + 128 MB pool ready");
#else
  notify(r != 1 ? "LPZ Framegen: not applied, see heap.txt" : g_saida == 1440 ? "LPZ Framegen: third buffer + 128 MB pool ready, 1440p output"
                                                                                 : "LPZ Framegen: third buffer + 128 MB pool ready");
#endif
  return r == 1 ? 0 : 1;
}
