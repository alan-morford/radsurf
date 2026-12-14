#!/bin/bash
NSROOT=${NSROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}; case "$NSROOT" in */tests) NSROOT=${NSROOT%/tests};; esac; . "$NSROOT/scripts/settings.sh"
# Build ~/ns/devroot: the TouchPad's own runtime libraries to link against
# (glibc 2.8-era libs + Palm SDL/PDL), plus linker scripts and the
# getauxval/secure_getenv shim that OpenSSL 1.1 needs on this old glibc.
# Needs the TouchPad attached (dev/devput helpers use the Windows novacom.exe).
set -e
. $NSROOT/scripts/env.sh
D=$NSROOT/devroot/lib; mkdir -p $D
NOVA="$NOVACOM"
get() { timeout 60 "$NOVA" $NOVACOM_DEV get "file://$1" > "$D/$2" </dev/null; }
get /lib/ld-2.8.so            ld-linux.so.3
get /lib/libc-2.8.so          libc.so.6
get /lib/libpthread-2.8.so    libpthread.so.0
get /lib/libm-2.8.so          libm.so.6
get /lib/libdl-2.8.so         libdl.so.2
get /lib/librt-2.8.so         librt.so.1
get /lib/libgcc_s.so.1        libgcc_s.so.1
get /usr/lib/libSDL-1.2.so.0.11.2 libSDL-1.2.so.0
# (the original build linked the PDK copy of libpdl.so; the device copy works too)
get /usr/lib/libpdl.so        libpdl.so
get /usr/lib/libGLES_CM.so    libGLES_CM.so
cd $D
ln -sf libSDL-1.2.so.0 libSDL.so; ln -sf libm.so.6 libm.so; ln -sf libdl.so.2 libdl.so
ln -sf librt.so.1 librt.so; ln -sf libgcc_s.so.1 libgcc_s.so
TL=$TC/arm-linux-gnueabi/libc/usr/lib
${CROSS}gcc $ARCHFLAGS -O2 -c $NSROOT/compat/compat.c -o $NSROOT/compat/compat.o
${CROSS}ar rcs libwebcompat.a $NSROOT/compat/compat.o
cat > libc.so <<EOS
OUTPUT_FORMAT(elf32-littlearm)
GROUP ( $D/libc.so.6 $TL/libc_nonshared.a $D/libwebcompat.a AS_NEEDED ( $D/ld-linux.so.3 ) )
EOS
cat > libpthread.so <<EOS
OUTPUT_FORMAT(elf32-littlearm)
GROUP ( $D/libpthread.so.0 $TL/libpthread_nonshared.a )
EOS
echo "devroot ready in $D"
