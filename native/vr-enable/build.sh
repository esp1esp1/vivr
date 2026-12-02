#!/bin/bash
# Build vr-enable.elf (vr_enable.c + SQLite). SQLite is fetched, pinned and checked, not stored in the repo:
#   PS5_PAYLOAD_SDK=~/opt/ps5-payload-sdk bash native/vr-enable/build.sh
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SDK=${PS5_PAYLOAD_SDK:?set PS5_PAYLOAD_SDK to the ps5-payload-sdk}
VER=3540100 # SQLite 3.54.1 (public domain)
SHA3=92281c86e2957f9b9305890f9ac04204caa7b677cc868dc326d942689df28e30 # sqlite.org/download.html
SRC="$HERE/.sqlite"
mkdir -p "$SRC"
if [ ! -f "$SRC/sqlite-amalgamation-$VER/sqlite3.c" ]; then
  curl -sSfL -o "$SRC/sqlite.zip" "https://www.sqlite.org/2026/sqlite-amalgamation-$VER.zip"
  got=$(python3 -c "import hashlib,sys;print(hashlib.sha3_256(open(sys.argv[1],'rb').read()).hexdigest())" "$SRC/sqlite.zip")
  [ "$got" = "$SHA3" ] || { echo "FAIL: sqlite-amalgamation-$VER.zip SHA3-256 $got, expected $SHA3" >&2; exit 1; }
  (cd "$SRC" && unzip -oq sqlite.zip)
fi
"$SDK/bin/prospero-clang" -Wall -Werror -O2 -I"$SRC/sqlite-amalgamation-$VER" \
  -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_DEFAULT_MEMSTATUS=0 -DSQLITE_DQS=0 \
  -o "$HERE/vr-enable.elf" "$HERE/vr_enable.c" -x c -w "$SRC/sqlite-amalgamation-$VER/sqlite3.c"
ls -l "$HERE/vr-enable.elf"
