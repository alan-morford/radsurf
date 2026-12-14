#!/bin/bash
NSROOT=${NSROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}; case "$NSROOT" in */tests) NSROOT=${NSROOT%/tests};; esac; . "$NSROOT/scripts/settings.sh"
set -e
. $NSROOT/scripts/env.sh
NS=$NSROOT/netsurf-all-3.11
INST=$NS/inst-webos
export PKG_CONFIG_LIBDIR=$INST/lib/pkgconfig:$PREFIX/lib/pkgconfig PKG_CONFIG_PATH=
export PATH=$INST/bin:$PATH
build() {
CFLAGS="$ARCHFLAGS $CPPFLAGS_X -I$INST/include" \
LDFLAGS="$LDFLAGS_X -L$INST/lib -Wl,--allow-shlib-undefined" \
make -C $NS/netsurf CC=arm-linux-gnueabi-gcc BUILD_CC=gcc BUILD_CFLAGS="-I$HOSTLIBS/include" BUILD_LDFLAGS="-L$HOSTLIBS/lib" BUILD_LIBPNG_CFLAGS="-I$HOSTLIBS/include" BUILD_LIBPNG_LDFLAGS="-L$HOSTLIBS/lib -lpng16 -lz -lm" TARGET=framebuffer HOST=arm-linux-gnueabi PREFIX=$INST \
   NSSHARED=$NS/buildsystem Q= -j$(nproc) "$@"
}
build "$@" || true
# nsgenbind can rewrite a binding's .c after make has judged its object up
# to date (seen with Node.bnd): recompile any such object and relink
B=$NS/netsurf/build/arm-linux-gnueabi-framebuffer
stale=0
for f in $B/duktape/*.c; do
  o=$B/build_arm-linux-gnueabi-framebuffer_duktape_$(basename $f .c).o
  if [ -f "$o" ] && [ "$f" -nt "$o" ]; then echo "stale binding object: $o"; rm -f "$o"; stale=1; fi
done
if [ $stale = 1 ] || [ ! -f $NS/netsurf/nsfb ]; then rm -f $NS/netsurf/nsfb; build "$@"; fi
