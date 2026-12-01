#!/bin/bash
# LPZ Framegen - the shaders that depend on the output size, compiled for a 2560x1440 swapchain (gfx1030 wave32, Mesa RADV
# with the NAVI21 no-op DRM shim, like source/vg/compile.sh). Only these *_1440 / down33 files are written: the 4K shaders
# (committed, partly built by an older Mesa) are not touched. mklsfg.py LPZ_OUT=1440 picks them up.
#   source/vg/out/vg_{maska,maskb,maskc,guard,blur}_1440.{bin,cache,txt}
#   source/mihawk/{rcas,ovmenu,down4k}_1440.{bin,cache,txt}, source/mihawk/down33.* (MihawkGen downsample, taps 3,3)
# Run from WSL/Linux: bash source/shaders/compile1440.sh
set -e
SRC="$(cd "$(dirname "$0")/.." && pwd)"
T=$(mktemp -d)
cp -r "$SRC/vg" "$SRC/mihawk" "$SRC/shaders" "$T/"
sed -i 's/\r$//' "$T"/vg/*.comp "$T"/vg/common.glsl "$T"/mihawk/*.comp
export RADV_PERFTEST=cswave32 VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/radeon_icd.json
SHIM=${AMDGPU_SHIM:-/usr/lib/x86_64-linux-gnu/libamdgpu_noop_drm_shim.so}
[ -f "$SHIM" ] && export LD_PRELOAD="$SHIM" AMDGPU_GPU_ID=NAVI21
D="-DOUT_W=2560 -DOUT_H=1440"
c() { # out_dir name spv bindings push spec
  RADV_DEBUG=shaders MESA_SHADER_CACHE_DISABLE=true python3 "$T/shaders/radvc.py" $3 $4 $5 "$6" > $1/$2.txt 2>&1
  python3 "$T/shaders/disasm2bin.py" $1/$2.txt $1/$2.bin > /dev/null
  RADVC_CACHE=$1/$2.cache python3 "$T/shaders/radvc.py" $3 $4 $5 "$6" > /dev/null 2>&1
  printf "%-16s %6s bytes  scratch=%s\n" $2 $(stat -c %s $1/$2.bin) $(grep -c 'scratch_' $1/$2.txt)
  python3 "$T/shaders/stats.py" $1/$2.txt || true
}
cd "$T/vg"
for X in vg_maska vg_maskb vg_maskc vg_guard vg_blur; do glslangValidator -V --target-env vulkan1.1 $D $X.comp -o $T/$X.spv > /dev/null; done
c "$SRC/vg/out" vg_maska_1440 $T/vg_maska.spv 0,2,2,2,7,7 8 ""
c "$SRC/vg/out" vg_maskb_1440 $T/vg_maskb.spv 7 8 ""
c "$SRC/vg/out" vg_maskc_1440 $T/vg_maskc.spv 7 8 ""
c "$SRC/vg/out" vg_guard_1440 $T/vg_guard.spv 0,2,2,2,2,2,2,7,7,3,7 8 ""
c "$SRC/vg/out" vg_blur_1440  $T/vg_blur.spv  2,2,7,7,3,2 8 ""
cd "$T/mihawk"
glslangValidator -V $D rcas.comp -o $T/rcas.spv > /dev/null
glslangValidator -V $D ovmenu.comp -o $T/ovmenu.spv > /dev/null
glslangValidator -V $D down4k.comp -o $T/down4k.spv > /dev/null
c "$SRC/mihawk" rcas_1440   $T/rcas.spv 3,3 4 ""
c "$SRC/mihawk" ovmenu_1440 $T/ovmenu.spv 3,7,7 0 ""
c "$SRC/mihawk" down4k_1440 $T/down4k.spv 3,3 0 ""
c "$SRC/mihawk" down33 "$SRC/mihawk/nn_downsample.comp.spv" 1,3 8 "3,3"
rm -rf "$T"
