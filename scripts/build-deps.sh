#!/bin/bash
NSROOT=${NSROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}; case "$NSROOT" in */tests) NSROOT=${NSROOT%/tests};; esac; . "$NSROOT/scripts/settings.sh"
# Cross-build static third-party deps for NetSurf/webOS into $PREFIX
set -e
. $NSROOT/scripts/env.sh
J=$(nproc)
mkdir -p $PREFIX/lib/pkgconfig $PREFIX/include
B=$NSROOT/deps/build; mkdir -p $B; cd $B
export CC=${CROSS}gcc AR=${CROSS}ar RANLIB=${CROSS}ranlib STRIP=${CROSS}strip
export CFLAGS="$ARCHFLAGS -O2 -fPIC $CPPFLAGS_X"
export CPPFLAGS="$CPPFLAGS_X"
export LDFLAGS="$LDFLAGS_X"
export PKG_CONFIG_LIBDIR=$PREFIX/lib/pkgconfig PKG_CONFIG_PATH=
step() { echo "=== $1"; }
x() { rm -rf $1; tar xf $NSROOT/deps/$2; cd $1; }

if [ ! -f $PREFIX/lib/libz.a ]; then step zlib; x zlib-1.3.1 zlib-1.3.1.tar.gz
  CHOST=arm-linux-gnueabi ./configure --prefix=$PREFIX --static; make -j$J; make install; cd $B; fi

if [ ! -f $PREFIX/lib/libpng16.a ]; then step libpng; x libpng-1.6.44 libpng-1.6.44.tar.xz
  ./configure --host=arm-linux-gnueabi --prefix=$PREFIX --disable-shared --enable-static --enable-arm-neon=no
  make -j$J; make install; cd $B; fi

if [ ! -f $PREFIX/lib/libjpeg.a ]; then step jpeg; x jpeg-9f jpegsrc.v9f.tar.gz
  ./configure --host=arm-linux-gnueabi --prefix=$PREFIX --disable-shared --enable-static
  make -j$J; make install; cd $B; fi


if [ ! -f $PREFIX/lib/libssl.a ]; then step openssl; x openssl-1.1.1w openssl-1.1.1w.tar.gz
  CC=gcc AR=ar RANLIB=ranlib ./Configure linux-armv4 --cross-compile-prefix=$CROSS --prefix=$PREFIX \
     --openssldir=/etc/ssl no-shared no-tests no-afalgeng no-async no-engine no-dso \
     -D_GNU_SOURCE $ARCHFLAGS -fPIC -L$DEVROOT/lib -Wl,-rpath-link=$DEVROOT/lib
  make -j$J build_libs; make install_dev; cd $B; fi

if [ ! -f $PREFIX/lib/libbrotlidec.a ]; then step brotli; x brotli-1.1.0 brotli-1.1.0.tar.gz
  # decoder only, built by hand (no cmake needed)
  for f in c/common/*.c c/dec/*.c; do $CC $CFLAGS -Ic/include -c $f -o $(basename $f .c).o; done
  $AR rcs libbrotlicommon.a constants.o context.o dictionary.o platform.o shared_dictionary.o transform.o
  $AR rcs libbrotlidec.a bit_reader.o decode.o huffman.o state.o
  cp libbrotlicommon.a libbrotlidec.a $PREFIX/lib/; cp -r c/include/brotli $PREFIX/include/
  printf 'prefix=%s\nlibdir=${prefix}/lib\nincludedir=${prefix}/include\nName: libbrotlicommon\nDescription: brotli\nVersion: 1.1.0\nLibs: -L${libdir} -lbrotlicommon\nCflags: -I${includedir}\n' $PREFIX > $PREFIX/lib/pkgconfig/libbrotlicommon.pc
  printf 'prefix=%s\nlibdir=${prefix}/lib\nincludedir=${prefix}/include\nName: libbrotlidec\nDescription: brotli\nVersion: 1.1.0\nRequires.private: libbrotlicommon\nLibs: -L${libdir} -lbrotlidec\nLibs.private: -lbrotlicommon\nCflags: -I${includedir}\n' $PREFIX > $PREFIX/lib/pkgconfig/libbrotlidec.pc
  cd $B; rm -f $PREFIX/lib/libcurl.a; fi

# after brotli: web fonts (.woff2) need it
if [ ! -f $PREFIX/lib/libfreetype.a ]; then step freetype; x freetype-2.13.3 freetype-2.13.3.tar.xz
  BROTLI_CFLAGS="-I$PREFIX/include" BROTLI_LIBS="-L$PREFIX/lib -lbrotlidec -lbrotlicommon" \
  ./configure --host=arm-linux-gnueabi --prefix=$PREFIX --disable-shared --enable-static \
    --with-zlib=yes --with-png=yes --with-bzip2=no --with-harfbuzz=no --with-brotli=yes
  make -j$J; make install; cd $B; fi

if [ ! -f $PREFIX/lib/libwebp.a ]; then step libwebp; x libwebp-1.5.0 libwebp-1.5.0.tar.gz
  ./configure --host=arm-linux-gnueabi --prefix=$PREFIX --disable-shared --enable-static \
    --disable-libwebpmux --disable-libwebpdemux --disable-libwebpextras --disable-gl --disable-sdl \
    --disable-png --disable-jpeg --disable-tiff --disable-gif --disable-wic --enable-neon=no
  make -j$J -C sharpyuv; make -C sharpyuv install; make -j$J -C src; make -C src install; cd $B; fi

if [ ! -f $PREFIX/lib/libnghttp2.a ]; then step nghttp2; x nghttp2-1.64.0 nghttp2-1.64.0.tar.xz
  ./configure --host=arm-linux-gnueabi --prefix=$PREFIX --disable-shared --enable-static --enable-lib-only \
    --disable-python-bindings --without-libxml2 --without-jemalloc
  make -j$J; make install; cd $B; fi

if [ ! -f $PREFIX/lib/libcurl.a ]; then step curl; x curl-8.11.1 curl-8.11.1.tar.xz
  patch -p1 < $NSROOT/deps/patches/curl-8.11.1-ws-fragments.patch
  LIBS="-lpthread -ldl" ./configure --host=arm-linux-gnueabi --prefix=$PREFIX --disable-shared --enable-static \
    --with-openssl=$PREFIX --with-zlib=$PREFIX --without-libpsl --with-brotli=$PREFIX --without-zstd \
    --without-libidn2 --with-nghttp2=$PREFIX --without-libssh2 --disable-ldap --disable-ldaps --disable-rtsp \
    --disable-dict --disable-telnet --disable-tftp --disable-pop3 --disable-imap --disable-smtp \
    --disable-gopher --disable-mqtt --disable-manual --disable-docs --enable-threaded-resolver \
    --with-ca-bundle=/etc/ssl/certs/ca-certificates.crt --with-ca-path=/etc/ssl/certs
  make -j$J -C lib; make -C lib install; make -C include install; make install-pkgconfigDATA; cd $B; fi
if [ ! -f $PREFIX/lib/libexpat.a ]; then step expat; x expat-2.6.4 expat-2.6.4.tar.xz
  ./configure --host=arm-linux-gnueabi --prefix=$PREFIX --disable-shared --enable-static --without-docbook --without-examples --without-tests --without-getrandom --without-sys-getrandom
  make -j$J; make install; cd $B; fi
if [ ! -f $PREFIX/lib/libqjs.a ]; then step quickjs-ng
  # patched copy (JS_NetSurfSetGlobals) kept in deps/qjs; not -fPIC: the
  # interpreter loop is 10-20% faster without
  rm -rf qjs; mkdir qjs; cd qjs; Q=$NSROOT/deps/qjs/quickjs-0.10.1
  for f in quickjs libregexp libunicode cutils xsum; do $CC ${CFLAGS/-fPIC/} -std=gnu11 -D_GNU_SOURCE -c $Q/$f.c -o $f.o; done
  $AR rcs libqjs.a *.o; cp libqjs.a $PREFIX/lib/; mkdir -p $PREFIX/include/quickjs; cp $Q/quickjs.h $PREFIX/include/quickjs/
  cd $B; fi
if [ ! -f $PREFIX/lib/libwasm3.a ]; then step wasm3
  # WebAssembly interpreter (MIT), kept in deps/wasm3 with our changes (marked
  # NetSurf) and a native-code translator, m3_jit.c; not -fPIC, like the JavaScript engine
  rm -rf wasm3; mkdir wasm3; cd wasm3; W=$NSROOT/deps/wasm3/source
  for f in bind code compile core env exec function info jit module parse validate; do $CC ${CFLAGS/-fPIC/} ${WASM_OPT:-} -DNDEBUG -fomit-frame-pointer -std=gnu11 -c $W/m3_$f.c -o m3_$f.o; done
  $AR rcs libwasm3.a *.o; cp libwasm3.a $PREFIX/lib/; mkdir -p $PREFIX/include/wasm3; cp $W/*.h $PREFIX/include/wasm3/
  cd $B; fi
echo DEPS DONE
