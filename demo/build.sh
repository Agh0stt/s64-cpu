#!/bin/sh
# demo/build.sh -- builds every demo/probe tool against libS64.a.
# Run `make all` at the repo root FIRST (this needs libS64.a + include/).
set -e
cd "$(dirname "$0")/.."

CC=${CC:-gcc}
CFLAGS="-Wall -Wextra -std=c99 -O2 -I include"

for src in demo/*.c; do
    name=$(basename "$src" .c)
    [ "$name" = "render_ppm" ] && continue   # no libS64 dependency, built separately below
    echo "building demo/$name"
    $CC $CFLAGS "$src" -L. -lS64 -lm -o "demo/$name"
done

echo "building demo/render_ppm (standalone, no libS64 dependency)"
$CC $CFLAGS demo/render_ppm.c -o demo/render_ppm

echo "done -- binaries are in demo/"
