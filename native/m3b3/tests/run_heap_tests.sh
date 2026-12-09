#!/bin/bash
# heap.cpp on the host: the large-block reuse (heap_reuse_test.cpp), the compile arena with its extra arenas
# (heap_arena_test.cpp: the size classes, then again with the merging allocator) and the merging allocator against a
# shadow model (heap_merge_test.cpp). heap.cpp's allocator is renamed (lsfg_malloc, ...) so the test program keeps
# glibc's.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
T="$(mktemp -d)"
trap 'rm -rf "$T"' EXIT
CXX="${CXX:-g++}"
"$CXX" -O1 -std=c++17 -I"$HERE/.." -c -DLSFG_HEAP_TEST -Dmalloc=lsfg_malloc -Dfree=lsfg_free -Dcalloc=lsfg_calloc -Drealloc=lsfg_realloc \
    -Dposix_memalign=lsfg_posix_memalign -Daligned_alloc=lsfg_aligned_alloc -Dmemalign=lsfg_memalign \
    "$HERE/heap.cpp" -o "$T/heap.o"
for t in heap_reuse_test heap_arena_test heap_merge_test; do
    "$CXX" -O1 -std=c++17 "$HERE/tests/$t.cpp" "$T/heap.o" -o "$T/$t" -lpthread
    "$T/$t"
done
"$T/heap_arena_test" merge
