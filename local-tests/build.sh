#!/bin/bash
# Local unit tests, not meant to be pushed: compiles the product files listed in SOURCES as they are, with the test, and runs it.
# usage: build.sh <kodi source tree> <build folder>; JOBS = compilers at once. Everything these files need and nothing defines is
# replaced by a stub (stubs.s), so no Kodi build is needed: a test that gets into other code stops and names the function.
# Runs in the container image localhost/kodi-master, see ~/upstream-prs/run/unit-tests.sh
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); tree=$(cd "$1" && pwd); mkdir -p "$2/inc/amcodec" "$2/inc/EGL"; out=$(cd "$2" && pwd)
# headers that a Kodi build generates or that only a CoreELEC build has; their content is not used here
: > "$out/inc/DllPaths_generated.h"; : > "$out/inc/amcodec/codec.h"
echo 'typedef EGLBoolean (*PFNEGLGETSYNCVALUESCHROMIUMPROC)(EGLDisplay, EGLSurface, EGLuint64KHR*, EGLuint64KHR*, EGLuint64KHR*);' > "$out/inc/EGL/eglextchromium.h"
flags=(-std=c++20 -O1 -g1 -w -ftrivial-auto-var-init=pattern -DTARGET_POSIX -DTARGET_LINUX -DHAS_GLES=3 -D_GNU_SOURCE
  -I"$out/inc" -I"$tree/xbmc" -I"$tree" -I"$tree/lib" -I"$tree/xbmc/platform/linux" -I"$tree/xbmc/platform/posix" -I"$tree/xbmc/cores/VideoPlayer"
  -I/usr/include/libdrm -I/usr/include/libxml2 -I/usr/include/freetype2)
mapfile -t product < <(grep -v '^#' "$here/SOURCES"); tests=("$here"/*.cpp)
{ for f in "${product[@]}"; do printf '%s\0%s\0' "$tree/$f" "$out/$(basename "$f" .cpp).o"; done
  for f in "${tests[@]}"; do printf '%s\0%s\0' "$f" "$out/$(basename "$f" .cpp).o"; done; } |
  xargs -0 -n 2 -P "${JOBS:-2}" sh -c 'in=$1; o=$2; shift 2; extra=; case "$in" in */local-tests/*) extra=-fno-access-control;; esac; exec g++ '"$(printf '%q ' "${flags[@]}")"' $extra -c "$in" -o "$o"' sh
objects=(); for f in "${product[@]}" "${tests[@]}"; do objects+=("$out/$(basename "$f" .cpp).o"); done
libs=(-lgtest -lEGL -lGLESv2 -lfmt -lspdlog -lpthread)
nm -uP "${objects[@]}" | awk 'NF > 1 && $2 == "U" {print $1}' | sort -u > "$out/wanted"
{ nm --defined-only -P "${objects[@]}" | awk 'NF > 1 {print $1}'
  nm --defined-only -P /usr/lib/x86_64-linux-gnu/libgtest.a 2>/dev/null | awk 'NF > 1 {print $1}'
  for l in EGL GLESv2 fmt spdlog stdc++ c m gcc_s; do f=$(g++ -print-file-name=lib$l.so); [ -f "$f" ] && ! grep -qI 'GNU ld script' "$f" || f=$(ls /usr/lib/x86_64-linux-gnu/lib$l.so.* /lib/x86_64-linux-gnu/lib$l.so.* 2>/dev/null | head -1); nm -D --defined-only -P "$f" | awk '{sub(/@.*/, "", $1); print $1}'; done
  echo _GLOBAL_OFFSET_TABLE_; echo __dso_handle; } | sort -u > "$out/defined"
comm -23 "$out/wanted" "$out/defined" | grep -v '^__real_\|^__wrap_' > "$out/missing" || true
# the default constructors and destructors of globals, which headers create before main(), do nothing
{ grep '[CD][12]Ev$' "$out/missing" | while read -r s; do printf '.globl "%s"\n"%s": ret\n' "$s" "$s"; done || true
  grep -v '[CD][12]Ev$' "$out/missing" | while read -r s; do printf '.globl "%s"\n.text\n"%s": lea 1f(%%rip), %%rdi\njmp NotReplaced\n.section .rodata\n1: .asciz "%s"\n' "$s" "$s" "$s"; done; echo '.section .note.GNU-stack,"",@progbits'; } > "$out/stubs.s"
wrap=$(nm --defined-only -P "${objects[@]}" | awk '$1 ~ /^__wrap_/ {sub("__wrap_", "", $1); printf "-Wl,--wrap=%s ", $1}')
g++ -o "$out/test" "${objects[@]}" "$out/stubs.s" $wrap "${libs[@]}"
export KODI_SHADERS="$tree/system/shaders/"
rc=0
timeout -k 5 300 "$out/test" --gtest_color=no --gtest_filter='-*/GLES2' || rc=1
MESA_GLES_VERSION_OVERRIDE=2.0 timeout -k 5 300 "$out/test" --gtest_color=no --gtest_filter='*/GLES2' || rc=1
exit $rc
