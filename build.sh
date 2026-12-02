#!/bin/bash
# LPZ Framegen - release build in one step (bash: Linux, WSL or Git Bash on Windows).
#
#   PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk ./build.sh            -> build/lpz_framegen.elf
#
# Needs: the ps5-payload-sdk (v0.50 tested), clang + ld.lld + llvm-objcopy + llvm-nm (LLVM 23 tested; set LLVM_BIN
# if they are not on PATH), Python 3. On Windows the SDK's win/ folder supplies prospero-lld.exe for the PS5 link.
#
# Shaders: the compiled shader blobs (*.bin, *.cache, *.txt) are committed, so a normal build does not touch them.
# REBUILD_SHADERS=1 recompiles them first with source/mihawk/compile.sh and source/vg/compile.sh, which need Linux or
# WSL with Mesa RADV (radeon_icd.json) and glslangValidator.
#
# Optional:
#   LPZ_VERSION=...   version string shown in the start-up notification and logs (default: git describe)
#   EXTRA_CFLAGS=...  extra -D flags for the injector (feature flags for test builds)
#   WITH_CAP=1        also build the "Capture (test)" mode (config modo=captura; dumps colour, vectors, depth for the bench)
#   dev flags for EXTRA_CFLAGS (test builds only):
#     -DDEFAULT_MGV   start on the Sharp preset (Guard vectors first) instead of Performance
#     -DDEV_CAPKEY    hold L1+R1+Up for 400 ms: one burst of 10 captures per session (needs WITH_CAP=1)
#     -DDEV_AUTOCAP   the same burst by itself, 90 s after frame gen starts
#     -DDEV_CYCLE     cycle Sharp / Performance / Balanced every 30 s and tag the GPU log lines (tools/lpzcheck.py)
#     -DDEV_PASSLOG   poll the GPU progress mark every 1 ms; when the game dies, log the last pass that finished
#   BOOT3_CFLAGS=...  flags for boot3 (default -DWAIT_FOREVER; empty = as in the v1.1.1 release)
#   NATIVO=0|1        build native 1440p (boot3 patches the video-out mode table when the config has saida=1440; the
#                     value is the default for "nativo=" in the config). Unset: neither boot3 nor the injector has it.
#   OUT=dir           output folder (default build/)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
S="${PS5_PAYLOAD_SDK:?set PS5_PAYLOAD_SDK to your ps5-payload-sdk folder}"
S="$(cd "$S" && pwd)"
NP() { if command -v cygpath >/dev/null; then cygpath -m "$1"; else echo "$1"; fi; }   # native path for a Windows clang
[ -d "$S/win" ] && export PATH="$PATH:$S/win"           # prospero-lld.exe, run by clang for the PS5 link (Windows)
S="$(NP "$S")"; export PS5_PAYLOAD_SDK="$S"   # prospero-lld reads it to find ldscripts/
OUT="${OUT:-$ROOT/build}"; mkdir -p "$OUT"; OUT="$(cd "$OUT" && pwd)"
[ -n "${LLVM_BIN:-}" ] && export PATH="$LLVM_BIN:$PATH"
if [ -z "${PYTHON:-}" ]; then   # skip the Windows Store python3 stub, which exists but does not run
  for p in python3 python; do command -v $p >/dev/null && $p -c 'import sys' 2>/dev/null && { PYTHON=$p; break; }; done
fi
PY="${PYTHON:?no working Python 3 found (set PYTHON)}"
LPZ_VERSION="${LPZ_VERSION:-$(git -C "$ROOT" describe --tags --always --dirty 2>/dev/null || echo unknown)}"
EXTRA_CFLAGS="${EXTRA_CFLAGS:-}"
NATIVO_B3=()
if [ -n "${NATIVO:-}" ]; then
  case "$NATIVO" in 0|1) ;; *) echo "NATIVO must be 0 or 1"; exit 1;; esac
  EXTRA_CFLAGS="$EXTRA_CFLAGS -DLPZ_NATIVO"; NATIVO_B3=(-DNATIVO_DEFAULT=$NATIVO)
fi
for t in clang ld.lld llvm-objcopy llvm-nm; do command -v $t >/dev/null || { echo "missing: $t (set LLVM_BIN)"; exit 1; }; done
echo "LPZ build $LPZ_VERSION  ($(clang --version | head -1))"

# PS5 userland payload flags (same as the SDK's prospero-clang)
PS5CC=(clang --sysroot="$S" -target x86_64-sie-ps5 -isysroot "$S" -isystem "$S/target/include"
       -L "$S/target/lib" -L "$S/target/user/homebrew/lib" -fno-stack-protector -fno-plt -femulated-tls -Wall -O2)
PS5LIBS=(-lc -lkernel_web -lSceLibcInternal -lSceNet -lSceNotification)

# 1. shaders (optional)
if [ "${REBUILD_SHADERS:-0}" = 1 ]; then
  bash "$ROOT/source/mihawk/compile.sh"
  bash "$ROOT/source/vg/compile.sh"
fi

# 2. GPU sequence for Balanced (MihawkGen + Guard): writes source/mihawk/pipe.h, weights.bin, source/lsfg/lsfg_pipe_mg.h
( cd "$ROOT/source/lsfg" && LSFG_MIHAWK=1 LSFG_NAME=MG "$PY" -I -B mklsfg.py )
# the same for a 2560x1440 swapchain (boot3 saida=1440; the injector picks it by the game's output size):
# source/lsfg/lsfg_pipe_mg1440.h, with the shaders from source/shaders/compile1440.sh
( cd "$ROOT/source/lsfg" && LPZ_OUT=1440 LSFG_MIHAWK=1 LSFG_NAME=MG1440 "$PY" -I -B mklsfg.py )
# optional "Capture (test)" mode (no frame gen; 10 dumps of colour, raw motion vectors and depth for the PC bench):
# WITH_CAP=1 -> source/lsfg/lsfg_pipe_lpcap.h (+ lpcap1440.h), -DWITH_CAP
if [ "${WITH_CAP:-0}" = 1 ]; then
  ( cd "$ROOT/source/lsfg" && LSFG_NONE=1 LSFG_NAME=LPCAP "$PY" -I -B mklsfg.py )
  ( cd "$ROOT/source/lsfg" && LPZ_OUT=1440 LSFG_NONE=1 LSFG_NAME=LPCAP1440 "$PY" -I -B mklsfg.py )
  EXTRA_CFLAGS="$EXTRA_CFLAGS -DWITH_CAP"
fi

# 3. menu font and the in-game blob (flip hook)
cd "$ROOT/source/mihawk"
"$PY" -I -B -c "b=open('../menu/font.bin','rb').read();open('font_bin.h','w',newline='').write('#define FONT_LEN %d\nstatic const unsigned char FONT[%d] = {%s};\n'%(len(b),len(b),','.join(str(x) for x in b)))"
clang -target x86_64-unknown-none -ffreestanding -fno-pic -fno-pie -mno-red-zone -fno-stack-protector -fno-builtin \
      -mgeneral-regs-only -fno-jump-tables -O2 -Wall -c blob.c -o "$OUT/blob.o"
ld.lld -m elf_x86_64 -T blob.ld -o "$OUT/blob.elf" "$OUT/blob.o" 2>/dev/null   # -m: MSYS2's lld defaults to MinGW
llvm-objcopy -O binary "$OUT/blob.elf" "$OUT/blob.bin"
BLOB_ADDR=$(awk '$2=="MH_BLOB_ADDR"{sub("ULL","",$3);print $3}' state.h); BLOB_MAX=$(awk '$2=="MH_BLOB_MAX"{sub("ULL","",$3);print $3}' state.h)
grep -qi "\. = $BLOB_ADDR;" blob.ld || { echo "blob.ld does not link at MH_BLOB_ADDR ($BLOB_ADDR)"; exit 1; }
llvm-nm "$OUT/blob.elf" | awk -v a="$BLOB_ADDR" '$3=="mh_pad"{print "#define BLOB_PAD_OFF (0x" $1 " - " tolower(a) ")"}' > blob_off.h
grep -q BLOB_PAD_OFF blob_off.h
"$PY" -I -B -c "import sys;b=open(sys.argv[1],'rb').read();assert len(b)<=int(sys.argv[2],16),(len(b),sys.argv[2]);open('blob_bin.h','w',newline='\n').write('static const unsigned char BLOB[%d] = {%s};\n'%(len(b),','.join(str(x) for x in b)))" "$OUT/blob.bin" "$BLOB_MAX"

# 4. injector (release: AUTO, MODE 2, no Lossless code)
"${PS5CC[@]}" -DMODE=2 -DAUTO -DNO_LSFG -DLPZ_VERSION="\"$LPZ_VERSION\"" $EXTRA_CFLAGS \
    -o "$OUT/lpz_mihawk.elf" main.c weights.c "${PS5LIBS[@]}"

# 5. boot3, waiting for the game forever (what the launcher expects). The v1.1.1 release elf was built WITHOUT
#    -DWAIT_FOREVER: boot3 gave up after 10 minutes, and a game started later got no third buffer that session.
#    BOOT3_CFLAGS= (empty) reproduces the release.
cd "$ROOT/source/boot3"
CLANG=clang OBJCOPY=llvm-objcopy "$PY" -I -B mkcave3.py > /dev/null      # third-buffer routine -> cave.h
"${PS5CC[@]}" -DLPZ_VERSION="\"$LPZ_VERSION\"" ${BOOT3_CFLAGS--DWAIT_FOREVER} ${NATIVO_B3[@]+"${NATIVO_B3[@]}"} -o "$OUT/lpz_boot3.elf" main.c "${PS5LIBS[@]}"

# 6. launcher, embedding the two payloads -> the single release elf
cd "$ROOT/source/auto"
"${PS5CC[@]}" -DLPZ_VERSION="\"$LPZ_VERSION\"" -DBOOT3_ELF="$(NP "$OUT/lpz_boot3.elf")" -DMIHAWK_ELF="$(NP "$OUT/lpz_mihawk.elf")" \
    -o "$OUT/lpz_framegen.elf" main.c "${PS5LIBS[@]}"

ls -l "$OUT"/lpz_*.elf
sha256sum "$OUT/lpz_framegen.elf" 2>/dev/null || true
