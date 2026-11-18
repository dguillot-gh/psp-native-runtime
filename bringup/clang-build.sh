#!/bin/bash
# Build a game host with the drive's llvm-mingw clang, no MSVC/CMake needed
# (the work PC has neither). For reviews: compile, link and run a game outside
# the home build. Home builds keep using .\psp.ps1 -Game <g> -Stage build (MSVC).
#
#   bash psp-native-runtime/bringup/clang-build.sh pw|bbs [corpus-dir]
#   -> $CLANG_OUT/<game>/<game>.exe   (CLANG_OUT defaults to $TEMP/psp-clang-build)
#
# Run it like stage.ps1 does: <exe> <EBOOT.BIN.dec> <disc-files> <max dispatches>,
# e.g. from pwsh:  & $exe "$D\decrypted\EBOOT.BIN.dec" "$D\disc-files" 20000000
#
# Notes (2026-10-29):
# - Generated units compile at -O0 (like home's /Od) in about a minute with 12 jobs.
# - The exe gets a 256 MB stack: clang -O0 frames for the huge generated functions
#   overflow the default (exit C00000FD) where MSVC /Od doesn't.
# - ge_renderer.cpp has one line clang rejects and MSVC accepts (an array bound
#   taken from a local constexpr); a patched copy is compiled instead.
# - KJFS/zlibdec module corpora get the same symbol renames as the CMake build.
set -u
GAME=${1:?usage: clang-build.sh pw|bbs [corpus-dir]}
R=$(cd "$(dirname "$0")/../.." && pwd)
CXX=${CXX:-$R/../recomp-backups/tools-cache/llvm-mingw/bin/clang++.exe}
[ -x "$CXX" ] || CXX=/f/recomp-backups/tools-cache/llvm-mingw/bin/clang++.exe
V=$R/psp-native-runtime/profiles/vcs/host
H=$R/psp-native-runtime/host-shared
INC="-I $R/psp-native-runtime/include -I $V -I $H"
if [ "$GAME" = pw ]; then
  DIR=$R/mgs-peace-walker; DATA=$R/extracted/MetalGearSolidPeaceWalker
  EXTRA_DIRS="$DATA/kjfs-generated $DATA/zlibdec-generated"
  DEFS="-DPSPRECOMP_HAS_KJFS_MODULE=1 -DPSPRECOMP_HAS_ZLIBDEC_MODULE=1"
else
  DIR=$R/kh-bbs; DATA=$R/extracted/KingdomHeartsBirthBySleep
  EXTRA_DIRS=""; DEFS=""
fi
GEN=${2:-$DATA/generated-v2}
[ -f "$GEN/generated_registry.cpp" ] || GEN=$DATA/generated-psprecomp-fixed32k
OUT=${CLANG_OUT:-${TEMP:-/tmp}/psp-clang-build}/$GAME
mkdir -p "$OUT/gen" "$OUT/host" "$OUT/lib"
echo "corpus: $GEN"
echo "output: $OUT"

list="$OUT/gen-list.txt"; : > "$list"
for f in "$GEN"/generated_unit_*.cpp "$GEN/generated_registry.cpp"; do echo "$f|$GEN" >> "$list"; done
for d in $EXTRA_DIRS; do for f in "$d"/*.cpp; do echo "$f|$d" >> "$list"; done; done
compile_one() {
  local f=${1%%|*} inc=${1##*|}
  local mod; mod=$(basename "$(dirname "$f")")
  local o="$OUT/gen/${mod}__$(basename "$f" .cpp).o"
  local ren=""
  case $mod in
    kjfs-generated|zlibdec-generated)
      local p=${mod%%-generated}
      ren="-Dregister_generated_functions=register_${p}_generated_functions -Dregister_generated_unit_0=register_${p}_generated_unit_0 -Drecomp_unit_0000=${p}_recomp_unit_0000 -Drecomp_unit_0000_entry=${p}_recomp_unit_0000_entry";;
  esac
  if [ ! -f "$o" ] || [ "$f" -nt "$o" ]; then
    $CXX -std=c++20 -O0 -w -c $INC -I "$inc" $ren "$f" -o "$o" 2> "$o.err" || { echo "FAIL $f"; head -3 "$o.err"; }
  fi
}
export -f compile_one; export OUT CXX INC
start=$(date +%s)
xargs -P ${JOBS:-12} -I{} bash -c 'compile_one "$@"' _ {} < "$list"
echo "generated: $(ls "$OUT"/gen/*.o | wc -l) objects in $(( $(date +%s) - start )) s"

# GE_BACKEND=vulkan (2026-11-16): the Vulkan backend ported from lcs-recomp replaces DX12. Shaders are compiled
# with the Android NDK's glslc; the import library is made from this PC's own vulkan-1.dll (no Vulkan SDK).
GE_FILE=ge_gpu_backend_dx12.cpp; GE_LIBS="-ld3d12 -ldxgi -ld3dcompiler"
if [ "${GE_BACKEND:-dx12}" = vulkan ]; then
  NDK=${NDK:-${ANDROID_NDK_HOME:?set ANDROID_NDK_HOME (or NDK) to an Android NDK r29: its glslc and Vulkan headers are used}}
  BIN=$(dirname "$CXX")
  mkdir -p "$OUT/vk/gen/vulkan" "$OUT/vk/inc" "$OUT/vk/lib"
  [ -d "$OUT/vk/inc/vulkan" ] || cp -r "$NDK/toolchains/llvm/prebuilt/windows-x86_64/sysroot/usr/include/vulkan" \
    "$NDK/toolchains/llvm/prebuilt/windows-x86_64/sysroot/usr/include/vk_video" "$OUT/vk/inc/"
  PY=${PYTHON:-$R/../recomp-backups/tools-cache/python/tools/python.exe}
  "$PY" -I "$(cygpath -w "$V/vulkan/embed_spirv.py")" "$(cygpath -w "$NDK/shader-tools/windows-x86_64/glslc.exe")" \
    "$(cygpath -w "$V/vulkan")" "$(cygpath -w "$OUT/vk/gen/vulkan/ge_spv.hpp")" || echo "FAIL shaders"
  if [ ! -f "$OUT/vk/lib/libvulkan-1.a" ]; then
    (cd "$OUT/vk/lib" && "$BIN/gendef.exe" - /c/Windows/System32/vulkan-1.dll > vulkan-1.def 2>/dev/null &&
     "$BIN/llvm-dlltool.exe" -m i386:x86-64 -d vulkan-1.def -l libvulkan-1.a) || echo "FAIL vulkan import lib"
  fi
  INC="$INC -DVCS_VULKAN_GE_BACKEND -I $OUT/vk/gen -isystem $OUT/vk/inc"
  GE_FILE=ge_gpu_backend_vulkan.cpp; GE_LIBS="-L$OUT/vk/lib -lvulkan-1"
  rm -f "$OUT/lib/ge_gpu_backend_dx12.o"
else
  rm -f "$OUT/lib/ge_gpu_backend_vulkan.o"
fi
for f in "$DIR"/host/*.cpp; do
  $CXX -std=c++20 -O1 -w -c $INC -I "$DIR/host" -I "$GEN" $DEFS $(for d in $EXTRA_DIRS; do echo -I "$d"; done) "$f" \
    -o "$OUT/host/$(basename "$f" .cpp).o" || echo "FAIL $f"
done
for f in "$H"/*.cpp "$V"/framebuffer_capture.cpp "$V"/vcs_config.cpp "$V"/vcs_fps_overlay.cpp "$V"/vcs_project2dfx.cpp \
         "$V"/vcs_project2dfx_lights.cpp "$V"/vcs_draw_distance_patch.cpp "$V"/vcs_runtime_log.cpp "$V"/texture_replacer.cpp "$V"/$GE_FILE \
         "$R"/psp-native-runtime/src/*.cpp; do
  $CXX -std=c++20 -O1 -w -c $INC "$f" -o "$OUT/lib/$(basename "$f" .cpp).o" || echo "FAIL $f"
done
sed 's/std::array<std::uint32_t, regs.size()> values{};/std::array<std::uint32_t, 23> values{};/' "$V/ge_renderer.cpp" > "$OUT/lib/ge_renderer_clang.cpp"
$CXX -std=c++20 -O1 -w -c $INC "$OUT/lib/ge_renderer_clang.cpp" -o "$OUT/lib/ge_renderer.o"

$CXX -std=c++20 -static "$OUT"/gen/*.o "$OUT"/host/*.o "$OUT"/lib/*.o $GE_LIBS \
  -Wl,--stack,268435456 -o "$OUT/$GAME.exe" 2>&1 | grep -E 'error|undefined|duplicate' | head -20
ls -la "$OUT/$GAME.exe" 2>/dev/null | awk '{print "exe:", $5, "bytes"}'
