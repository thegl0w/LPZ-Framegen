// LPZ Framegen - frame gen com os vetores do jogo (vg). Comum a todos os passes.
// Textura do jogo (vetores/profundidade): EW x EH (push). Area desenhada nesta frame (resolucao dinamica):
// EXT[0] x EXT[1] (medida pelo passe vg_ext). Vetores do jogo: pixels de EW x EH, do atual para o anterior.
#extension GL_EXT_samplerless_texture_functions : require
layout(local_size_x = 8, local_size_y = 8) in;
layout(push_constant) uniform Params { int EW, EH; } pc;
const float T = 0.5;   // instante do quadro gerado (0 = anterior, 1 = atual)
// Output (the game's display buffers): 3840x2160 unless compiled for another swapchain (-DOUT_W=2560 -DOUT_H=1440).
// OSI/OSF scale a distance given in 4K output pixels to this output (constants: the 4K build compiles to the same SPIR-V).
// The game's HUD layer stays 3840x2160 at a 1440p swapchain (its post/UI still run at 4K): the 4K build reads it at the
// output pixel, the others map the output pixel onto it by its own size.
#ifndef OUT_W
#define OUT_W 3840
#define OUT_H 2160
#endif
#define OSI(x) ((x) * OUT_W / 3840)
#define OSF(x) ((x) * float(OUT_W) / 3840.0)
// 8x8-block mask of the drawn area (vg_maska/b/c -> vg_guard): grid, and where its planes live in the mask buffer
// (summary, horizontal pass, final mask, reference depth). The 1440p pipes take render sizes up to 2560x1440.
#if OUT_W == 3840
#define MTW 288
#define MTH 162
#define MB1 400000
#define MB2 800000
#define MREF 850000
#else
#define MTW 320
#define MTH 180
#define MB1 470000
#define MB2 940000
#define MREF 1000000
#endif
