#!/bin/bash
NSROOT=${NSROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}
# Download the third-party source tarballs build-deps.sh needs into deps/.
set -e
cd "$NSROOT/deps"
get() { [ -f "$2" ] || curl -fL -o "$2" "$1"; }
get https://zlib.net/fossils/zlib-1.3.1.tar.gz zlib-1.3.1.tar.gz
get https://download.sourceforge.net/libpng/libpng-1.6.44.tar.xz libpng-1.6.44.tar.xz
get https://www.ijg.org/files/jpegsrc.v9f.tar.gz jpegsrc.v9f.tar.gz
get https://www.openssl.org/source/old/1.1.1/openssl-1.1.1w.tar.gz openssl-1.1.1w.tar.gz
get https://github.com/google/brotli/archive/refs/tags/v1.1.0.tar.gz brotli-1.1.0.tar.gz
get https://download.savannah.gnu.org/releases/freetype/freetype-2.13.3.tar.xz freetype-2.13.3.tar.xz
get https://storage.googleapis.com/downloads.webmproject.org/releases/webp/libwebp-1.5.0.tar.gz libwebp-1.5.0.tar.gz
get https://curl.se/download/curl-8.11.1.tar.xz curl-8.11.1.tar.xz
get https://github.com/nghttp2/nghttp2/releases/download/v1.64.0/nghttp2-1.64.0.tar.xz nghttp2-1.64.0.tar.xz
get https://github.com/libexpat/libexpat/releases/download/R_2_6_4/expat-2.6.4.tar.xz expat-2.6.4.tar.xz
get https://curl.se/ca/cacert.pem cacert.pem
echo "deps fetched into $NSROOT/deps"
