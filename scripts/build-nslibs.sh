#!/bin/bash
NSROOT=${NSROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}; case "$NSROOT" in */tests) NSROOT=${NSROOT%/tests};; esac; . "$NSROOT/scripts/settings.sh"
# Build NetSurf support libraries (static) for the TouchPad + nsgenbind for host
set -e
. $NSROOT/scripts/env.sh
NS=$NSROOT/netsurf-all-3.11
INST=$NS/inst-webos
mkdir -p $INST/include $INST/lib $INST/bin
export PKG_CONFIG_LIBDIR=$INST/lib/pkgconfig:$PREFIX/lib/pkgconfig PKG_CONFIG_PATH=
LIBS="${@:-buildsystem libnslog libwapcaplet libparserutils libcss libhubbub libdom libnsbmp libnsgif librosprite libnsutils libutf8proc libnspsl libsvgtiny libnsfb}"
for L in $LIBS; do
  echo "=== $L"
  CFLAGS="$ARCHFLAGS -O2 $CPPFLAGS_X" LDFLAGS="$LDFLAGS_X" \
  make -C $NS/$L install HOST=arm-linux-gnueabi PREFIX=$INST NSSHARED=$NS/buildsystem \
     Q=@ WARNFLAGS='-Wall -W -Wno-error' DESTDIR= -j$(nproc)
done
if [ -z "$1" ]; then
  echo "=== nsgenbind (host)"
  env -u CFLAGS -u LDFLAGS make -C $NS/nsgenbind install HOST=x86_64-linux-gnu PREFIX=$INST NSSHARED=$NS/buildsystem Q=@ DESTDIR= -j$(nproc)
fi
echo NSLIBS DONE
