#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Check build rules without writing into the developer's build tree.
set -eu
unset MAKEFLAGS MFLAGS MAKEOVERRIDES
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' 0
cd "$tmp"
cp "$root/Makefile" "$root/Makefile.common" .
mkdir -p build/unix build/win private tests src deps/libretro deps/musashi deps/softfloat
touch build/unix/keep build/win/keep private/funacan_libretro.so funacan_libretro.so
cp "$root/deps/softfloat/softfloat.mk" deps/softfloat/
make -s platform=unix BUILD_DIR=private clean
test -f build/unix/keep
test -f build/win/keep
test -f funacan_libretro.so
test ! -e private
make -s platform=unix clean
test ! -e funacan_libretro.so
test ! -e build/unix
test -f build/win/keep

printf 'int main() { return 0; }\n' > tests/frontend.cpp
touch deps/libretro/libretro.h
make -s platform=unix BUILD_DIR=private frontend FRONTEND_LIBS=
test -f private/tests/funacan_frontend

# The production core needs SoftFloat headers for a context type, not objects.
make -s -n -C "$root" platform=unix BUILD_DIR="$tmp/core-build" all > core-build.log
if grep -E 'deps/softfloat/[^[:space:]]+\.[co]([[:space:]]|$)' core-build.log; then
    echo 'production core must not compile or link SoftFloat objects' >&2
    exit 1
fi

# Recover with no generated executable, both from a missing header alone
# and from both generated files missing. Explicit parallel requests must
# generate the tables only once.
cp -p "$root/deps/musashi/m68k_in.c" "$root/deps/musashi/m68kmake.c" \
    "$root/deps/musashi/m68kops.c" deps/musashi/
for missing in header both; do
    rm -f deps/musashi/m68kops.h deps/musashi/m68kmake
    if test "$missing" = both; then rm deps/musashi/m68kops.c; fi
    make -s -j4 deps/musashi/m68kops.c deps/musashi/m68kops.h > generation.log
    test "$(grep -c 'Generated' generation.log)" -eq 1
    cmp "$root/deps/musashi/m68kops.h" deps/musashi/m68kops.h
    cmp "$root/deps/musashi/m68kops.c" deps/musashi/m68kops.c
done
echo 'build isolation tests passed'
