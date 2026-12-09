#!/bin/bash
# heap.cpp on the host: the large-block reuse (heap_reuse_test.cpp), the compile arena with its extra arenas
# (heap_arena_test.cpp: the size classes, then again with the merging allocator) and the merging allocator against a
# shadow model (heap_merge_test.cpp), and the compile abort (heap_abort_test.cpp). heap.cpp's allocator is renamed (lsfg_malloc, ...) so the test program keeps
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
# the compile abort (heap_abort_test.cpp): each case a process of its own (an abort is for the rest of the session);
# the test writes heap.cpp's notes where VIVR_DIR points, so heap.cpp is built once more with a folder of its own
mkdir -p "$T/inc" "$T/vivr"
printf '#pragma once\n#define VIVR_DIR "%s/vivr/"\n#define VIVR_DIR_NAME "%s/vivr"\n' "$T" "$T" > "$T/inc/vivr_dir.h"
"$CXX" -O1 -std=c++17 -I"$T/inc" -c -DLSFG_HEAP_TEST -Dmalloc=lsfg_malloc -Dfree=lsfg_free -Dcalloc=lsfg_calloc -Drealloc=lsfg_realloc \
    -Dposix_memalign=lsfg_posix_memalign -Daligned_alloc=lsfg_aligned_alloc -Dmemalign=lsfg_memalign \
    "$HERE/heap.cpp" -o "$T/heap_notes.o"
"$CXX" -O1 -std=c++17 "$HERE/tests/heap_abort_test.cpp" "$T/heap_notes.o" -o "$T/heap_abort_test" -lpthread
for mode in classes merge; do
    for how in real test; do
        "$T/heap_abort_test" "$mode" "$how"
    done
done
grep -h "COMPILE" "$T/vivr/ps5-heap.txt" | tail -n 1 # the last case's note (each process starts the file anew)
