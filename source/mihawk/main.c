/* Menoli mihawk - injetor do MihawkGen no jogo.
 * MODE=1 (foto): roda a rede uma vez e salva em /data/lpz/mh/ as entradas (960x540), o quadro
 *                gerado (1920x1080) e o fluxo/mascara do ultimo bloco, para comparar com o PC.
 * MODE=2 (ao vivo): frame gen na tela por DUR segundos.
 * Log: /data/lpz/mihawk.txt */
#include <signal.h>
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <time.h>
#include <ps5/kernel.h>
#include "state.h"
#include "pipe.h"
#include "blob_bin.h"
#include "blob_off.h"
#include "font_bin.h"
#ifndef MODE
#define MODE 1
#endif
#define DUR 30
#ifndef NPASS_FOTO
#define NPASS_FOTO 99
#endif
_Static_assert(MP_OFF_STREAM == MH_OFF_STREAM, "stream");
extern const unsigned char WEIGHTS[];
extern const unsigned int WEIGHTS_LEN;

typedef struct { uint32_t app_id; uint64_t u1; uint32_t app_type; char title_id[10]; char u2[0x3c]; } app_info_t;
int sceKernelGetAppInfo(pid_t pid, app_info_t *info);
int sceNotificationSend(int userId, bool isLogged, const char *payload);
#ifndef LPZ_VERSION
#define LPZ_VERSION "v1.2"
#endif
static void notify(const char *msg) {
  char buf[512];
  char mv[300]; if (!strncmp(msg, "LPZ Framegen", 12)) { snprintf(mv, sizeof mv, "LPZ Framegen " LPZ_VERSION "%s", msg + 12); msg = mv; }   /* versao em toda notificacao */
  snprintf(buf, sizeof buf, "{\"rawData\":{\"viewTemplateType\":\"InteractiveToastTemplateB\",\"channelType\":\"Downloads\",\"useCaseId\":\"IDC\",\"toastOverwriteType\":\"No\",\"isImmediate\":true,\"priority\":100,\"viewData\":{\"message\":{\"body\":\"%s\"}},\"platformViews\":{}},\"createdDateTime\":\"2026-01-01T00:00:00.000Z\",\"expirationDuration\":0,\"queueType\":\"NotificationQueue\",\"viewTemplateType\":\"InteractiveToastTemplateB\",\"localNotificationId\":\"lpzfg\"}", msg);
  sceNotificationSend(0xFE, true, buf);
}
#include "menu_logic.h"
/* ---- v1.2: "Report a problem": manda o log unico (/data/lpz/LPZ_LOG.txt) para o desenvolvedor pelo ntfy.sh (HTTP simples,
 * anexo; so quando a pessoa aperta no menu). Devolve o codigo do report (0 = falhou). */
#include <netdb.h>
#include <sys/socket.h>
#include <netinet/in.h>
/* Topico do report: so na build oficial (report_topic.h e privado, fora do repositorio; modelo em report_topic.h.example).
 * No binario ele fica embaralhado (XOR), para nao aparecer num "strings". Sem o arquivo, o Report fica desligado. */
#if __has_include("report_topic.h")
#include "report_topic.h"
#endif
#ifdef LPZ_REPORT_TOPIC
#define LPZ_HAS_REPORT 1
static const char *report_topic(void) {
  static char t[64]; static const volatile char key[] = "LPZ-ntfy-2026"; const char *src = LPZ_REPORT_TOPIC_X;   /* volatile: o compilador nao desembaralha em tempo de compilacao */ size_t n = sizeof LPZ_REPORT_TOPIC_X - 1;
  for (size_t i = 0; i < n && i < sizeof t - 1; i++) t[i] = (char)(src[i] ^ key[i % (sizeof key - 1)]);
  t[n < sizeof t ? n : sizeof t - 1] = 0; return t;
}
#else
#define LPZ_HAS_REPORT 0
static const char *report_topic(void) { return ""; }
#endif
#ifndef LPZ_VERSION
#define LPZ_VERSION "v1.2"
#endif
/* ID do jogador: 6 letras/numeros sorteados uma vez e guardados em /data/lpz/id.txt (sem relacao com conta ou console).
 * A pessoa ve no menu e passa para o desenvolvedor; o report leva o mesmo ID no titulo. */
static void player_id_load(void) {
  FILE *i = fopen("/data/lpz/id.txt", "r"); char b[16] = {0};
  if (i) { if (fgets(b, sizeof b, i)) { int n = 0; while (n < 6 && ((b[n] >= 'A' && b[n] <= 'Z') || (b[n] >= '2' && b[n] <= '9'))) n++; if (n == 6) { memcpy(g_player_id, b, 6); g_player_id[6] = 0; fclose(i); return; } } fclose(i); }
  static const char AL[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";   /* sem I, O, 0, 1 (confundem) */
  struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); uint64_t x = (uint64_t)ts.tv_sec * 1000000007ULL ^ (uint64_t)ts.tv_nsec * 2654435761ULL ^ (uint64_t)getpid() << 32;
  for (int n = 0; n < 6; n++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; g_player_id[n] = AL[x & 31]; }
  g_player_id[6] = 0;
  i = fopen("/data/lpz/id.txt", "w"); if (i) { fprintf(i, "%s\n", g_player_id); fclose(i); }
}
static unsigned send_report(FILE *f) {
  if (!LPZ_HAS_REPORT) { fprintf(f, "report: esta build nao envia (sem report_topic.h)\n"); return 0; }
  FILE *lf = fopen("/data/lpz/mihawk.txt", "rb");   /* o log desta sessao */
  if (!lf) { fprintf(f, "report: sem log\n"); return 0; }
  static char body[200000]; size_t n = fread(body, 1, sizeof body, lf); fclose(lf);
  struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
  unsigned code = ((unsigned)ts.tv_sec * 2654435761u ^ (unsigned)ts.tv_nsec) % 0xFFFFFu + 0x10000u;
  struct addrinfo hints, *ai = NULL; memset(&hints, 0, sizeof hints); hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo("ntfy.sh", "80", &hints, &ai) || !ai) { fprintf(f, "report: dns falhou\n"); return 0; }
  int sk = socket(AF_INET, SOCK_STREAM, 0); int ok = 0;
  if (sk >= 0 && !connect(sk, ai->ai_addr, ai->ai_addrlen)) {
    char hdr[512]; uint32_t fw = kernel_get_fw_version();
    int hl = snprintf(hdr, sizeof hdr, "PUT /%s HTTP/1.1\r\nHost: ntfy.sh\r\nFilename: LPZ_LOG_%05X.txt\r\n"
                      "Title: LPZ report %05X ID %s\r\nMessage: " LPZ_VERSION " fw %x.%02x\r\nContent-Type: text/plain\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                      report_topic(), code, code, g_player_id, (fw >> 24) & 0xff, (fw >> 16) & 0xff, n);
    if (send(sk, hdr, hl, 0) == hl) { size_t sent = 0; while (sent < n) { ssize_t w = send(sk, body + sent, n - sent, 0); if (w <= 0) break; sent += (size_t)w; }
      char rsp[64] = {0}; recv(sk, rsp, sizeof rsp - 1, 0); ok = sent == n && !strncmp(rsp + 9, "200", 3);
      fprintf(f, "report %05X: enviado %zu bytes, resposta %.12s\n", code, sent, rsp); }
  } else fprintf(f, "report: conexao falhou\n");
  if (sk >= 0) close(sk); freeaddrinfo(ai);
  return ok ? code : 0;
}
static pid_t find_game(void) {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0}; size_t sz = 0; pid_t found = -1;
  if (sysctl(mib, 4, NULL, &sz, NULL, 0)) return -1;
  void *buf = malloc(sz); if (!buf || sysctl(mib, 4, buf, &sz, NULL, 0)) return -1;
  for (char *p = buf; p < (char *)buf + sz;) { struct kinfo_proc *ki = (struct kinfo_proc *)p; p += ki->ki_structsize;
    app_info_t ai; memset(&ai, 0, sizeof ai);
    if (!sceKernelGetAppInfo(ki->ki_pid, &ai) && !strcmp(ki->ki_comm, "eboot.bin") && strstr(ai.title_id, "38500")) { found = ki->ki_pid; break; } }
  free(buf); return found;
}
static intptr_t sym(pid_t pid, const char *lib, const char *name) {
  uint32_t h = 0; if (kernel_dynlib_handle(pid, lib, &h)) return 0; return kernel_dynlib_dlsym(pid, h, name);
}
#define BASE 0x400000
#ifndef LPZ_VERSION
#define LPZ_VERSION "dev"   /* build.sh passes the git version */
#endif
#define HOOK (BASE + 0x852213b)
static const uint8_t ORIG[5] = {0xe8, 0xd0, 0x70, 0xa4, 0x00};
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

/* ---------------------------------------------------------------- descritores GFX10 */
static uint64_t g_va, g_game[2], g_gen;
static int g_hdr;                  /* o jogo roda em HDR (formato de tela 24) */
static uint32_t g_disp_fmt = 56;   /* buffers de tela: 56 = 8_8_8_8 (SDR, formato 28 do jogo); 50 = 2_10_10_10 (HDR, formato 24) */   /* g_gen: 3o buffer de tela (boot3) */
static uint64_t img_addr(int i) { return g_va + MP_OFF_IMAGES + MP_IMAGES[i].off; }
static void tdesc(uint32_t *d, uint64_t addr, uint32_t w, uint32_t h, uint32_t layers, uint32_t fmt, uint32_t sw) {
  d[0] = (uint32_t)(addr >> 8);
  d[1] = ((uint32_t)(addr >> 40) & 0xff) | (fmt << 20) | (((w - 1) & 3u) << 30);
  d[2] = ((w - 1) >> 2) | ((h - 1) << 14) | 0x80000000u;     /* ALTURA no bit 14 (como o ps5vk) */
  d[3] = 0xfacu | (sw << 20) | ((layers > 1 ? 13u : 9u) << 28);
  d[4] = layers > 1 ? layers - 1 : 0; d[5] = 0x00400000u; d[6] = 0; d[7] = 0;   /* nivel unico */
}
static void image_desc(uint32_t *d, int img, int k) {
  if (img == MP_GAME_PREV || img == MP_GAME_CUR) {             /* buffer de tela do jogo: 4K, R_X */
    uint64_t a = img == MP_GAME_PREV ? g_game[1 - k] : g_game[k];
    tdesc(d, a, 3840, 2160, 1, g_disp_fmt, 27);
  } else if (img == MP_IMG_OUT) {                                /* 3o buffer de tela (nosso) */
    tdesc(d, g_gen, 3840, 2160, 1, g_disp_fmt, 27);
  } else {
    const struct mp_image *im = &MP_IMAGES[img];
    /* HDR: as nossas imagens de cor guardam o que os buffers de tela guardam, entao sao de 10 bits tambem (mesmo tamanho;
     * vale o formato do descritor). As fotos continuam em 8 bits: sao lidas no PC. */
    uint32_t fmt = im->fmt;
    if (g_hdr && fmt == 56 && img != MP_IMG_SNAP0 && img != MP_IMG_SNAP1) fmt = g_disp_fmt;
    tdesc(d, img_addr(img), im->w, im->h, im->layers, fmt, 0);
  }
}
/* tabela de um passe: S = 0x60 (T# em +0, S# em +0x50), I = 0x20, B = 0x10 */
static uint32_t build_table(uint32_t *t, const struct mp_pass *p, int k) {
  uint32_t at = 0;
  for (int i = 0; i < p->nbind; i++) {
    uint32_t *d = t + at / 4;
    if (p->type[i] == 'S') {
      image_desc(d, p->img[i], k);
      d[20] = 0x92u; d[21] = 0x00fff000u; d[22] = 0x09500000u; d[23] = 0;      /* sampler linear, clamp */
      at += 0x60;
    } else if (p->type[i] == 'I') {
      image_desc(d, p->img[i], k); at += 0x20;
    } else {
      int ui = p->img[i] == MP_UI_BIND;
      uint64_t w = g_va + (ui ? MP_OFF_UI : MP_OFF_WEIGHTS);
      d[0] = (uint32_t)w; d[1] = (uint32_t)(w >> 32) & 0xffff; d[2] = ui ? 4096 + FONT_LEN : MP_WEIGHTS_BYTES; d[3] = 0x31016facu;
      at += 0x10;
    }
  }
  return at;
}
/* ---------------------------------------------------------------- PM4 */
static uint32_t *sh(uint32_t *at, uint32_t reg, int n, const uint32_t *v) {
  at[0] = 0xc0007600u | ((uint32_t)n << 16); at[1] = (reg - 0xb000u) / 4u;
  for (int i = 0; i < n; i++) at[2 + i] = v[i];
  return at + 2 + n;
}
/* espera tudo antes terminar: RELEASE_MEM (flush) grava val, WAIT_REG_MEM espera val.
 * Os valores sobem ao longo da lista (0x1000, 0x1001...), entao um valor antigo nunca
 * satisfaz a espera, nem de um quadro para o outro. (forma ja provada no gen60/interp) */
static uint32_t *barrier(uint32_t *at, uint64_t mk, uint32_t val) {
  at[0] = 0xc0000000u | (6u << 16) | (0x49u << 8); at[1] = (0x30cu << 12) | (5u << 8) | 20u;
  at[2] = 0x20000000u; at[3] = (uint32_t)mk; at[4] = (uint32_t)(mk >> 32); at[5] = val; at[6] = 0; at[7] = 0; at += 8;
  at[0] = 0xc0053c00u; at[1] = 3u | (1u << 4); at[2] = (uint32_t)mk; at[3] = (uint32_t)(mk >> 32); at[4] = val; at[5] = 0xffffffffu; at[6] = 4;
  return at + 7;
}
static uint32_t *g_push_at;   /* onde os push constants do ultimo passe foram escritos */
static uint32_t *emit_pass(uint32_t *at, int pi, uint64_t table, uint64_t mk, uint32_t val) {
  const struct mp_pass *p = &MP_PASSES[pi];
  const struct mp_kernel *kk = &MP_KERNELS[p->k];
  uint64_t cva = g_va + MP_OFF_CODE + kk->off;
  uint32_t v[16];
  v[0] = 8; v[1] = 8; v[2] = kk->nz;                    at = sh(at, 0xb81c, 3, v);
  v[0] = (uint32_t)(cva >> 8); v[1] = (uint32_t)(cva >> 40); at = sh(at, 0xb830, 2, v);
  v[0] = kk->rsrc1; v[1] = kk->rsrc2;                  at = sh(at, 0xb848, 2, v);
  v[0] = 0; v[1] = 0; v[2] = (uint32_t)table;
  uint32_t n = 3;
  if (p->mode == 1) {                                             /* captura: push = endereco da copia */
    int first = 0; while (MP_PASSES[first].mode != 1) first++;
    int which = pi == first ? 0 : 1;
    uint64_t a = img_addr(which ? MP_IMG_SNAP1 : MP_IMG_SNAP0);
    v[n++] = (uint32_t)a; v[n++] = (uint32_t)(a >> 32);
  } else {
    for (int i = 0; i < p->npush; i++) v[n++] = p->push[i];
  }
  g_push_at = at + 2 + 3;
  at = sh(at, 0xb900, (int)n, v);
  at[0] = 0xc0000000u | (3u << 16) | (0x15u << 8);
  at[1] = p->gx; at[2] = p->gy; at[3] = 1; at[4] = 0x1u | 0x40u | 0x8000u; at += 5;
  at[0] = 0xc0000000u | (0x46u << 8); at[1] = 0x407u; at += 2;
  return barrier(at, mk, val);
}
/* lista de um quadro: k = indice do buffer atual; foto = passes de captura em vez da copia */
static uint32_t g_ov_off[2][3], g_ov_solo[2], g_rc_off[2];
static uint32_t build_stream(uint32_t *w, int k, int foto, int solo) {
  int ovj = 0;
  uint64_t mk = g_va + MP_OFF_MARK;
  uint32_t *at = w, v[4];
  uint32_t val = 0x1000;
  at = barrier(at, mk, val++);                                     /* espera o quadro do jogo */
  v[0] = 0; v[1] = 0; v[2] = 0;                         at = sh(at, 0xb810, 3, v);
  v[0] = 0;                                             at = sh(at, 0xb854, 1, v);
  v[0] = 0;                                             at = sh(at, 0xb8a0, 1, v);
  v[0] = 0xffffffffu; v[1] = 0xffffffffu;               at = sh(at, 0xb858, 2, v);
  v[0] = 0; v[1] = 0;                                   at = sh(at, 0xb864, 2, v);
  v[0] = 0; v[1] = 0; v[2] = 0; v[3] = 0;               at = sh(at, 0xb890, 4, v);
#ifdef ORDER
  static const int order[] = {ORDER};
  for (unsigned oi = 0; oi < (foto ? sizeof order / sizeof order[0] : (unsigned)MP_NPASSES); oi++) {
    int i = foto ? order[oi] : (int)oi;
#else
  for (int i = 0; i < MP_NPASSES; i++) {
#endif
    const struct mp_pass *p = &MP_PASSES[i];
    if (solo != (p->mode == 4)) continue;     /* modo 4: lista "so o jogo" (frame gen desligada) */
    if (p->mode == 1 && !foto) continue;
    if (p->mode == 2 && foto) continue;
#ifndef ORDER
    if (p->mode == 3) continue;
#endif
    uint64_t table = g_va + MP_OFF_TABLES + (uint64_t)k * 0x10000 + (uint64_t)i * 0x300;
    if (foto && i >= NPASS_FOTO && p->mode == 0) continue;
    if (!foto && p->mode == 3) continue;     /* depuracao: so os primeiros passes */
    at = emit_pass(at, i, table, mk, 0x1000 + 1 + (uint32_t)i);
    if (p->k == MP_OVERLAY_K && solo) g_ov_solo[k] = (uint32_t)(g_push_at - w);
    else if (p->k == MP_OVERLAY_K && !foto && ovj < 3) g_ov_off[k][ovj++] = (uint32_t)(g_push_at - w);
    if (p->k == MP_RCAS_K && !foto && !solo) g_rc_off[k] = (uint32_t)(g_push_at - w);
  }
  if (foto) {                                                      /* sinal de fim para o injetor */
    uint64_t m2 = mk + 64;
    at[0] = 0xc0000000u | (6u << 16) | (0x49u << 8); at[1] = (0x30cu << 12) | (5u << 8) | 20u;
    at[2] = 0x20000000u; at[3] = (uint32_t)m2; at[4] = (uint32_t)(m2 >> 32); at[5] = MH_DONE_VALUE; at[6] = 0; at[7] = 0; at += 8;
  }
  return (uint32_t)(at - w);
}
/* envio pela area de passagem: copyin na memoria comum, a rotina no jogo copia para a GPU */
static uint64_t g_stg; static uint32_t g_seq;
static int upload(pid_t pid, uint64_t va, const void *src, uint64_t len, FILE *f, const char *what) {
  uint64_t off = va - g_va, done = 0; int rc = 0;
  while (done < len && !rc) {
    uint64_t n = len - done < MH_STG_SIZE ? len - done : MH_STG_SIZE, n8 = (n + 7) & ~7ULL;
    if (kernel_proc_copyin(pid, (const uint8_t *)src + done, g_stg, n)) { rc = -1; break; }
    uint64_t req[2] = {off + done, n8}; uint32_t seq = ++g_seq;
    kernel_proc_copyin(pid, req, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, copy_off), 16);
    kernel_proc_copyin(pid, &seq, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, copy_seq), 4);
    int w = 0; uint32_t d = 0;
    for (; w < 200; w++) { usleep(10000); kernel_proc_copyout(pid, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, copy_done), &d, 4); if (d == seq) break; }
    if (d != seq) rc = -2;
#ifdef LPZ_NATIVO
    if (d != seq) {   /* no flip ran the copy in 2 s (p29 t=120: the game stalled): cancel the request, or a late copy could
                       * land the NEXT upload's staging data at this request's offset */
      uint32_t dn = 0; kernel_proc_copyout(pid, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, copy_done), &dn, 4);
      kernel_proc_copyin(pid, &dn, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, copy_seq), 4); g_seq = dn;
    }
#endif
    done += n;
  }
  fprintf(f, "envio %-8s %8lu bytes -> %#lx rc=%d\n", what, len, va, rc);
  return rc;
}
static void dump(pid_t pid, uint64_t va, uint64_t len, const char *path) {
  uint8_t *b = malloc(len); if (!b) return;
  if (!kernel_proc_copyout(pid, va, b, len)) { FILE *o = fopen(path, "wb"); if (o) { fwrite(b, 1, len, o); fclose(o); } }
  free(b);
}

#include "lsfg_build.h"
/* ---- menu v1.2: desenha o painel (menu_draw.h) e envia para a GPU so as linhas que mudaram. A imagem vai na memoria do
 * rascunho do MihawkGen (a frame gen fica pausada com o menu aberto); o ovmenu.comp so a mistura no quadro.
 * Ordem: ao abrir, espera a pausa valer (150 ms) antes de escrever; so entao marca a imagem como pronta (UI palavra 2).
 * Ao fechar, a palavra 0 (menu visivel) ja apaga o passe no mesmo quadro em que a frame gen volta. */
static uint32_t g_ovbuf[MD_OW * MD_OH_MAX], g_ovprev[MD_OW * MD_OH_MAX], g_ovtmp[MD_OW * MD_OH_MAX];
static int g_ovimg = -1, g_ov_was_open; static uint64_t g_ov_open_ms;
static int ov_find_img(void) {   /* o passe ovmenu: (alvo, UI = -11, imagem do menu) */
  for (uint32_t i = 0; i < g_lp->npasses; i++) { const struct lp_pass *p = &g_lp->passes[i];
    if (p->nbind == 3 && p->ref[1] == -11 && p->type[2] == 'B' && p->ref[2] >= 0) return p->ref[2]; }
  return -1;
}
static void menu_present(pid_t pid, FILE *f, struct mh_state *s, uint64_t now_ms) {
  /* (30/11) vale em todo pipe que tem o passe ovmenu (MihawkGen + Guard e Lossless + Guard); a imagem tem buffer proprio */
  int img = (s->stage == 5 && s->pipe_kind >= 1 && s->pipe_kind <= LP_NPIPES && g_lp == LP_PIPES[s->pipe_kind - 1]) ? ov_find_img() : -1;
  int on = img >= 0;
  if (on != g_ovmenu || img != g_ovimg) { g_ovmenu = on; g_ovimg = img; g_ov_ready = 0; g_ov_was_open = 0; }
  if (!g_ovmenu) return;
  if (!g_menu_open) { if (g_ov_ready) g_ov_ready = 0; g_ov_was_open = 0; return; }
  if (!g_ov_was_open) { g_ov_was_open = 1; g_ov_open_ms = now_ms; memset(g_ovprev, 0xff, sizeof g_ovprev); g_ov_dirty = 1; }
  if (now_ms - g_ov_open_ms < 150 || !g_ov_dirty) return;
  g_ov_dirty = 0;
  struct md_view v; menu_view(&v);
  int h = md_render(g_ovtmp, MD_OW, MD_OH_MAX, &v);
  int off = (MD_OH_MAX - h) / 2; if (off < 0) off = 0;
  memset(g_ovbuf, 0, sizeof g_ovbuf);
  memcpy(g_ovbuf + (size_t)off * MD_OW, g_ovtmp, (size_t)(h + off <= MD_OH_MAX ? h : MD_OH_MAX - off) * MD_OW * 4);
  int y0 = -1, y1 = -1;
  for (int y = 0; y < MD_OH_MAX; y++) if (memcmp(g_ovbuf + (size_t)y * MD_OW, g_ovprev + (size_t)y * MD_OW, MD_OW * 4)) { if (y0 < 0) y0 = y; y1 = y; }
  if (y0 >= 0) {
    size_t a = (size_t)y0 * MD_OW, n = (size_t)(y1 - y0 + 1) * MD_OW;
    if (upload(pid, lp_img_addr(g_ovimg) + a * 4, g_ovbuf + a, n * 4, f, "menu") == 0) memcpy(g_ovprev + a, g_ovbuf + a, n * 4);
    else g_ov_dirty = 1;
  }
  if (!g_ov_ready) { g_ov_ready = 1; ui_push(pid); }
}
/* contador de FPS: mede no segundo que passou e le /data/lpz/config.txt (fps_na_tela=0|1) */
static uint64_t g_lc, g_lg, g_lt;
static void ov_update(pid_t pid, struct mh_state *s) {
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  uint64_t now = (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
  uint32_t on = (uint32_t)g_set.fps;
  if (g_lt && now > g_lt) {
    double dt = (now - g_lt) / 1e6;
    /* mesma ordem da struct: ov_on, ov_real10, ov_tela10 */
    uint32_t v[3] = {on, (uint32_t)((s->calls - g_lc) * 10.0 / dt + 0.5), (uint32_t)((s->calls - g_lc + s->gen_frames - g_lg) * 10.0 / dt + 0.5)};
    kernel_proc_copyin(pid, v, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, ov_on), sizeof v);
  }
  g_lc = s->calls; g_lg = s->gen_frames; g_lt = now;
}
/* diagnostico de ritmo: intervalos entre entregas do jogo e estado da fila de exibicao */
static double g_tsc_mhz;
static uint64_t rd_tsc(void) { uint32_t lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((uint64_t)hi << 32) | lo; }
static void pace_report(FILE *f, struct mh_state *s) {
  if (!g_tsc_mhz) { uint64_t a = rd_tsc(); usleep(200000); g_tsc_mhz = (rd_tsc() - a) / 200000.0; }
  uint32_t n = s->ring_i < 32 ? s->ring_i : 32, i0 = s->ring_i - n;
  if (n < 3) return;
  char ln[1600]; int k = snprintf(ln, sizeof ln, "ritmo (ms entre entregas):");
  for (uint32_t j = 1; j < n; j++) {
    uint32_t a = (i0 + j - 1) & 31, b = (i0 + j) & 31;
    k += snprintf(ln + k, sizeof ln - k, " %.1f", (s->ring[b].tsc - s->ring[a].tsc) / g_tsc_mhz / 1000.0);
  }
  fprintf(f, "%s\n", ln);
  k = snprintf(ln, sizeof ln, "fila: trocas/entrega,pendentes,tela:");
  for (uint32_t j = 1; j < n; j++) {
    uint32_t a = (i0 + j - 1) & 31, b = (i0 + j) & 31;
    k += snprintf(ln + k, sizeof ln - k, " %lu,%u,%u", s->ring[b].flips - s->ring[a].flips, s->ring[b].pending, s->ring[b].curbuf);
  }
  fprintf(f, "%s\n", ln);
  k = snprintf(ln, sizeof ln, "limitador fila_max=%d: espera_us,pend_depois,gcq:", s->fila_max);
  for (uint32_t j = 1; j < n; j++) { uint32_t b = (i0 + j) & 31; k += snprintf(ln + k, sizeof ln - k, " %u,%u,%u", s->ring[b].wait_us, s->ring[b].pend_after, s->ring[b].gcq); }
  fprintf(f, "%s\n", ln);
  fprintf(f, "limitador: esperas=%lu media_us=%lu estouros=%lu  60Hz de novo=%d (chamadas %d)\n", s->lat_waits, s->lat_waits ? s->lat_wait_us / s->lat_waits : 0, s->lat_timeouts, s->rate_fix, s->rate_set);
  k = snprintf(ln, sizeof ln, "ms entre trocas exibidas:");
  for (uint32_t j = 1; j < n; j++) {
    uint32_t a = (i0 + j - 1) & 31, b = (i0 + j) & 31;
    if (s->ring[b].last_flip_tsc != s->ring[a].last_flip_tsc)
      k += snprintf(ln + k, sizeof ln - k, " %.1f", (s->ring[b].last_flip_tsc - s->ring[a].last_flip_tsc) / g_tsc_mhz / 1000.0);
  }
  fprintf(f, "%s\n", ln);
}
/* contador continuo de tropecos: entrega do jogo que nao virou exatamente 2 trocas na tela (com a frame gen ligada,
 * cada quadro do jogo = gerado + real; 3 + 1 = um quadro 50 ms e o seguinte 16,7 ms). Relatorio a cada 30 s. */
static uint32_t g_tr_last; static uint64_t g_tr_n, g_tr_bad;
/* detalhe de cada tropeco (para achar a causa): ate 40 linhas por relatorio de 30 s, em /data/lpz/tropecos.txt
 *   jogo_ms  = intervalo entre esta entrega do jogo e a anterior (33,3 = normal; maior = o proprio jogo atrasou)
 *   antes_ms = o intervalo da entrega anterior;  trocas = trocas na tela entre as duas (2 = certo)
 *   pend/pos = quadros pendentes na fila ao chegar / depois do limitador;  espera = us que o limitador segurou
 *   gcq      = estado da fila de comandos do jogo;  tela = buffer na tela */
static FILE *g_trf; static uint32_t g_trf_lines, g_dbl_last;
/* tempo do jogo entre entregas, separado por frame gen [0] desligada / [1] ligada: total, atrasadas (> 34,5 ms) e soma */
static uint64_t g_it_n[2], g_it_late[2]; static double g_it_sum[2], g_it_max[2];
static void trip_sample(struct mh_state *s) {
  if (s->ring_i < 3) { g_tr_last = s->ring_i; return; }
  if (!g_tsc_mhz) { uint64_t a0 = rd_tsc(); usleep(200000); g_tsc_mhz = (rd_tsc() - a0) / 200000.0; }
  uint32_t from = s->ring_i - g_tr_last > 30 ? s->ring_i - 30 : g_tr_last;
  int on = s->fg_on ? 1 : 0;
  for (uint32_t i = from + 1; i < s->ring_i; i++) {
    uint32_t a = (i - 1) & 31, b = i & 31, z = (i - 2) & 31;
    double ms = (s->ring[b].tsc - s->ring[a].tsc) / g_tsc_mhz / 1000.0;
    if (ms > 0 && ms < 200) { g_it_n[on]++; g_it_sum[on] += ms; if (ms > 34.5) g_it_late[on]++; if (ms > g_it_max[on]) g_it_max[on] = ms; }
    if (!on) continue;
    uint64_t d = s->ring[b].flips - s->ring[a].flips;
    g_tr_n++;
    if (d != 2) {
      g_tr_bad++;
      if (g_trf && g_trf_lines < 40) {
        g_trf_lines++;
        fprintf(g_trf, "jogo_ms=%.1f antes_ms=%.1f trocas=%lu pend=%u pos=%u espera=%u gcq=%u tela=%u\n",
                (s->ring[b].tsc - s->ring[a].tsc) / g_tsc_mhz / 1000.0, (s->ring[a].tsc - s->ring[z].tsc) / g_tsc_mhz / 1000.0,
                d, s->ring[b].pending, s->ring[b].pend_after, s->ring[b].wait_us, s->ring[b].gcq, s->ring[b].curbuf);
      }
    }
  }
  g_tr_last = s->ring_i - 1;
}
static void trip_report(FILE *f, int t, struct mh_state *s) {
  for (int k = 0; k < 2; k++) if (g_it_n[k]) {
    fprintf(f, "t=%d tempo do jogo (frame gen %s): media %.1f ms, max %.1f ms, atrasados %.1f%% (%lu de %lu)\n", t, k ? "LIGADA" : "desligada",
            g_it_sum[k] / g_it_n[k], g_it_max[k], 100.0 * g_it_late[k] / g_it_n[k], g_it_late[k], g_it_n[k]);
    g_it_n[k] = g_it_late[k] = 0; g_it_sum[k] = g_it_max[k] = 0;
  }
  if (!g_tr_n) return;
  fprintf(f, "t=%d tropecos: %lu em %lu quadros do jogo (%.1f%%), fila_max=%d, quadros extras: %u\n", t, g_tr_bad / 2, g_tr_n, 100.0 * g_tr_bad / 2 / g_tr_n, s->fila_max, s->dbl_frames - g_dbl_last);
  g_dbl_last = s->dbl_frames;
  if (!g_trf) g_trf = fopen("/data/lpz/tropecos.txt", "w");
  if (g_trf) { fprintf(g_trf, "--- t=%d: %lu de %lu entregas fora de 2 trocas, fila_max=%d\n", t, g_tr_bad, g_tr_n, s->fila_max); fflush(g_trf); }
  g_trf_lines = 0;
  g_tr_n = g_tr_bad = 0;
}
/* publica no estado do jogo as listas (slots) e liga (stage 5) */
static void pipe_publish(pid_t pid, struct mh_state *s) {
#define PUB(field) kernel_proc_copyin(pid, &s->field, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, field), sizeof s->field)
  PUB(slot_words); PUB(slot_ov); PUB(slot_rc); PUB(slot_cap); PUB(off_stream); PUB(off_ui); PUB(nvar); PUB(solo0); PUB(pipe_kind);
  s->dbl_pend_max = g_set.fila > 0 ? (uint32_t)g_set.fila : 4;   /* quadro extra: so com a fila ate o nivel normal */
  PUB(off_dbl); PUB(dbl_words); PUB(dbl_ov); PUB(gen_idx2); PUB(dbl_ticks); PUB(dbl_pend_max); PUB(dbl_on);
  uint32_t z = 0; kernel_proc_copyin(pid, &z, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, hist), 4);
  apply_live(pid); ui_push(pid);
  int32_t st = 5; kernel_proc_copyin(pid, &st, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, stage), 4);
#undef PUB
}
/* modo Lossless (LSFG): codigo, constantes, tabelas (k, h, passe), listas (k, h) + so jogo, fonte, imagem preta */
static int ext_scan(pid_t pid, FILE *f);
static uint32_t g_ext_cnt[2];
static int ext_ready(void) { return g_ext_addr[0] && g_ext_addr[1] && g_ext_cnt[0] >= 30 && g_ext_cnt[1] >= 60; }
/* the game textures must fit the pipe's own vector/depth buffers: the vg_* shaders index them as y * EW + x, so a larger
 * texture would write past them. The 60% pipes (LH50, LG50, MG = Balanced) size them for 2304x1296; the rest for 67%.
 * MG1440 (1440p swapchain) for the game's stock 2/3 scene, 2560x1440. ext_max: the size a pipe takes (the loading
 * screen's provisional texture is 16 lines taller: it may be uploaded, frame gen then waits until the real one fits) */
static void ext_max(const struct lp_pipe *p, uint32_t *w, uint32_t *h) {
  int p60 = p == &LH50 || p == &LG50 || p == &MG;
  *w = p == &MG1440 ? 2560u : p60 ? 2304u : 2580u; *h = p == &MG1440 ? 1440u : p60 ? 1296u : 1452u;
}
static int ext_fits(const struct lp_pipe *p) {
  uint32_t mw, mh; ext_max(p, &mw, &mh);
  return g_ext_w[0] <= mw && g_ext_h[0] <= mh;
}
static int lsfg_upload(pid_t pid, FILE *f, struct mh_state *s) {
  g_va = s->va; g_lp = LP_PIPES[s->pipe_kind - 1];
  g_vg_hold = 0;
  if (g_lp->need_ext && !g_ext_addr[0] && !ext_scan(pid, f)) { fprintf(f, "vetores do jogo: texturas nao achadas\n"); return 0; }
  if (g_lp->need_ext && !ext_ready()) {                 /* tela de carregamento: as texturas ainda sao provisorias */
    g_vg_hold = 1; fprintf(f, "vetores do jogo: esperando o jogo carregar (vetores %u, profundidade %u referencias)\n", g_ext_cnt[0], g_ext_cnt[1]);
    notify("LPZ Framegen: waiting for the game to load");
  }
  uint32_t emw, emh; ext_max(g_lp, &emw, &emh); if (emh != 1452u) emh += 16;
  if (g_lp->need_ext && (!g_ext_addr[0] || !g_ext_addr[1] || g_ext_w[0] > emw || g_ext_h[0] > emh)) {   /* +16: a textura provisoria da tela de carregamento em 60% (2304x1312, issue #11) */
    fprintf(f, "vetores do jogo: texturas fora do previsto (%ux%u)\n", g_ext_w[0], g_ext_h[0]);
    remove("/data/lpz/modo_em_teste");   /* recusa de proposito: nao e queda (a protecao nao deve trocar de modo) */
    return 0; }
  uint64_t tbl_bytes = 2ULL * LP_NVAR * g_lp->npasses * (uint64_t)g_lp->table_sz;
  uint8_t *code = malloc(g_lp->code_len), *tables = calloc(1, tbl_bytes), *streams = calloc(1, 8 * MH_STREAM_SLOT);
  if (!code || !tables || !streams) { free(code); free(tables); free(streams); return 0; }
  memcpy(code, g_lp->code, g_lp->code_len);
  uint32_t hi = (uint32_t)(g_va >> 32);
  for (unsigned j = 0; j < g_lp->nhipatch; j++) { uint32_t *w = (uint32_t *)code + g_lp->hipatch[j]; *w = (*w & 0xffff0000u) | (hi & 0xffffu); }
  for (int k = 0; k < 2; k++) for (int h = 0; h < LP_NVAR; h++) for (uint32_t p = 0; p < g_lp->npasses; p++)
    lp_build_table((uint32_t *)(tables + ((uint64_t)(k * LP_NVAR + h) * g_lp->npasses + p) * (uint64_t)g_lp->table_sz), &g_lp->passes[p], k);
  memset(s->slot_words, 0, sizeof s->slot_words); memset(s->slot_ov, 0, sizeof s->slot_ov); memset(s->slot_rc, 0, sizeof s->slot_rc);
  memset(s->slot_cap, 0, sizeof s->slot_cap);
  for (int k = 0; k < 2; k++) {
    uint32_t ovn;
    for (int h = 0; h < LP_NVAR; h++) {
      int slot = k * LP_NVAR + h;
      s->slot_words[slot] = lp_build_stream((uint32_t *)(streams + slot * MH_STREAM_SLOT), k, h, 0, s->slot_ov[slot], &ovn, s->slot_cap[slot]);
    }
    s->slot_words[6 + k] = lp_build_stream((uint32_t *)(streams + (6 + k) * MH_STREAM_SLOT), k, 0, 1, s->slot_ov[6 + k], &ovn, s->slot_cap[6 + k]);
  }
  s->off_stream = g_lp->off_stream; s->off_ui = g_lp->off_ui; s->nvar = LP_NVAR; s->solo0 = 6;
  fprintf(f, "LSFG listas: %u %u %u / %u %u %u  so jogo %u %u palavras (fluxo %dx%d)\n", s->slot_words[0], s->slot_words[1], s->slot_words[2],
          s->slot_words[3], s->slot_words[4], s->slot_words[5], s->slot_words[6], s->slot_words[7], g_lp->flow_w, g_lp->flow_h);
  int big = 0; for (int i = 0; i < 8; i++) if (s->slot_words[i] * 4 > MH_STREAM_SLOT) big = 1;
  static uint8_t zero[0x10000];
  int ok = !big &&
           upload(pid, g_va, code, g_lp->code_len, f, "codigo") == 0 &&
           upload(pid, g_va + g_lp->off_tables, tables, tbl_bytes, f, "tabelas") == 0 &&
           upload(pid, g_va + g_lp->off_mark, zero, 0x1000, f, "marcas") == 0 &&
           upload(pid, g_va + g_lp->off_const, g_lp->consts, g_lp->consts_len, f, "constantes") == 0 &&
           upload(pid, g_va + g_lp->off_stream, streams, 8 * MH_STREAM_SLOT, f, "listas") == 0 &&
           upload(pid, g_va + g_lp->off_ui + 4096, FONT, FONT_LEN, f, "fonte") == 0 &&
           upload(pid, lp_img_addr(g_lp->null_img), zero, 0x10000, f, "preta") == 0 &&
           (!g_lp->init || upload(pid, lp_img_addr(g_lp->init_img), g_lp->init, g_lp->init_len, f, "pesos") == 0);
  if (ok) { uint32_t a[4]; kernel_proc_copyout(pid, g_va, a, 16); ok = !memcmp(a, code, 16); fprintf(f, "conferencia ok=%d\n", ok); }
  free(code); free(tables); free(streams);
  if (ok && s->pipe_kind == 9) lp_dbl_setup(pid, f, s);   /* quadro extra (so com o 4o buffer) */
  if (ok) pipe_publish(pid, s);
  return ok;
}
static int pipe_upload(pid_t pid, FILE *f, struct mh_state *s) {
  g_vg_hold = 0;
  if (!lp_out_ok(s->pipe_kind)) {   /* 1440p swapchain: only MihawkGen + Guard and the capture mode have pipes for it */
    fprintf(f, "modo %u sem pipe para a saida %ux%u: recusado\n", s->pipe_kind, g_out_w, g_out_h);
    notify("LPZ Framegen: at 1440p output only MihawkGen + Guard runs - pick it in the menu"); return 0;
  }
  if (s->pipe_kind >= 1 && s->pipe_kind <= LP_NPIPES) return lsfg_upload(pid, f, s);
  int ok = 0;
  uint8_t *code = malloc(sizeof MP_CODE), *tables = calloc(1, 0x20000), *streams = calloc(1, 5 * MH_STREAM_SLOT);
  if (!code || !tables || !streams) { free(code); free(tables); free(streams); return 0; }
    g_va = s->va;
    memcpy(code, MP_CODE, sizeof MP_CODE);
    uint32_t hi = (uint32_t)(g_va >> 32);
    for (unsigned j = 0; j < sizeof MP_HIPATCH / 4; j++) { uint32_t *w = (uint32_t *)code + MP_HIPATCH[j]; *w = (*w & 0xffff0000u) | (hi & 0xffffu); }
    for (int k = 0; k < 2; k++)
      for (int p = 0; p < MP_NPASSES; p++) build_table((uint32_t *)(tables + k * 0x10000 + p * 0x300), &MP_PASSES[p], k);
    memset(s->slot_words, 0, sizeof s->slot_words); memset(s->slot_ov, 0, sizeof s->slot_ov); memset(s->slot_rc, 0, sizeof s->slot_rc);
    memset(s->slot_cap, 0, sizeof s->slot_cap);
    s->slot_words[0] = build_stream((uint32_t *)streams, 0, 0, 0);
    s->slot_words[1] = build_stream((uint32_t *)(streams + MH_STREAM_SLOT), 1, 0, 0);
    s->slot_words[2] = build_stream((uint32_t *)(streams + 2 * MH_STREAM_SLOT), 0, 1, 0);
    s->slot_words[3] = build_stream((uint32_t *)(streams + 3 * MH_STREAM_SLOT), 0, 0, 1);
    s->slot_words[4] = build_stream((uint32_t *)(streams + 4 * MH_STREAM_SLOT), 1, 0, 1);
    for (int k = 0; k < 2; k++) { s->slot_ov[k][0] = g_ov_off[k][0]; s->slot_ov[k][1] = g_ov_off[k][1]; s->slot_ov[k][2] = g_ov_off[k][2]; s->slot_ov[3 + k][0] = g_ov_solo[k]; s->slot_rc[k] = g_rc_off[k]; }
    s->off_stream = MP_OFF_STREAM; s->off_ui = MP_OFF_UI; s->nvar = 1; s->solo0 = 3; s->pipe_kind = 0;
    fprintf(f, "MihawkGen listas: k0=%u k1=%u foto=%u so jogo=%u/%u palavras\n", s->slot_words[0], s->slot_words[1], s->slot_words[2], s->slot_words[3], s->slot_words[4]);
    static uint8_t zero[0x1000];
    ok = upload(pid, g_va + MP_OFF_CODE, code, sizeof MP_CODE, f, "codigo") == 0 &&
         upload(pid, g_va + MP_OFF_TABLES, tables, 0x20000, f, "tabelas") == 0 &&
         upload(pid, g_va + MP_OFF_MARK, zero, sizeof zero, f, "marcas") == 0 &&
         upload(pid, g_va + MP_OFF_STREAM, streams, 5 * MH_STREAM_SLOT, f, "listas") == 0 &&
         upload(pid, g_va + MP_OFF_UI + 4096, FONT, FONT_LEN, f, "fonte") == 0 &&
         upload(pid, g_va + MP_OFF_WEIGHTS, WEIGHTS, WEIGHTS_LEN, f, "pesos") == 0;
    if (ok) {   /* confere uma amostra de cada regiao */
      uint32_t a[4];
      kernel_proc_copyout(pid, g_va + MP_OFF_CODE, a, 16); ok &= !memcmp(a, code, 16);
      kernel_proc_copyout(pid, g_va + MP_OFF_WEIGHTS + WEIGHTS_LEN - 16, a, 16); ok &= !memcmp(a, WEIGHTS + WEIGHTS_LEN - 16, 16);
      fprintf(f, "conferencia ok=%d\n", ok);
    }
    if (ok) {
      pipe_publish(pid, s);
    }
  free(code); free(tables); free(streams);
  return ok;
}
/* protecao contra queda na montagem de um modo: marcador com o tipo; apagado depois de 15 s gerando quadros */
#define MODE_GUARD "/data/lpz/modo_em_teste"
static int g_guard_msg = -2, g_guard_on, g_guard_t = -1; static uint64_t g_guard_frames;
static uint8_t g_kind_ok[16];   /* modes that already ran 15 s cleanly in this game session */
static void guard_set(uint32_t kind) {
  /* a mode that already proved itself this session is not re-armed: closing the game soon after switching back to it
   * (e.g. after the automatic capture) is not a crash of that mode (p12 -> p13: false alarm, settings forced to Balanced) */
  if (kind < 16 && g_kind_ok[kind]) { remove(MODE_GUARD); g_guard_on = 0; g_guard_t = 0; return; }
  FILE *gm = fopen(MODE_GUARD, "w"); if (gm) { fprintf(gm, "%u\n", kind); fclose(gm); }
  g_guard_on = 0; g_guard_t = -1;                        /* o laco principal arma a contagem */
}
static uint32_t want_kind(void) { if (!g_has_lsfg) return g_set.modo == 7 ? 9u : (g_set.modo == 4 && g_has_cap) ? 5u : 0u;
  return g_set.modo == 7 ? 9u : g_set.modo == 6 ? 8u : g_set.modo == 5 ? 7u : g_set.modo == 4 ? 5u : g_set.modo == 3 ? 6u : g_set.modo == 2 ? 4u : g_set.modo == 1 ? 1u + (uint32_t)g_set.fluxo : 0u; }
static uint64_t kind_size(uint32_t kind) { return kind ? LP_PIPES[kind - 1]->total : MP_OFF_TOTAL; }
/* espaco que sobra na lista do jogo a cada quadro (os quadros pulados acontecem quando falta) */
static int g_cb_logged;
static void space_report(FILE *f, struct mh_state *s) {
  fprintf(f, "espaco na lista (palavras): minimo=%u pulados=%lu margem=%u pedidos=%u ok=%u\n  por faixa de 1024:", s->sp_min, s->skip_space, s->margin, s->grow_calls, s->grow_ok);
  for (int i = 0; i < 16; i++) fprintf(f, " %u", s->sp_hist[i]);
  fprintf(f, "\n");
  if (s->cb_dumped && !g_cb_logged) {
    g_cb_logged = 1; fprintf(f, "estrutura da lista:");
    for (int i = 0; i < 16; i++) fprintf(f, " %#lx", s->cb_dump[i]);
    fprintf(f, "\n");
  }
}

/* procura na memoria do jogo os descritores (T#) das texturas de vetores de movimento (16_16_FLOAT) e de
 * profundidade (32_FLOAT, arranjo Z) do tamanho de tela; fica com a mais referenciada de cada */
static uint64_t g_dp_good;   /* profundidade que ja mostrou conteudo com o jogo rodando: TRAVADA (nunca mais troca) */
#ifdef LPZ_NATIVO
/* native 1440p (boot3 nativo=1: the video-out mode table says 2560x1440): post/UI and the HUD layer are 2560x1440, not 4K,
 * so the HUD-layer candidates are output-sized. Without it (1440p swapchain, 4K display) they stay 4K. Build flag
 * LPZ_NATIVO (build.sh NATIVO=0|1); without it the injector is the 1440p-output-only one. */
static int g_native;
#define HUD_KNOWN_NAT 0xfbe7460000ULL   /* the HUD layer at native 1440p (same address in p27 and p29, like DP_KNOWN) */
/* p27, p29 (t=120) and p32 died with the GPU stuck in vg_ext, the first pass reading the game textures through the
 * descriptors found by the memory scan. At native there is no known-good depth address (4K: DP_KNOWN): a stale descriptor
 * whose memory the game no longer maps faults the GPU. Every picked texture, and its compression metadata, must lie inside
 * the game's mapped memory (consecutive vmmap entries); one that does not is dropped (vectors/depth: frame gen waits). */
static int vm_covers(pid_t pid, uint64_t a, uint64_t len) {   /* 1 covered, 0 not, -1 unknown */
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, pid}; size_t sz = 0;
  if (sysctl(mib, 4, NULL, &sz, NULL, 0)) return -1;
  sz = sz * 4 / 3; char *map = malloc(sz); if (!map) return -1;
  if (sysctl(mib, 4, map, &sz, NULL, 0)) { free(map); return -1; }
  uint64_t end = a + len;
  for (int hop = 0; hop < 256 && a < end; hop++) {
    int adv = 0;
    for (char *p = map; p < map + sz;) {
      struct kinfo_vmentry *e = (struct kinfo_vmentry *)p; if (e->kve_structsize <= 0) break; p += e->kve_structsize;
      if (a >= e->kve_start && a < e->kve_end) { a = e->kve_end; adv = 1; break; }
    }
    if (!adv) break;
  }
  free(map); return a >= end;
}
static int ext_mapped(pid_t pid, FILE *f, int e) {
  if (!g_ext_addr[e]) return 1;
  uint64_t bpp = (e >= 2 && e <= 5 && g_ext_fmt[e] == 71) ? 8 : 4, len = ((uint64_t)g_ext_w[e] * g_ext_h[e] * bpp + 0xffff) & ~0xffffULL;
  int r = vm_covers(pid, g_ext_addr[e], len), rm = 1;
  uint64_t meta = (uint64_t)(g_ext_desc[e][7] & 0x00ffffffu) << 16;   /* compression metadata (descriptor word 7) */
  if (meta) rm = vm_covers(pid, meta, 0x10000);
  if (rm == 0) fprintf(f, "  textura %d %#lx: metadados %#lx (palavra 7 lida como endereco) fora da memoria mapeada (so aviso)\n", e, g_ext_addr[e], meta);
  if (r == 0) { fprintf(f, "  textura %d %#lx (%ux%u) fora da memoria mapeada do jogo: descartada\n", e, g_ext_addr[e], g_ext_w[e], g_ext_h[e]); return 0; }
  return 1;
}
#endif
#define DP_KNOWN 0x105e820000ULL   /* a profundidade do jogo dirigindo (mesmo endereco em todas as sessoes; a outra e a do menu) */
struct ext_c { uint64_t base; uint32_t fmt, sw, w, h, n, d[8]; };
static int ext_scan(pid_t pid, FILE *f) {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, pid}; size_t sz = 0;
  if (sysctl(mib, 4, NULL, &sz, NULL, 0)) return 0;
  sz = sz * 4 / 3; char *map = malloc(sz);
  if (!map || sysctl(mib, 4, map, &sz, NULL, 0)) { free(map); return 0; }
  static struct ext_c c[256]; int nc = 0;
  static struct { uint64_t base; uint32_t fmt, sw, w, h, w6, w7, n; } x[768]; int nx = 0;   /* diagnostico: tudo no tamanho de render */
  const uint32_t CH = 1 << 20; uint8_t *buf = malloc(CH);
  time_t t0 = time(NULL); uint64_t total = 0;
  for (char *p = map; buf && p < map + sz;) {
    struct kinfo_vmentry *e = (struct kinfo_vmentry *)p;
    if (e->kve_structsize <= 0) break;
    p += e->kve_structsize;
    uint64_t len = e->kve_end - e->kve_start;
    if (!(e->kve_protection & 1) || len > (2ULL << 30) || e->kve_start < 0x1000000000ULL || e->kve_start >= 0x1100000000ULL) continue;
    for (uint64_t off = 0; off < len; off += CH) {
      uint32_t n = len - off < CH ? (uint32_t)(len - off) : CH;
      if (kernel_proc_copyout(pid, e->kve_start + off, buf, n)) break;
      total += n;
      const uint32_t *wv = (const uint32_t *)buf;
      for (uint32_t i = 0; i + 8 <= n / 4; i++) {
        uint32_t w1 = wv[i + 1], w2 = wv[i + 2], w3 = wv[i + 3];
        if ((w3 >> 28) != 9) continue;
        uint32_t fmt = (w1 >> 20) & 0x1ff, sw = (w3 >> 20) & 0x1f;
        { uint32_t xw = ((w2 & 0x3fff) << 2 | w1 >> 30) + 1, xh = ((w2 >> 14) & 0x3fff) + 1;
          if (xw >= 1900 && xw <= 2400 && xh >= 1060 && xh <= 1320) {
            uint64_t xb = ((uint64_t)wv[i] << 8) | ((uint64_t)(w1 & 0xff) << 40); uint32_t x6 = wv[i + 6] & 0x00ff0000u; int j;
            for (j = 0; j < nx; j++) if (x[j].base == xb && x[j].fmt == fmt && x[j].w6 == x6) { x[j].n++; break; }
            if (j == nx && nx < 768) { x[nx].base = xb; x[nx].fmt = fmt; x[nx].sw = sw; x[nx].w = xw; x[nx].h = xh; x[nx].w6 = x6; x[nx].w7 = wv[i + 7]; x[nx].n = 1; nx++; }
          } }
        int col4k = (fmt == 56 || fmt == 50 || fmt == 36 || fmt == 71) && sw == 27;
        if (!((fmt == 29 && sw == 27) || (fmt == 22 && sw == 24) || col4k)) continue;
        uint32_t w = ((w2 & 0x3fff) << 2 | w1 >> 30) + 1, h = ((w2 >> 14) & 0x3fff) + 1;
        if (w < 1280 || h < 720 || w > 3840 || h > 2160 || (long)w * 9 - (long)h * 16 > (long)w / 8 || (long)h * 16 - (long)w * 9 > (long)w / 8) continue;
        uint64_t base = ((uint64_t)wv[i] << 8) | ((uint64_t)(w1 & 0xff) << 40);
#ifdef LPZ_NATIVO
        /* words 6-7 must look like a real descriptor: word 6 only bits 16-23 (0x7b0000 / 0x6b0000 / 0x280000), word 7 zero or
         * the compression metadata just past the texture. p29 (t=120) and p32 died on depth descriptors whose words 6-7 were
         * other data (4c79fb70 00010010, fbb88f00 c1400000): an 8-word match with bit 20 set had replaced the real copy below,
         * and vg_ext read metadata from a bogus address (GPU fault). */
        { uint32_t w6 = wv[i + 6], w7 = wv[i + 7]; uint64_t meta = (uint64_t)(w7 & 0x00ffffffu) << 16;
          if ((w6 & 0xff00ffffu) || (w7 && ((w7 & 0xff000000u) || meta <= base || meta - base > 0x10000000ULL))) continue; }
#endif
        int j; for (j = 0; j < nc; j++) if (c[j].base == base && c[j].fmt == fmt) { c[j].n++;
          /* (30/11, HDR) a mesma textura aparece com 2 descritores (palavra 6 = 0x7b0000 e 0x6b0000). Em SDR o 1o achado era
           * o 0x7b e os vetores vinham certos; em HDR o 1o e o 0x6b e vinham com lixo. Fica o que tem o bit 20. */
          if ((wv[i + 6] & 0x00100000u) && !(c[j].d[6] & 0x00100000u)) for (int q = 0; q < 8; q++) c[j].d[q] = wv[i + q];
          break; }
        if (j == nc && nc < 256) { c[nc] = (struct ext_c){base, fmt, sw, w, h, 1, {0}}; for (int q = 0; q < 8; q++) c[nc].d[q] = wv[i + q]; nc++; }
      }
    }
    if (time(NULL) - t0 > 60) break;
  }
  free(buf); free(map);
  if (!access("/data/lpz/diag_texturas", F_OK)) {   /* diagnostico: lista completa (em HDR os vetores chegam com lixo) */
    for (int j = 0; j < nx; j++) if (x[j].n >= 3) fprintf(f, "  tex base=%#lx fmt=%u sw=%u %ux%u w6=%#x meta=%#x vezes=%u\n", x[j].base, x[j].fmt, x[j].sw, x[j].w, x[j].h, x[j].w6, x[j].w7, x[j].n);
    fprintf(f, "  (texturas no tamanho de render: %d variantes)\n", nx);
  }
  int best[2] = {-1, -1};
  for (int j = 0; j < nc; j++) {   /* escolha grudada: a textura em uso continua se ainda existir (>= 20 referencias) */
    int e = c[j].fmt == 29 ? 0 : 1;
    if (g_ext_addr[e] && c[j].base == g_ext_addr[e] && c[j].n >= 20) best[e] = -2 - j;
    if (c[j].n >= 3) fprintf(f, "  candidato %s base=%#lx %ux%u sw=%u vezes=%u\n", e ? "profundidade" : "vetores", c[j].base, c[j].w, c[j].h, c[j].sw, c[j].n);
    if (e == 0 && best[0] > -2 && (best[0] < 0 || c[j].n > c[best[0]].n)) best[0] = j;
  }
  if (best[0] <= -2) best[0] = -2 - best[0];
  int stick1 = -1; for (int j = 0; j < nc; j++) if (c[j].fmt == 22 && g_ext_addr[1] && c[j].base == g_ext_addr[1] && c[j].n >= 20) stick1 = j;
  for (int j = 0; j < nc; j++) if (c[j].fmt == 22 && best[0] >= 0 && c[j].w == c[best[0]].w && c[j].h == c[best[0]].h)
    if (best[1] < 0 || c[j].n > c[best[1]].n) best[1] = j;
  if (stick1 >= 0 && best[0] >= 0 && c[stick1].w == c[best[0]].w && c[stick1].h == c[best[0]].h) best[1] = stick1;
  for (int j = 0; j < nc; j++) if (c[j].fmt == 22 && c[j].base == DP_KNOWN && c[j].n >= 3 && best[0] >= 0 && c[j].w == c[best[0]].w && c[j].h == c[best[0]].h) best[1] = j;   /* a conhecida primeiro */
  for (int j = 0; j < nc; j++) if (g_dp_good && c[j].fmt == 22 && c[j].base == g_dp_good && c[j].n >= 3 && best[0] >= 0 && c[j].w == c[best[0]].w && c[j].h == c[best[0]].h) best[1] = j;
  int alt = -1;   /* a outra candidata (a GPU conta o conteudo das duas; o injetor fica com a que tem) */
  for (int j = 0; j < nc; j++) if (c[j].fmt == 22 && best[1] >= 0 && j != best[1] && c[j].base != c[best[1]].base && c[j].n >= 20 && c[j].w == c[best[1]].w && c[j].h == c[best[1]].h)
    if (alt < 0 || c[j].n > c[alt].n) alt = j;
  g_ext_cnt[0] = best[0] >= 0 ? c[best[0]].n : 0; g_ext_cnt[1] = best[1] >= 0 ? c[best[1]].n : 0;
  /* candidatas a cena sem HUD: texturas de cor 4K (fora os buffers de tela), as 4 mais referenciadas */
#ifdef LPZ_NATIVO
  uint64_t hud_prev = g_ext_addr[2];
#endif
  for (int e = 2; e < 6; e++) g_ext_addr[e] = 0;
  for (int e = 2; e < 6; e++) {
    int bj = -1;
#ifdef LPZ_NATIVO
    /* native 1440p: in game the scene's own 2560x1440 RGBA8 targets (G-buffer, next to the vectors) are referenced more than
     * the HUD layer, so the most-referenced pick became a scene texture and the HUD was warped (p29). The HUD layer is the
     * top pick on the loading screen (0xfbe7460000 in p27 and p29, as 0xfbdfda0000 at 4K in every session): keep the known
     * address, else the previous pick while it is still there. */
    if (e == 2 && g_native) {
      int prev = -1;
      for (int j = 0; j < nc; j++) {
        if (c[j].fmt != 56 || c[j].w != g_out_w || c[j].h != g_out_h) continue;
        if (c[j].base == HUD_KNOWN_NAT) { bj = j; break; }
        if (hud_prev && c[j].base == hud_prev && c[j].n >= 3) prev = j;
      }
      if (bj < 0) bj = prev;
      if (bj >= 0) fprintf(f, "  camada do HUD (1440p nativo): %#lx %s\n", c[bj].base, c[bj].base == HUD_KNOWN_NAT ? "(endereco conhecido)" : "(a mesma de antes)");
    }
    if (bj < 0)
#endif
    for (int j = 0; j < nc; j++) {
#ifdef LPZ_NATIVO
      if (!(c[j].fmt == 56 || (e > 2 && (c[j].fmt == 50 || c[j].fmt == 36 || c[j].fmt == 71))) ||
          c[j].w != (g_native ? g_out_w : 3840u) || c[j].h != (g_native ? g_out_h : 2160u)) continue;   /* a 1a (camada do HUD) e RGBA8 */
#else
      if (!(c[j].fmt == 56 || (e > 2 && (c[j].fmt == 50 || c[j].fmt == 36 || c[j].fmt == 71))) || c[j].w != 3840 || c[j].h != 2160) continue;   /* a 1a (camada do HUD) e RGBA8 */
#endif
      if (c[j].base == g_game[0] || c[j].base == g_game[1] || c[j].base == g_gen) continue;
      int used = 0; for (int q = 2; q < e; q++) if (g_ext_addr[q] == c[j].base) used = 1;
      if (!used && (bj < 0 || c[j].n > c[bj].n)) bj = j;
    }
    if (bj < 0) break;
    g_ext_addr[e] = c[bj].base; g_ext_w[e] = c[bj].w; g_ext_h[e] = c[bj].h; g_ext_sw[e] = c[bj].sw; g_ext_fmt[e] = c[bj].fmt; g_ext_n[e] = c[bj].n;
    for (int q = 0; q < 8; q++) g_ext_desc[e][q] = c[bj].d[q];
    fprintf(f, "  cena sem HUD? candidata %d: %#lx formato %u vezes %u\n", e - 2, c[bj].base, c[bj].fmt, c[bj].n);
  }
  fprintf(f, "varredura: %.0f MiB em %ld s\n", total / 1048576.0, (long)(time(NULL) - t0));
  for (int e = 0; e < 2; e++) if (best[e] >= 0) {
    g_ext_addr[e] = c[best[e]].base; g_ext_w[e] = c[best[e]].w; g_ext_h[e] = c[best[e]].h; g_ext_sw[e] = c[best[e]].sw;
    for (int q = 0; q < 8; q++) g_ext_desc[e][q] = c[best[e]].d[q];
    fprintf(f, "  descritor:"); for (int q = 0; q < 8; q++) fprintf(f, " %08x", g_ext_desc[e][q]); fprintf(f, "\n");
    if (e == 0) {   /* diagnostico de HDR: a mesma textura de vetores lida de outras 2 formas (so para a captura) */
      for (int v = 7; v <= 8; v++) { g_ext_addr[v] = g_ext_addr[0]; g_ext_w[v] = g_ext_w[0]; g_ext_h[v] = g_ext_h[0]; g_ext_sw[v] = g_ext_sw[0]; memcpy(g_ext_desc[v], g_ext_desc[0], sizeof g_ext_desc[0]); }
      g_ext_desc[7][6] &= 0x000fffffu; g_ext_desc[7][7] = 0;     /* 7: CRU - sem compressao (bits 20-23 e endereco dos metadados zerados) */
      g_ext_desc[8][6] &= ~0x00100000u;                          /* 8: com compressao, sem o bit 20 (o descritor 0x6b) */
    }
    fprintf(f, "escolhido %s: %#lx %ux%u\n", e ? "profundidade" : "vetores", g_ext_addr[e], g_ext_w[e], g_ext_h[e]);
  }
  g_ext_addr[6] = 0;
  if (alt >= 0) { g_ext_addr[6] = c[alt].base; g_ext_w[6] = c[alt].w; g_ext_h[6] = c[alt].h; g_ext_sw[6] = c[alt].sw; for (int q = 0; q < 8; q++) g_ext_desc[6][q] = c[alt].d[q];
                  fprintf(f, "  outra candidata a profundidade: %#lx\n", g_ext_addr[6]); }
#ifdef LPZ_NATIVO
  if (g_native) {   /* calibration: the game's own display buffer must show as mapped, or the vmmap does not list GPU memory */
    int cal = g_game[0] ? vm_covers(pid, g_game[0], (uint64_t)g_out_w * g_out_h * 4) : -1, bad = 0;
    if (cal != 1) fprintf(f, "  conferencia da memoria: o buffer de tela %#lx nao aparece no mapa (%d): conferencia desligada\n", g_game[0], cal);
    else {
      for (int e = 0; e <= 6; e++) if (!ext_mapped(pid, f, e)) { g_ext_addr[e] = 0; if (e < 2) { g_ext_cnt[e] = 0; best[e] = -1; } bad++; }
      fprintf(f, "  texturas conferidas na memoria mapeada: %s\n", bad ? "alguma descartada" : "todas ok");
    }
  }
#endif
  return best[0] >= 0 || best[1] >= 0;
}
/* refaz as tabelas de descritores e as listas (depois de achar as texturas do jogo) */
static int lsfg_rebuild(pid_t pid, FILE *f, struct mh_state *s) {
  uint64_t tbl_bytes = 2ULL * LP_NVAR * g_lp->npasses * (uint64_t)g_lp->table_sz;
  uint8_t *tables = calloc(1, tbl_bytes), *streams = calloc(1, 8 * MH_STREAM_SLOT);
  if (!tables || !streams) { free(tables); free(streams); return 0; }
  for (int k = 0; k < 2; k++) for (int h = 0; h < LP_NVAR; h++) for (uint32_t p = 0; p < g_lp->npasses; p++)
    lp_build_table((uint32_t *)(tables + ((uint64_t)(k * LP_NVAR + h) * g_lp->npasses + p) * (uint64_t)g_lp->table_sz), &g_lp->passes[p], k);
#ifdef LPZ_NATIVO
  /* frame gen live: the tables and lists were rewritten in place while the GPU could be running them. At native the HUD
   * candidates change on most rescans, so descriptor bytes really change (p29 t=120: GPU stopped in vg_ext right after the
   * tables were written, then the game closed). Pause first: the game-only list does not use the changed descriptors; once
   * it has run 3 times, no normal list is in flight. On any failed upload frame gen stays paused (g_rb_hold) and the main
   * loop retries; it resumes only after a complete rebuild. */
  if (s->stage == 5) {
    int32_t z = 0; uint32_t s0 = 0, s1 = 0; int i;
    kernel_proc_copyin(pid, &z, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, fg_on), 4); g_rb_hold = 1;
    kernel_proc_copyout(pid, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, solo_frames), &s0, 4);
    for (i = 0; i < 50; i++) { usleep(10000); kernel_proc_copyout(pid, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, solo_frames), &s1, 4); if (s1 - s0 >= 3) break; }
    usleep(20000);
    fprintf(f, "  refazer: frame gen em pausa (%u quadros so do jogo em %d0 ms)\n", s1 - s0, i + 1);
  }
  if (g_native && (!g_ext_addr[0] || !g_ext_addr[1])) {   /* vectors or depth dropped (not mapped): nothing to run on */
    if (s->stage == 5) g_rb_hold = 1;
    fprintf(f, "  refazer: sem vetores ou profundidade validos, frame gen fica em pausa (nova busca em 5 s)\n");
    free(tables); free(streams); return 0;
  }
#endif
  int ok = upload(pid, g_va + g_lp->off_tables, tables, tbl_bytes, f, "tabelas") == 0;
  if (ok && g_lp->need_ext) {                            /* o tamanho da textura do jogo vai nas listas (push) */
    for (int k = 0; k < 2; k++) {
      uint32_t ovn;
      for (int h = 0; h < LP_NVAR; h++) { int slot = k * LP_NVAR + h;
        s->slot_words[slot] = lp_build_stream((uint32_t *)(streams + slot * MH_STREAM_SLOT), k, h, 0, s->slot_ov[slot], &ovn, s->slot_cap[slot]); }
      s->slot_words[6 + k] = lp_build_stream((uint32_t *)(streams + (6 + k) * MH_STREAM_SLOT), k, 0, 1, s->slot_ov[6 + k], &ovn, s->slot_cap[6 + k]);
    }
    ok = upload(pid, g_va + g_lp->off_stream, streams, 8 * MH_STREAM_SLOT, f, "listas") == 0;
    if (ok && s->pipe_kind == 9) lp_dbl_setup(pid, f, s);
    if (ok) pipe_publish(pid, s);
  }
  free(tables); free(streams);
#ifdef LPZ_NATIVO
  if (g_rb_hold) {
    if (ok) { g_rb_hold = 0; apply_live(pid); }   /* complete: frame gen back as the settings say */
    else fprintf(f, "  refazer falhou: frame gen fica em pausa, nova tentativa em 5 s\n");
  }
#endif
  return ok;
}
/* captura (diagnostico): no proximo quadro a secao de captura roda; depois copia os 3 recortes para arquivos */
static int g_cap_n;
static int cap_once(pid_t pid, FILE *f, struct mh_state *s, const char *pre, int quiet) {
  if (s->pipe_kind < 1 || s->pipe_kind > LP_NPIPES || !LP_PIPES[s->pipe_kind - 1]->cap_img[0]) {
    fprintf(f, "captura: so nos modos com captura\n"); notify("LPZ Framegen: capture needs a Guard mode"); return 0;
  }
  const struct lp_pipe *lp = LP_PIPES[s->pipe_kind - 1];
  if (!g_ext_addr[0] && !g_ext_addr[1]) {
    notify("LPZ Framegen: looking for game motion vectors...");
    if (ext_scan(pid, f)) lsfg_rebuild(pid, f, s);
  }
  uint32_t before = s->cap_done, one = 1, now = before;
  kernel_proc_copyin(pid, &one, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, cap_req), 4);
  for (int i = 0; i < 60 && now == before; i++) { usleep(50000); kernel_proc_copyout(pid, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, cap_done), &now, 4); }
  if (now == before) { fprintf(f, "captura: o quadro nao rodou\n"); return 0; }
  usleep(quiet ? 60000 : 200000);
  static const char *nome0[8] = {"anterior", "atual", "gerado", "vetores", "profundidade", "x", "x", "x"};
  static const char *nome2[8] = {"anterior", "atual", "gerado", "cand0", "cand1", "cand2", "cand3", "x"};
  static const char *nome3[8] = {"anterior", "atual", "gerado", "gerado_zoom", "profundidade", "vetores", "x", "x"};
  static const char *nome1[8] = {"anterior", "atual", "vetores", "profundidade", "prof_anterior", "x", "x", "x"};
  static const char *nome5[8] = {"gerado", "zoom_gerado", "zoom_atual", "legenda_gerado", "hud", "profundidade", "x", "x"};
  const char *const *nome = IS_LPCAP(lp) ? nome1 : (IS_MG(lp) || lp == &LG50) ? nome5 : (lp == &VGP || lp == &LH50) ? nome2 : nome0;
  size_t bmax = 0; for (int j = 0; j < 8; j++) if (lp->cap_img[j]) { size_t n = (size_t)lp->images[lp->cap_img[j]].w * lp->images[lp->cap_img[j]].h * 4; if (n > bmax) bmax = n; }
  uint8_t *b = malloc(bmax ? bmax : 4); if (!b) return 0;   /* the largest capture (1440p capture mode: 2560x1440 vectors/depth) */
  for (int j = 0; j < 8; j++) {
    if (!lp->cap_img[j]) continue;
    uint64_t a = s->va + lp->off_images + lp->images[lp->cap_img[j]].off;
    uint32_t cw = lp->images[lp->cap_img[j]].w, ch = lp->images[lp->cap_img[j]].h; size_t len = (size_t)cw * ch * 4;
    char path[96]; snprintf(path, sizeof path, "%s%s.rgba", pre, nome[j]);
    int rc = kernel_proc_copyout(pid, a, b, len);
    FILE *o = rc ? NULL : fopen(path, "wb"); if (o) { fwrite(b, 1, len, o); fclose(o); }
    if (!quiet || rc) fprintf(f, "captura: %s %ux%u rc=%d\n", path, cw, ch, rc);
  }
  free(b);
  return 1;
}
static void capture(pid_t pid, FILE *f, struct mh_state *s) {
  char pre[64]; snprintf(pre, sizeof pre, "/data/lpz/cap%d_", ++g_cap_n);
  if (cap_once(pid, f, s, pre, 0)) notify("LPZ Framegen: frames captured");
}
/* gravacao (diagnostico): 60 capturas, uma por segundo, em /data/lpz/rec/NN_*.rgba */
static void record(pid_t pid, FILE *f, struct mh_state *s) {
  mkdir("/data/lpz/rec", 0777);
  notify("LPZ Framegen: recording 60 s");
  fprintf(f, "gravacao: comeco\n");
  struct timespec t0, tn; clock_gettime(CLOCK_MONOTONIC, &t0);
  int ok = 0;
  for (int i = 0; i < 60; i++) {
    char pre[64]; snprintf(pre, sizeof pre, "/data/lpz/rec/%02d_", i);
    ok += cap_once(pid, f, s, pre, 1);
    for (;;) { clock_gettime(CLOCK_MONOTONIC, &tn); if ((tn.tv_sec - t0.tv_sec) * 1000 + (tn.tv_nsec - t0.tv_nsec) / 1000000 >= (i + 1) * 1000) break; usleep(20000); }
  }
  fprintf(f, "gravacao: %d de 60 capturas\n", ok);
  notify("LPZ Framegen: recording finished");
}
/* tempo na GPU da nossa lista (relogio da GPU gravado no comeco, antes da montagem e no fim) */
static uint64_t g_ts_last0, g_ts_n, g_ts_sum, g_ts_max, g_ts_cmp_sum, g_ts_per_sum, g_ts_per_n;
static uint64_t g_prof_sum[24], g_prof_cnt[24];
static void gpu_time_sample(pid_t pid, struct mh_state *s) {
  uint64_t v[3]; if (kernel_proc_copyout(pid, s->va + g_lp->off_mark + 0x200, v, sizeof v)) return;
  if (!v[0] || v[0] == g_ts_last0 || v[2] < v[0] || v[2] - v[0] > 100000000ULL) return;
  if (g_ts_last0 && v[0] > g_ts_last0 && v[0] - g_ts_last0 < 10000000ULL) { g_ts_per_sum += v[0] - g_ts_last0; g_ts_per_n++; }
  g_ts_last0 = v[0];
  uint64_t d = v[2] - v[0]; g_ts_n++; g_ts_sum += d; if (d > g_ts_max) g_ts_max = d;
  if (v[1] > v[0] && v[1] < v[2]) g_ts_cmp_sum += v[2] - v[1];
  /* perfil por passe (30/11): marcas em mk + 0x300; duracao = ate a proxima marca deste quadro (ou o fim da lista) */
  uint64_t pt[24];
  if (g_prof_n > 0 && !kernel_proc_copyout(pid, s->va + g_lp->off_mark + 0x300, pt, sizeof pt)) {
    for (int a = 0; a < g_prof_n; a++) {
      if (pt[a] < v[0] || pt[a] > v[2]) continue;           /* marca de outro quadro (passe que nao rodou neste) */
      uint64_t nx = v[2];
      for (int b = 0; b < g_prof_n; b++) if (b != a && pt[b] > pt[a] && pt[b] <= v[2] && pt[b] < nx) nx = pt[b];
      g_prof_sum[a] += nx - pt[a]; g_prof_cnt[a]++;
    }
  }
}
#ifdef DEV_PASSLOG
/* dev (p27-1440n crash on the first motion): how far the GPU got in our list. The mark word is polled every 1 ms while frame
 * gen runs; when the game dies the last value names the last pass that finished (and the one after it, the suspect). */
static uint32_t g_pl_last, g_pl_max, g_pl_ring[16]; static uint64_t g_pl_ring_t[16], g_pl_frames, g_pl_n;
static uint64_t pl_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000; }
static void passlog_poll(pid_t pid, struct mh_state *s) {
  uint32_t v = 0; if (kernel_proc_copyout(pid, s->va + g_lp->off_mark, &v, 4) || v == g_pl_last) return;
  if (v == 0x1000) g_pl_frames++;
  if (v > g_pl_max && v < 0x1100) g_pl_max = v;
  g_pl_ring[g_pl_n & 15] = v; g_pl_ring_t[g_pl_n & 15] = pl_ms(); g_pl_n++; g_pl_last = v;
}
static void passlog_pass(FILE *f, const char *what, int h, uint32_t v) {
  int e = (int)v - 0x1000, pi = e > 0 && e < 256 ? g_vmap[h][e] - 1 : -1;
  if (pi < 0 || (uint32_t)pi >= g_lp->npasses) { fprintf(f, "%s: -", what); return; }
  const struct lp_pass *p = &g_lp->passes[pi];
  fprintf(f, "%s: passe %d (kernel %u, %ux%u grupos, modo %u, ref %d %d %d %d)", what, pi, p->k, p->gx, p->gy, p->mode, p->ref[0], p->ref[1], p->ref[2], p->ref[3]);
}
static void passlog_report(FILE *f) {
  if (!g_pl_n) { fprintf(f, "DEV_PASSLOG: nenhuma marca lida\n"); return; }
  uint64_t now = pl_ms(), tl = g_pl_ring_t[(g_pl_n - 1) & 15];
  fprintf(f, "DEV_PASSLOG: marca final %#x (sem mudar ha %lu ms), maior marca %#x, listas iniciadas %lu, mudancas %lu\n",
          g_pl_last, now - tl, g_pl_max, g_pl_frames, g_pl_n);
  for (int h = 0; h < LP_NVAR; h++) {
    fprintf(f, "  variante %d: ", h); passlog_pass(f, "terminou", h, g_pl_last); fprintf(f, " | ");
    passlog_pass(f, "seguinte", h, g_pl_last + 1); fputc(10, f);
  }
  fprintf(f, "  ultimas marcas (ms antes do fim):");
  for (uint64_t j = g_pl_n > 16 ? g_pl_n - 16 : 0; j < g_pl_n; j++) fprintf(f, " %#x@%lu", g_pl_ring[j & 15], now - g_pl_ring_t[j & 15]);
  fputc(10, f);
}
#endif
static void gpu_time_report(FILE *f) {
  if (!g_ts_n) return;
  /* relogio: assume 100 MHz; confere pelo intervalo entre quadros (deveria dar ~33,3 ms) */
  double per = g_ts_per_n ? (double)g_ts_per_sum / g_ts_per_n / 100000.0 : 0;
  fprintf(f, "GPU nossa lista: media %.2f ms, max %.2f ms, parte com vetores (+contador) %.2f ms (%lu quadros; intervalo entre quadros %.1f ms a 100 MHz) fx=%#x menu=%d fg=%d\n",
          g_ts_sum / (double)g_ts_n / 100000.0, g_ts_max / 100000.0, g_ts_cmp_sum / (double)g_ts_n / 100000.0, g_ts_n, per,
          FXWORD(), g_menu_open, g_set.fg);   /* the Guard options and menu state when this 10 s report was written */
  fprintf(f, "perfil (passe:grupos=ms):");
  for (int a = 0; a < g_prof_n; a++) {
    const struct lp_pass *p = &g_lp->passes[g_prof_pass[a]];
    if (g_prof_cnt[a] && (uint32_t)g_prof_pass[a] < g_lp->npasses) fprintf(f, " %d:k%d:%ux%u=%.2f", g_prof_pass[a], p->k, p->gx, p->gy, g_prof_sum[a] / (double)g_prof_cnt[a] / 100000.0);
    g_prof_sum[a] = g_prof_cnt[a] = 0;
  }
  fputc(10, f);
  g_ts_n = g_ts_sum = g_ts_max = g_ts_cmp_sum = g_ts_per_sum = g_ts_per_n = 0;
}
/* v1.2: durante o jogo, confere o que a frame gen precisa (motion blur desligado, resolucao interna do LPZ, ate 60%).
 * Se outro payload mudou (ex.: um unlocker que reaplica as dele), restaura com o jogo congelado um instante e avisa
 * uma vez. Bytes desconhecidos ficam como estao (o boot3 ja avisou na abertura). */
static int g_enf_warned;
static void enforce_needs(pid_t pid, FILE *f, uint64_t calls) {
  /* seguranca: so com o jogo vivo e entregando quadros (fechando, travado ou carregando: nao mexe) */
  static uint64_t last_calls;
  int alive = calls != last_calls; last_calls = calls;
  if (!alive || find_game() != pid) return;
  static const uint32_t MB_RVA[2] = {0x4067792u, 0x64bbf36u};
  static const uint8_t MB_ORIG[6] = {0x8a, 0x80, 0x28, 0x05, 0x00, 0x00}, MB_PATCH[6] = {0x30, 0xc0, 0x90, 0x90, 0x90, 0x90};
  static const uint8_t RES_ORIG[18] = {0xc4, 0xe2, 0x79, 0x18, 0x05, 0x23, 0x0c, 0x99, 0x03, 0xc5, 0xf8, 0x13, 0x87, 0x90, 0x00, 0x00, 0x00, 0xc3};
  static const uint8_t RES_TAIL[13] = {0x89, 0x87, 0x90, 0x00, 0x00, 0x00, 0x89, 0x87, 0x94, 0x00, 0x00, 0x00, 0xc3};
  float fv = RES_VAL[g_res_boot] / 100.0f;
  uint8_t want[18]; want[0] = 0xb8; memcpy(want + 1, &fv, 4); memcpy(want + 5, RES_TAIL, 13);
  /* 1440p swapchain: boot3 used res_1440 (67 = the game's own 2/3, left unpatched; never above: run a crashed at 0.67) */
#ifdef LPZ_NATIVO
  /* native 1440p (mode table patched): res_1440 is % of the 1440p output, 50..100, always patched (100 = native) */
  if (lp_out_1440() && g_native) { fv = res1440n_pct() / 100.0f; memcpy(want + 1, &fv, 4); }
  else
#endif
  if (lp_out_1440()) { if (res1440_pct() >= 67) memcpy(want, RES_ORIG, 18); else { fv = res1440_pct() / 100.0f; memcpy(want + 1, &fv, 4); } }
  uint8_t cur[18]; int fix_mb[2] = {0, 0}, fix_res = 0;
  for (int i = 0; i < 2; i++) if (!kernel_proc_copyout(pid, BASE + MB_RVA[i], cur, 6) && !memcmp(cur, MB_ORIG, 6)) fix_mb[i] = 1;
  if (!kernel_proc_copyout(pid, BASE + 0x62eadc0u, cur, 18) && memcmp(cur, want, 18) &&
      (!memcmp(cur, RES_ORIG, 18) || (cur[0] == 0xb8 && !memcmp(cur + 5, RES_TAIL, 13)))) fix_res = 1;
  if (!fix_mb[0] && !fix_mb[1] && !fix_res) return;
  int frozen = !kill(pid, SIGSTOP);
  if (!frozen || find_game() != pid) { if (frozen) kill(pid, SIGCONT); return; }   /* nao congelou ou o jogo esta saindo: desiste */
  /* com o jogo parado, confere de novo: so escreve se os bytes ainda sao os esperados */
  for (int i = 0; i < 2; i++) if (fix_mb[i] && (kernel_proc_copyout(pid, BASE + MB_RVA[i], cur, 6) || memcmp(cur, MB_ORIG, 6))) fix_mb[i] = 0;
  if (fix_res && (kernel_proc_copyout(pid, BASE + 0x62eadc0u, cur, 18) || !(!memcmp(cur, RES_ORIG, 18) || (cur[0] == 0xb8 && !memcmp(cur + 5, RES_TAIL, 13))))) fix_res = 0;
  for (int i = 0; i < 2; i++) if (fix_mb[i]) write_code(pid, BASE + MB_RVA[i], MB_PATCH, 6);
  if (fix_res) write_code(pid, BASE + 0x62eadc0u, want, 18);
  kill(pid, SIGCONT);
  if (!fix_mb[0] && !fix_mb[1] && !fix_res) return;
  fprintf(f, "outro payload mudou o que a frame gen precisa (motion blur %d %d, resolucao %d): restaurado\n", fix_mb[0], fix_mb[1], fix_res);
  if (!g_enf_warned) { g_enf_warned = 1; notify("LPZ Framegen: another mod changed the resolution or motion blur. LPZ set them back"); }
}
/* troca de modo com o jogo rodando: a rotina no jogo desmonta (libera a memoria), depois aloca o tamanho do outro modo */
static int pipe_switch(pid_t pid, FILE *f, struct mh_state *s, uint32_t kind) {
#define SETF(field, val) do { __typeof__(s->field) _v = (val); kernel_proc_copyin(pid, &_v, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, field), sizeof _v); } while (0)
  fprintf(f, "troca de modo -> %s %d%%\n", kind ? "LSFG" : "MihawkGen", kind ? LP_PIPES[kind - 1]->flow_pct : 0);
  SETF(req_stop, 1);
  int i;
  for (i = 0; i < 60; i++) { usleep(100000); kernel_proc_copyout(pid, MH_STATE_ADDR, s, sizeof *s); if (s->stage == 9 || s->stage < 0) break; }
  if (s->stage != 9) { fprintf(f, "  desmontagem: stage=%d\n", s->stage); return 0; }
  SETF(pipe_kind, kind); SETF(size, kind_size(kind));
  SETF(after_stop, 0); SETF(rate_mode, 0); SETF(hist, 0u);
  SETF(stage, 0); SETF(req_stop, 0);
  for (i = 0; i < 60; i++) { usleep(100000); kernel_proc_copyout(pid, MH_STATE_ADDR, s, sizeof *s); if (s->stage == 3 || s->stage < 0) break; }
  fprintf(f, "  alocacao: stage=%d rc_alloc=%#x va=%#lx stg=%#lx\n", s->stage, s->rc_alloc, s->va, s->stg);
  if (s->stage != 3 || !s->stg) return 0;
  g_stg = s->stg;
  int ok = pipe_upload(pid, f, s);
  fprintf(f, "  troca ok=%d\n", ok);
  return ok;
#undef SETF
}
int main(void) {
  mkdir("/data/lpz", 0777); mkdir("/data/lpz/mh", 0777);
  /* another LPZ already hooked this game (a second launcher still alive): leave everything as it is - its log, the crash
   * marker and the settings belong to the running one (p16+p17: the duplicate read the marker as a crash) */
  { pid_t gp = find_game(); uint8_t hk[5];
    if (gp > 0 && !kernel_proc_copyout(gp, HOOK, hk, 5) && memcmp(hk, ORIG, 5)) { notify("LPZ Framegen: already running - restart the console fully to load another version"); return 1; } }
  FILE *f = fopen("/data/lpz/mihawk.txt", "w"); if (!f) return 1;
  setvbuf(f, NULL, _IONBF, 0);
#ifdef NO_LSFG
  { char why[96]; g_has_lsfg = lp_pack_load("/data/lpz/lossless.pack", why, sizeof why); snprintf(g_pack_msg, sizeof g_pack_msg, "%s", why); }   /* Lossless do proprio jogador */
#endif
  settings_load(); player_id_load();
  int guard_bad = -2;   /* the crash marker is acted on once the output size is known (1440p: no downgrade, see below) */
  if (!access(MODE_GUARD, F_OK)) {                     /* a ultima montagem de modo nao chegou aos 15 s: caiu */
    FILE *gm = fopen(MODE_GUARD, "r"); int bad = -1; if (gm) { if (fscanf(gm, "%d", &bad) != 1) bad = -1; fclose(gm); }
    remove(MODE_GUARD);
    guard_bad = bad;
  }
  fprintf(f, "pacote do Lossless (/data/lpz/lossless.pack): %s\n", g_pack_msg);
  pid_t pid = find_game(); fprintf(f, "lpz framegen mihawk " LPZ_VERSION " modo=%d pid=%d passes=%d kernels=%d total=%#llx\n", MODE, pid, MP_NPASSES, MP_NKERNELS, MP_OFF_TOTAL);
  if (pid < 0) { fclose(f); notify("LPZ Framegen: open the game first"); return 1; }
  uint8_t cur[5]; kernel_proc_copyout(pid, HOOK, cur, 5);
  if (memcmp(cur, ORIG, 5)) { fprintf(f, "gancho ocupado\n"); fclose(f); notify("LPZ Framegen: hook already in use"); return 1; }
  /* output size = the game's swapchain: CSettingsManager::ApplySettings copies it into these globals before the video-out
   * init (the launcher starts us after the display buffers are registered). boot3 saida=1440 makes it 2560x1440: the
   * 1440p pipes then replace the 4K ones. Another known size (1080p from another mod) has no pipes: our 4K passes would
   * write past its buffers, so frame gen stays off. 0 (not read) keeps the 4K behaviour of earlier versions. */
  { uint32_t ow = 0, oh = 0;
    if (kernel_proc_copyout(pid, BASE + 0xe7bba84, &ow, 4) || kernel_proc_copyout(pid, BASE + 0xe7bba88, &oh, 4)) ow = oh = 0;
    fprintf(f, "saida do jogo (swapchain): %ux%u\n", ow, oh);
#ifdef LPZ_NATIVO
    if (ow == 2560 && oh == 1440) { lp_set_output(ow, oh); fprintf(f, "saida 1440p: pipes de 2560x1440 (MihawkGen + Guard, captura)\n");
      uint32_t mt[2] = {0, 0};   /* boot3 nativo=1: the video-out mode table constant {3840,2160} became {2560,1440} */
      g_native = !kernel_proc_copyout(pid, BASE + 0x9aaacc0, mt, 8) && mt[0] == 2560 && mt[1] == 1440; g_res_native = g_native;
      fprintf(f, "tabela de modos de video: %ux%u (%s)\n", mt[0], mt[1], g_native ? "1440p nativo: HUD e pos em 2560x1440" : "tela 4K: HUD e pos em 4K");
      if (g_native) fprintf(f, "1440p nativo: Guard sem 'vetores primeiro' (bit 64, preset Sharp): pontos escuros no p31\n"); }
#else
    if (ow == 2560 && oh == 1440) { lp_set_output(ow, oh); fprintf(f, "saida 1440p: pipes de 2560x1440 (MihawkGen + Guard, captura)\n"); }
#endif
    else if (ow && !(ow == 3840 && oh == 2160)) {
      char m[120]; snprintf(m, sizeof m, "LPZ Framegen: game output %ux%u is not supported (4K or 1440p only) - frame gen off", ow, oh);
      fprintf(f, "%s\n", m); fclose(f); notify(m); return 1;
    } }
  if (guard_bad != -2 && lp_out_1440()) {
    /* 1440p: only MihawkGen + Guard has a pipe, so a downgrade would leave a mode that never starts (p27 -> p28: modo=mihawk
     * saved, frame gen refused every launch). The saved mode stays; frame gen is skipped for this one launch only. */
#ifdef DEV_PASSLOG
    fprintf(f, "protecao: o tipo %d caiu na sessao anterior (1440p); DEV_PASSLOG: ignorado, frame gen roda de novo\n", guard_bad);
#else
    fprintf(f, "protecao: o tipo %d caiu na sessao anterior (1440p): frame gen desligada so nesta sessao, modo gravado mantido\n", guard_bad);
    fclose(f); notify("LPZ Framegen: frame gen crashed the game last time - off for this launch only"); return 1;
#endif
  } else if (guard_bad != -2) {
    /* volta para o padrao testado (MihawkGen + Guard, preset Balanced); se foi ele que caiu, MihawkGen sem Guard */
    if (guard_bad == 9) g_set.modo = 0; else g_set.modo = 7;   /* (o preset - correcoes de imagem - nao muda) */
    g_set.fluxo = 0; g_modo_saved = g_set.modo; g_fluxo_saved = 0; settings_save();
    g_guard_msg = guard_bad;
    notify(g_set.modo == 7 ? "LPZ Framegen: the last mode crashed the game - switched back to Balanced (MihawkGen + Guard)"
                           : "LPZ Framegen: MihawkGen + Guard crashed the game - switched to MihawkGen (no Guard)");
  }
  if (lp_out_1440() && !lp_out_ok(want_kind())) {   /* a saved mode without a 1440p pipe: MihawkGen + Guard for this run */
    fprintf(f, "saida 1440p: modo gravado %d sem pipe, nesta sessao MihawkGen + Guard\n", g_set.modo);
    g_set.modo = 7; g_set.fluxo = 0;
  }
  struct mh_state s; memset(&s, 0, sizeof s);
  s.fn_dmsize  = sym(pid, "libkernel.sprx", "sceKernelGetDirectMemorySize");
  s.fn_alloc   = sym(pid, "libkernel.sprx", "sceKernelAllocateDirectMemory");
  s.fn_map     = sym(pid, "libkernel.sprx", "sceKernelMapDirectMemory");
  s.fn_munmap  = sym(pid, "libkernel.sprx", "sceKernelMunmap");
  s.fn_release = sym(pid, "libkernel.sprx", "sceKernelReleaseDirectMemory");
  s.fn_submit  = sym(pid, "libSceAgcDriver.sprx", "sceAgcDriverSubmitDcb");
  s.fn_setflip = kernel_proc_getlong(pid, BASE + 0xa3eb6c0);
  s.pipe_kind = want_kind(); s.size = kind_size(s.pipe_kind); s.mode = MODE;
  /* lista por ponteiro: se a ultima sessao com ela caiu (marcador ainda existe), desliga */
  if (g_ib && !access("/data/lpz/ib_em_teste", F_OK)) { g_ib = 0; settings_save(); fprintf(f, "lista por ponteiro: sessao anterior caiu, desligada\n"); }
  if (g_ib) { FILE *m = fopen("/data/lpz/ib_em_teste", "w"); if (m) fclose(m); } else remove("/data/lpz/ib_em_teste");
  s.use_ib = g_ib; s.margin = 128; s.use_grow = 1;
  fprintf(f, "lista por ponteiro (IB)=%d\n", g_ib);
  s.fn_mmap = sym(pid, "libkernel.sprx", "mmap");
  s.fn_wait = sym(pid, "libSceAgcDriver.sprx", "sceAgcDriverWaitUntilSafeForRendering");
  s.fn_fliprate = MODE == 2 ? sym(pid, "libSceVideoOut.sprx", "sceVideoOutSetFlipRate") : 0;
  s.fn_flipstatus = sym(pid, "libSceVideoOut.sprx", "sceVideoOutGetFlipStatus");
  s.fn_usleep = sym(pid, "libkernel.sprx", "sceKernelUsleep");
  s.fila_max = g_set.fila; s.fg_on = g_set.fg;
  s.mask_c1 = COMBOS[g_set.c_menu].mask; s.mask_c2 = COMBOS[g_set.c_fg].mask;
  for (int i = 0; i < 2; i++) g_game[i] = kernel_proc_getlong(pid, BASE + 0xE3BEE20 + i * 32);
  uint32_t gst[10]; kernel_proc_copyout(pid, MH_CAVE_STATE, gst, sizeof gst);
  g_gen = *(uint64_t *)&gst[2]; s.gen_idx = (int32_t)gst[1];
  fprintf(f, "3o buffer: estado=%u indice=%u va=%#lx; buffers nossos=%u (4o: indice %u, va %#lx)\n", gst[0], gst[1], g_gen,
          gst[9], gst[9] == 2 ? gst[1] + 1 : 0, gst[9] == 2 ? g_gen + 0x2000000 : 0);
  if (gst[0] != 2 || !g_gen) { fclose(f); notify("LPZ Framegen: start the game with lpz_boot3 loaded"); return 1; }
  /* quadro extra: so com o 4o buffer (boot3 da Private). Conta corrente da tela em unidades de 1 atualizacao (16,67 ms) */
  s.gen_idx2 = -1;
  if (gst[9] == 2) {
    /* desligado por padrao: com a GPU no limite (cidade), a rede 2x atrasou o jogo (35 -> 36,6 ms) e piorou.
     * Para testar: criar /data/lpz/quadro_extra */
    g_gen2 = g_gen + 0x2000000; s.gen_idx2 = (int32_t)gst[1] + 1; s.dbl_on = !access("/data/lpz/quadro_extra", F_OK);
    uint64_t a0 = rd_tsc(); usleep(200000); g_tsc_mhz = (rd_tsc() - a0) / 200000.0;
    s.dbl_ticks = (uint64_t)(16.6667 * 1000.0 * g_tsc_mhz);
    fprintf(f, "quadro extra: ligado (relogio %.1f MHz, conta corrente da tela)\n", g_tsc_mhz);
  }
  if (!s.fn_dmsize || !s.fn_alloc || !s.fn_map || !s.fn_munmap || !s.fn_release || !s.fn_submit || !s.fn_setflip || !s.fn_mmap || !s.fn_wait || !g_game[0] || !g_game[1]) {
    fclose(f); notify("LPZ Framegen: unresolved symbol"); return 1;
  }
  /* the memory we borrow must be free: zero, or our own routine/state left by an earlier start in this game session.
   * Another game patch living there would be overwritten and the game would crash (LPZ PR #12) */
  { static uint8_t was[sizeof BLOB], st[0xF00];   /* only the bytes we write: VI-Patch keeps code at 0x936B880, inside MH_BLOB_MAX but past our routine */ int used = 0;
    _Static_assert(sizeof BLOB <= MH_BLOB_MAX, "blob too large for the free code area");
    if (kernel_proc_copyout(pid, MH_BLOB_ADDR, was, sizeof was) || kernel_proc_copyout(pid, MH_STATE_ADDR, st, sizeof st)) { fprintf(f, "falha leitura (area livre)\n"); fclose(f); return 1; }
    if (memcmp(was, BLOB, 20)) for (size_t j = 0; j < sizeof was; j++) used |= was[j];            /* not our routine */
    if (*(uint64_t *)st != MH_MAGIC) for (size_t j = 0; j < sizeof st; j++) used |= st[j];       /* not our state */
    if (used) { fprintf(f, "area de codigo ou estado em uso por outra coisa (outro patch do jogo?)\n"); fclose(f);
                notify("LPZ Framegen: another game patch uses the same memory - remove it and restart the game"); return 1; } }
  /* monta tudo antes de tocar no jogo */
  if (kernel_proc_copyin(pid, &s, MH_STATE_ADDR, sizeof s)) { fprintf(f, "falha estado\n"); fclose(f); return 1; }
  int rc = write_code(pid, MH_BLOB_ADDR, BLOB, sizeof BLOB);
  uint8_t chk[16]; kernel_proc_copyout(pid, MH_BLOB_ADDR, chk, 16);
  if (rc || memcmp(chk, BLOB, 16)) { fprintf(f, "falha blob\n"); fclose(f); notify("LPZ Framegen: injection failed"); return 1; }
  uint64_t magic = MH_MAGIC; kernel_proc_copyin(pid, &magic, MH_STATE_ADDR, 8);
  int32_t rel = (int32_t)(MH_BLOB_ADDR - (HOOK + 5));
  uint8_t mine[5] = {0xe8}; memcpy(mine + 1, &rel, 4);
  rc = write_code(pid, HOOK, mine, 5); fprintf(f, "gancho rc=%d\n", rc);
  /* gancho do controle: troca o ponteiro do scePadReadState na GOT do jogo */
  uint64_t pad_orig = kernel_proc_getlong(pid, MH_PAD_GOT), pad_mine = MH_BLOB_ADDR + BLOB_PAD_OFF;
  int pad_rc = -1;
  if (pad_orig && pad_orig != pad_mine) {
    kernel_proc_copyin(pid, &pad_orig, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, fn_padread), 8);
    pad_rc = write_code(pid, MH_PAD_GOT, &pad_mine, 8);
  }
  fprintf(f, "controle: scePadReadState=%#lx gancho rc=%d\n", pad_orig, pad_rc);
#define RD() kernel_proc_copyout(pid, MH_STATE_ADDR, &s, sizeof s)
#define SETI(field, val) do { int32_t _v = (val); kernel_proc_copyin(pid, &_v, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, field), 4); } while (0)
  int i;
  int alive = 1;
  for (i = 0; i < 50; i++) { usleep(100000); alive = !RD(); if (!alive || s.stage == 3 || s.stage < 0) break; }
  if (!alive) {   /* the game's memory can no longer be read: it crashed or closed. Nothing to uninstall in a dead process */
    fprintf(f, "jogo sumiu apos %d ms durante a montagem\n", (i + 1) * 100);
    fclose(f); notify("LPZ Framegen: the game closed while frame generation was starting"); return 1;
  }
  fprintf(f, "alocacao: stage=%d fmt=%d rc_alloc=%#x rc_map=%#x va=%#lx stg=%#lx\n", s.stage, s.fmt, s.rc_alloc, s.rc_map, s.va, s.stg);
  g_disp_fmt = s.fmt == 24 ? 50u : 56u;
  g_hdr = s.fmt == 24; g_hdr_now = g_hdr;   /* HDR: os buffers de tela (os do jogo e o nosso) sao palavras 2:10:10:10, em PQ */
  if (g_hdr) { fprintf(f, "HDR: buffers de tela de 10 bits (formato 24), descritores como 2_10_10_10; Guard %s\n", g_hdr_guard ? "ligado" : "parado (hdr_guard=0)");
    notify("LPZ Framegen: HDR detected - running in experimental HDR mode. Turn HDR off for the best experience"); }
  if (g_hdr) { apply_live(pid); ui_push(pid); }   /* as chaves do Guard (paradas em HDR) valem antes de montar o pipe */
  g_stg = s.stg;
  if (s.stage == 3 && g_stg) {   /* teste da area de passagem: 64 bytes ida e volta */
    uint8_t t1[64], t2[64]; for (int j = 0; j < 64; j++) t1[j] = (uint8_t)(j * 7 + 1);
    int r1 = kernel_proc_copyin(pid, t1, g_stg, 64), r2 = kernel_proc_copyout(pid, g_stg, t2, 64);
    fprintf(f, "teste passagem: copyin=%d copyout=%d igual=%d\n", r1, r2, !memcmp(t1, t2, 64));
    if (r1 || r2 || memcmp(t1, t2, 64)) g_stg = 0;
  }
  if (g_guard_msg != -2) fprintf(f, "protecao: a montagem do tipo %d caiu na sessao anterior; voltando para o modo %d\n", g_guard_msg, g_set.modo);
  guard_set(s.pipe_kind);
  int ok = s.stage == 3 && g_stg ? pipe_upload(pid, f, &s) : 0;
  /* a start refused with the game still running is not a crash: clear the marker, or the next start would switch this mode
   * off and say it crashed (issue #11) */
  if (!ok && !RD()) { remove(MODE_GUARD); g_guard_on = 0; fprintf(f, "protecao: montagem recusada sem queda (nao e crash), marcador apagado\n"); }
  if (ok && MODE == 1) {
    uint32_t mark = 0;
    uint32_t prog = 0, lastprog = 0;
    for (i = 0; i < 60; i++) {
      usleep(100000); RD(); if (s.stage < 0) break;
      kernel_proc_copyout(pid, g_va + MP_OFF_MARK, &prog, 4);
      if (prog != lastprog) { fprintf(f, "  t=%d00ms etapa concluida=%#x (passe %d)\n", i + 1, prog, (int)prog - 0x1001); lastprog = prog; }
      kernel_proc_copyout(pid, g_va + MP_OFF_MARK + 64, &mark, 4); if (mark == MH_DONE_VALUE) break;
    }
    fprintf(f, "foto: stage=%d rc_submit=%#x marcador=%#x apos %d00 ms\n", s.stage, s.rc_submit, mark, i + 1);
    if (mark == MH_DONE_VALUE) {
      dump(pid, img_addr(MP_IMG_SNAP0), 960 * 540 * 4, "/data/lpz/mh/entrada0.rgba");
      dump(pid, img_addr(MP_IMG_SNAP1), 960 * 540 * 4, "/data/lpz/mh/entrada1.rgba");
      int fin = 0; for (int q = 0; q < MP_NPASSES; q++) if (MP_PASSES[q].mode == 0) fin = q;
      int last_flow = MP_PASSES[fin].img[2], last_mask = MP_PASSES[fin].img[3];
      dump(pid, img_addr(last_flow), MP_IMAGES[last_flow].w * MP_IMAGES[last_flow].h * 8, "/data/lpz/mh/fluxo.rgba16f");
      dump(pid, img_addr(last_mask), MP_IMAGES[last_mask].w * MP_IMAGES[last_mask].h * 8, "/data/lpz/mh/mascara.rgba16f");
      /* quadro gerado: 3840x2160 -> 1920x1080 (um pixel a cada 2) */
      uint8_t *big = malloc(0x1fe0000); uint32_t *half = malloc(1920 * 1080 * 4);
      if (big && half && !kernel_proc_copyout(pid, g_gen, big, 0x1fe0000)) {
        for (int y = 0; y < 1080; y++) for (int x = 0; x < 1920; x++) {
          uint32_t sx = x * 2, sy = y * 2;
          size_t local = ((sy << 4) & 0x70u) ^ ((sy << 5) & 0xf00u) ^ ((sy << 9) & 0x1000u) ^ ((sy << 8) & 0x4000u) ^
                         ((sx << 2) & 0x0cu) ^ ((sx << 5) & 0x380u) ^ ((sx << 4) & 0x400u) ^ ((sx << 6) & 0x800u) ^ ((sx << 9) & 0xa000u);
          size_t off = ((size_t)(sy / 128) * 30 + sx / 128) * 0x10000 + local;
          half[y * 1920 + x] = *(uint32_t *)(big + off);
        }
        FILE *o = fopen("/data/lpz/mh/gerado.rgba", "wb"); if (o) { fwrite(half, 4, 1920 * 1080, o); fclose(o); }
      }
      fprintf(f, "arquivos salvos (fluxo %dx%d)\n", MP_IMAGES[last_flow].w, MP_IMAGES[last_flow].h);
    }
  } else if (ok && MODE == 2) {
#ifdef AUTO
    { char hm[120]; snprintf(hm, sizeof hm, "LPZ Framegen: 60 FPS on. Hold %s to open the menu", COMBOS[g_set.c_menu].name); notify(hm); }
#else
    notify("LPZ Framegen: MihawkGen ON for 30 s");
#endif
    uint64_t lc = 0, lg = 0;
#ifdef AUTO
    /* modo automatico: ligada ate o jogo fechar (o jogo fechando libera tudo sozinho) */
    int t_switch = 0, t_vg_on = 0; uint64_t gen_switch = 0;
    for (int t = 0; ; t++) {
      for (int q = 0; q < 100; q++) {                /* controle: 100 leituras por segundo */
#ifdef DEV_PASSLOG
        if (s.stage == 5 && s.pipe_kind >= 1 && s.pipe_kind <= LP_NPIPES) for (int z = 0; z < 10; z++) { usleep(1000); passlog_poll(pid, &s); }
        else usleep(10000);
#else
        usleep(10000);
#endif
        uint32_t b = 0; kernel_proc_copyout(pid, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, pad_buttons), &b, 4);
        struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
        menu_tick(pid, b, (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000, f);
        menu_present(pid, f, &s, (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
        if (s.stage == 5 && s.pipe_kind >= 1 && s.pipe_kind <= LP_NPIPES && (q & 1) == 0) gpu_time_sample(pid, &s);
      }
      if (t % 10 == 9) gpu_time_report(f);
#ifdef DEV_CYCLE
      /* dev builds: real console GPU cost of each Guard preset in one session. Every 30 s, right after a GPU report (so each
       * 10 s report covers one preset only), the next of Sharp / Performance / Balanced; blur off. Not saved: the saved
       * preset stays what it was (settings_load reapplies it). tools/lpzcheck.py groups the GPU lines by their fx= tag */
      { static const uint32_t CYC[] = {0x43, 0x31, 0x17}; static int ci = -1, t0 = -1;
        if (s.stage == 5 && !g_vg_hold && !g_menu_open && g_set.fg && !g_hdr_now && t % 10 == 9) {
          if (t0 < 0) t0 = t;
          if ((t - t0) % 30 == 0) { ci = (ci + 1) % 3; g_set.fx = (int)CYC[ci]; g_set.blur = 0; ui_push(pid);
                                    fprintf(f, "t=%d ciclo de preset (DEV_CYCLE): fx=%#x\n", t, CYC[ci]); }
        } }
#endif
      if (t % 5 == 2) enforce_needs(pid, f, s.calls);   /* outro patch mexeu em resolucao / motion blur? devolve */
#ifdef LPZ_NATIVO
      if (g_rb_hold && t % 5 == 4 && s.stage == 5) {
        if (!g_ext_addr[0] || !g_ext_addr[1]) ext_scan(pid, f);   /* dropped as not mapped: look again */
        int r = lsfg_rebuild(pid, f, &s); fprintf(f, "t=%d refazer de novo: ok=%d\n", t, r); }
#endif
      {   /* rasgo na tela: o jogo pode pedir troca sem vsync; a rotina no jogo troca por vsync (arquivo /data/lpz/sem_vsync desliga) */
        static uint32_t last_fm = 0xffffffffu, last_fv = 0xffffffffu;
        FILE *sv = fopen("/data/lpz/sem_vsync", "rb"); uint32_t fv = sv ? 0u : 1u, fm = 0; if (sv) fclose(sv);
        if (fv != last_fv) { kernel_proc_copyin(pid, &fv, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, force_vsync), 4); last_fv = fv; }
        kernel_proc_copyout(pid, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, game_flip_mode), &fm, 4);
        if (fm != last_fm) { fprintf(f, "t=%d troca de tela: modo do jogo=%u (%s), forcar vsync=%u\n", t, fm, fm == 1 ? "vsync" : (fm == 2 || fm == 3 || fm == 6) ? "SEM vsync: rasga" : "outro", fv); last_fm = fm; }
      }
      if (g_report_req) {   /* "Report a problem" no menu */
        /* anti-spam: 1 report a cada 15 min e no maximo 3 por dia por console (guardado em /data/lpz/report_envios) */
        time_t now = time(NULL); long last[3] = {0, 0, 0}; int nl = 0;
        FILE *rf = fopen("/data/lpz/report_envios", "r");
        if (rf) { while (nl < 3 && fscanf(rf, "%ld", &last[nl]) == 1) nl++; fclose(rf); }
        int recent = 0, today = 0;
        for (int i = 0; i < nl; i++) { if (now - last[i] < 15 * 60) recent = 1; if (now - last[i] < 24 * 3600) today++; }
        if (recent || today >= 3) {
          snprintf(g_msg, sizeof g_msg, recent ? "  Already sent. Try again in 15 min" : "  Limit reached: 3 reports a day");
          g_report_req = 0; ui_push(pid);
          goto report_done;
        }
        fflush(f); unsigned c = send_report(f); char m[120];
        if (c) { rf = fopen("/data/lpz/report_envios", "w");
          if (rf) { fprintf(rf, "%ld\n", (long)now); for (int i = 0; i < nl && i < 2; i++) fprintf(rf, "%ld\n", last[i]); fclose(rf); } }
        if (c) { snprintf(g_msg, sizeof g_msg, "  Sent! Your ID: %s", g_player_id); snprintf(m, sizeof m, "LPZ Framegen: problem report sent (code %05X). Thanks!", c); }
        else { snprintf(g_msg, sizeof g_msg, "  Couldn't send. Check the internet"); snprintf(m, sizeof m, "LPZ Framegen: couldn't send the report. Check the PS5 internet connection"); }
        notify(m); g_report_req = 0; ui_push(pid);
      }
      report_done:;
      RD(); ov_update(pid, &s);
      if (s.stage == 5 && want_kind() != s.pipe_kind && !g_menu_open && !lp_out_ok(want_kind())) {   /* 1440p: no pipe for that mode */
        static const int K2M0[] = {0, 1, 1, 1, 2, 4, 3, 5, 6, 7};
        fprintf(f, "modo %u sem pipe para a saida %ux%u: fica o modo %u\n", want_kind(), g_out_w, g_out_h, s.pipe_kind);
        g_set.modo = s.pipe_kind <= 9 ? K2M0[s.pipe_kind] : 7;
        snprintf(g_msg, sizeof g_msg, "  Not at 1440p output: %s", MODO_NAME[g_set.modo]); ui_push(pid);
      }
      if (s.stage == 5 && want_kind() != s.pipe_kind && !g_menu_open) {   /* so depois de fechar o menu: nada de modos no caminho */
        guard_set(want_kind());   /* troca de modo pelo menu: desmonta e monta o outro */
        uint32_t old_kind = s.pipe_kind; int r = pipe_switch(pid, f, &s, want_kind());
        snprintf(g_msg, sizeof g_msg, r ? "  Ready: %s" : "  Switch failed: reverting", MODO_NAME[g_set.modo]);
        if (!r) { static const int K2M[] = {0, 1, 1, 1, 2, 4, 3, 5, 6, 7}; g_set.modo = old_kind <= 9 ? K2M[old_kind] : 1; if (old_kind >= 1 && old_kind <= 3) g_set.fluxo = (int)old_kind - 1; pipe_switch(pid, f, &s, old_kind); }
        ui_push(pid);
        RD(); t_switch = t; gen_switch = s.gen_frames;
      }
      if (g_dev_phase != 1 && (g_modo_saved != g_set.modo || g_fluxo_saved != g_set.fluxo) && want_kind() == s.pipe_kind && t - t_switch >= 10 && s.gen_frames > gen_switch + 200) {
        g_modo_saved = g_set.modo; g_fluxo_saved = g_set.fluxo; settings_save(); fprintf(f, "modo %d confirmado e gravado\n", g_set.modo);
      }
      if (g_guard_on && t - g_guard_t >= 15 && s.stage == 5 && s.gen_frames + s.solo_frames > g_guard_frames + 300) { remove(MODE_GUARD); g_guard_on = 0; if (s.pipe_kind < 16) g_kind_ok[s.pipe_kind] = 1; fprintf(f, "protecao: modo %u ok\n", s.pipe_kind); }
      if (!g_guard_on && g_guard_t < 0) { g_guard_t = t; g_guard_frames = s.gen_frames + s.solo_frames; g_guard_on = 1; }
      if (t == 30 && g_ib && s.gen_frames + s.solo_frames > 300) { remove("/data/lpz/ib_em_teste"); fprintf(f, "lista por ponteiro: ok\n"); }
      if (g_hdr) { FILE *hg = fopen("/data/lpz/hdr_sem_guard", "rb"); int on = hg == NULL; if (hg) fclose(hg);   /* arquivo presente: gerador puro em HDR */
        if (on != g_hdr_guard) { g_hdr_guard = on; apply_live(pid); ui_push(pid); fprintf(f, "t=%d HDR: Guard %s (arquivo hdr_sem_guard)\n", t, on ? "ligado" : "parado"); } }
      if (!access("/data/lpz/capturar", F_OK)) { remove("/data/lpz/capturar"); capture(pid, f, &s); RD(); }
      /* Capture (test) mode: 10 captures by itself, 5 s apart, once the game textures are found (no file to create) */
      /* dev builds (WITH_CAP): once per game session, 90 s after frame gen starts in Balanced, switch to Capture by itself,
       * take 10 captures 3 s apart, and switch back to Balanced. Not saved to the config. Off with captura_auto=0, and skipped
       * when capture crashed the game last time (crash marker of kind 5) */
      { static int auto_caps;
        if (g_cap_key == 1 && g_dev_phase != 0) { g_cap_key = 2; notify("LPZ Framegen dev: already captured this session"); }
        if (g_has_cap && g_dev_phase == 0 && g_guard_msg != 5 && s.stage == 5 && !g_vg_hold && !g_menu_open &&
            s.pipe_kind == 9 && ((g_auto_cap && t - t_vg_on >= 90) || g_cap_key == 1)) {
          if (g_cap_key == 1) g_cap_key = 2;
          g_dev_phase = 1; g_dev_modo = g_set.modo; g_set.modo = 4;
          fprintf(f, "t=%d captura automatica: comeco\n", t);
          notify("LPZ Framegen dev: capturing for 30 s - keep doing what you were doing");
        }
        if (s.pipe_kind == 5 && s.stage == 5 && !g_vg_hold && auto_caps < 10 && t % 3 == 0) {
          auto_caps++;
          { char pre[64]; snprintf(pre, sizeof pre, "/data/lpz/cap%d_", ++g_cap_n); cap_once(pid, f, &s, pre, 1); }   /* quiet: one notification at the start and one at the end */
          RD();
          if (auto_caps == 10) {
            if (g_dev_phase == 1) { g_dev_phase = 2; g_set.modo = g_dev_modo; fprintf(f, "t=%d captura automatica: fim, voltando ao modo %d\n", t, g_set.modo);
                                    notify("LPZ Framegen dev: captures done - back to 60 FPS"); }
            else notify("LPZ Framegen: 10 captures done - switch back to Balanced");
          } } }
      if (!access("/data/lpz/gravar", F_OK)) { remove("/data/lpz/gravar"); record(pid, f, &s); RD(); }
      if (t == 20 || (t > 0 && t % 120 == 0)) space_report(f, &s);
      if (g_vg_hold && s.stage == 5 && t % 5 == 0 && s.pipe_kind >= 1 && s.pipe_kind <= LP_NPIPES && LP_PIPES[s.pipe_kind - 1]->need_ext) {
        uint64_t a0 = g_ext_addr[0], a1 = g_ext_addr[1], a2 = g_ext_addr[2];
        if (ext_scan(pid, f) && ext_ready() && ext_fits(LP_PIPES[s.pipe_kind - 1])) {
          int r = (g_ext_addr[0] != a0 || g_ext_addr[1] != a1 || g_ext_addr[2] != a2) ? lsfg_rebuild(pid, f, &s) : 1;
          if (r) { g_vg_hold = 0; apply_live(pid); t_vg_on = t; fprintf(f, "t=%d vetores do jogo prontos: frame gen ligada\n", t);
                   { char hm[120]; snprintf(hm, sizeof hm, "LPZ Framegen: 60 FPS on. Hold %s to open the menu", COMBOS[g_set.c_menu].name); notify(hm); } }
        }
        RD();
      }
      if (!g_vg_hold && t_vg_on >= 0 && (t == t_vg_on + 30 || t == t_vg_on + 120) && s.stage == 5 && s.pipe_kind >= 1 && s.pipe_kind <= LP_NPIPES && LP_PIPES[s.pipe_kind - 1]->need_ext) {
        uint64_t a0 = g_ext_addr[0], a1 = g_ext_addr[1], a2 = g_ext_addr[2];
        fprintf(f, "t=%d nova busca das texturas do jogo\n", t);
#ifdef LPZ_NATIVO
        int sc = ext_scan(pid, f);
        if ((sc && (g_ext_addr[0] != a0 || g_ext_addr[1] != a1 || g_ext_addr[2] != a2) && ext_fits(g_lp)) ||
            (g_native && (!g_ext_addr[0] || !g_ext_addr[1]))) {   /* dropped as not mapped: lsfg_rebuild pauses frame gen */
#else
        if (ext_scan(pid, f) && (g_ext_addr[0] != a0 || g_ext_addr[1] != a1 || g_ext_addr[2] != a2) && ext_fits(g_lp)) {
#endif
          int r = lsfg_rebuild(pid, f, &s); fprintf(f, "  texturas mudaram: tabelas e listas refeitas ok=%d\n", r);
        }
        RD();
      }
      /* profundidade: a GPU conta, a cada quadro, quantas amostras de cada candidata tem conteudo (e[4] a escolhida,
       * e[5] a outra). Dirigindo, a do jogo esta cheia e a outra (do menu) vazia; se a escolhida ficar vazia 2 s e a
       * outra cheia, troca (tabelas refeitas). A que provar conteudo fica preferida nas buscas seguintes. */
      if (!g_vg_hold && s.stage == 5 && s.pipe_kind >= 1 && s.pipe_kind <= LP_NPIPES && LP_PIPES[s.pipe_kind - 1]->need_ext) {
        static int empty, logt = -100; int ei = -1;
        for (uint32_t i = 0; i < g_lp->nimages; i++) if (g_lp->images[i].w == 64 && g_lp->images[i].h == 1 && g_lp->images[i].fmt == 22) ei = (int)i;
        uint32_t mx[6] = {0, 0, 0, 0, 0, 0}, e[6];
        if (ei >= 0) for (int q = 0; q < 12; q++) { if (!kernel_proc_copyout(pid, lp_img_addr(ei), e, 24)) for (int z = 0; z < 6; z++) if (e[z] > mx[z]) mx[z] = e[z]; usleep(3000); }
        uint32_t smp = (mx[0] / 4u) * (mx[1] / 4u);
        if (smp && mx[4] > smp / 5u && !g_dp_good) { g_dp_good = g_ext_addr[1]; fprintf(f, "t=%d profundidade %#lx com conteudo: travada\n", t, g_dp_good); }
        /* reserva (so se a conhecida nao existir nesta sessao): troca uma vez para a que tem conteudo; depois de travada, nunca */
        empty = (!g_dp_good && smp && g_ext_addr[6] && mx[4] < smp / 100u && mx[5] > smp / 20u) ? empty + 1 : 0;
        if (t - logt >= 10) { logt = t; fprintf(f, "t=%d profundidade: escolhida %#lx com conteudo %u, outra %#lx com %u (de %u amostras), mudou %u\n", t, g_ext_addr[1], mx[4], g_ext_addr[6], mx[5], smp, mx[2]); }
        if (empty >= 2) {
          empty = 0;
          uint64_t ta = g_ext_addr[1]; uint32_t tw = g_ext_w[1], th = g_ext_h[1], tsw = g_ext_sw[1], td[8];
          memcpy(td, g_ext_desc[1], sizeof td);
          g_ext_addr[1] = g_ext_addr[6]; g_ext_w[1] = g_ext_w[6]; g_ext_h[1] = g_ext_h[6]; g_ext_sw[1] = g_ext_sw[6]; memcpy(g_ext_desc[1], g_ext_desc[6], sizeof td);
          g_ext_addr[6] = ta; g_ext_w[6] = tw; g_ext_h[6] = th; g_ext_sw[6] = tsw; memcpy(g_ext_desc[6], td, sizeof td);
          int r = lsfg_rebuild(pid, f, &s);
          fprintf(f, "t=%d profundidade vazia (%u de %u): trocada para %#lx, refeito ok=%d\n", t, mx[4], smp, g_ext_addr[1], r);
        }
      }
#ifdef DEV_PASSLOG
      if (find_game() != pid) passlog_report(f);
#endif
      if (find_game() != pid) { fprintf(f, "jogo fechou apos %d s, gerados=%lu\n", t, s.gen_frames); fclose(f); return 0; }
      RD();
      if (t == 10 || t == 30 || t == 90 || (t > 90 && t % 120 == 0)) pace_report(f, &s);
      if (s.stage == 5) trip_sample(&s);
      if (t % 30 == 0) trip_report(f, t, &s);
      if (t % 30 == 5 && s.pipe_kind >= 1 && g_lp->scr_wave) {    /* registrador de scratch do jogo (guardado pela lista) */
        uint32_t tr = 0xdeadbeef; kernel_proc_copyout(pid, s.va + g_lp->off_mark + 0x100, &tr, 4);
        fprintf(f, "t=%d TMPRING do jogo=%#x (o nosso=%#x)\n", t, tr, g_lp->scr_waves | ((g_lp->scr_wave >> 10) << 12));
      }
      if (t % 60) { if (s.stage < 0) break; lc = s.calls; lg = s.gen_frames; continue; }
#else
    for (int t = 0; t < DUR; t++) {
      sleep(1); RD(); ov_update(pid, &s);
      if (t == 10 || t == 25) pace_report(f, &s);
#endif
      fprintf(f, "t=%2d stage=%d chamadas/s=%lu gerados/s=%lu palavras=%u skip(esp=%lu ruim=%lu idx=%lu espera=%lu rc=%#x)\n", t + 1, s.stage,
              s.calls - lc, s.gen_frames - lg, s.last_words, s.skip_space, s.skip_bad, s.skip_idx, s.skip_wait, s.wait_rc);
      lc = s.calls; lg = s.gen_frames;
      if (s.stage < 0) break;
    }
  }
  if (pad_rc == 0) { int r2 = write_code(pid, MH_PAD_GOT, &pad_orig, 8); fprintf(f, "controle devolvido rc=%d\n", r2); }
  SETI(req_stop, 1);
  for (i = 0; i < 50; i++) { usleep(100000); RD(); if (s.stage == 9 || s.stage == -1 || s.stage == -2 || s.stage == -4) break; }
  fprintf(f, "taxa de troca: 60Hz rc=%#x  volta 30Hz rc=%#x  chamadas=%d  60Hz de novo (o jogo tinha voltado a 30 Hz)=%d\n", s.rc_rate, s.rc_rate_back, s.rate_set, s.rate_fix);
  fprintf(f, "parada: stage=%d munmap=%#x release=%#x gerados=%lu\n", s.stage, s.rc_munmap, s.rc_release, s.gen_frames);
  int urc = write_code(pid, HOOK, ORIG, 5);
  kernel_proc_copyout(pid, HOOK, cur, 5);
  fprintf(f, "desinstalado rc=%d original=%d\n", urc, !memcmp(cur, ORIG, 5));
  fclose(f);
  notify(MODE == 1 ? "LPZ Framegen: MihawkGen snapshot ready" : "LPZ Framegen: MihawkGen OFF");
  return 0;
}
