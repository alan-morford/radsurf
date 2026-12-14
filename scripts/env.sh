# Cross-build environment for RadSurf -> HP TouchPad (webOS 3.0.5 / CE 3.x).
# Sourced by the build scripts. Paths below can be overridden in the
# environment or in scripts/local.sh.
: "${NSROOT:=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"
. "$NSROOT/scripts/settings.sh"
# Linaro GCC 7.5 arm-linux-gnueabi (soft-float ABI calls, NEON code)
: "${TC:=$HOME/toolchains/gcc-linaro-7.5.0-2019.12-x86_64_arm-linux-gnueabi}"
# webOS SDK Redux PDK (SDL 1.2 + PDL headers)
: "${PDK:=$NSROOT/webOS-SDK-Redux-0.5.2-Release/pdk}"
# the device's own runtime libraries (scripts/setup-devroot.sh)
: "${DEVROOT:=$NSROOT/devroot}"
# cross-built third-party libraries (scripts/build-deps.sh)
: "${PREFIX:=$NSROOT/stage}"
# host-side build tools/libraries when the system ones are missing or too old
# (bison/m4 for libcss/nsgenbind, libpng for NetSurf's build tools)
: "${HOSTTOOLS:=$NSROOT/host}"
: "${HOSTLIBS:=$NSROOT/hostlibs}"
export TC PDK DEVROOT PREFIX HOSTTOOLS HOSTLIBS
export PATH=$TC/bin:$NSROOT/tools:$PATH
export CROSS=arm-linux-gnueabi-
export ARCHFLAGS="-mcpu=cortex-a8 -mfpu=neon -mfloat-abi=softfp -mthumb"
export CPPFLAGS_X="-D_GNU_SOURCE -U_FORTIFY_SOURCE -D__webos__ -I$PREFIX/include"
export LDFLAGS_X="-L$DEVROOT/lib -Wl,-rpath-link=$DEVROOT/lib -L$PREFIX/lib -Wl,--hash-style=sysv"
if [ -d "$HOSTTOOLS/usr/bin" ]; then
  export PATH=$HOSTTOOLS/usr/bin:$PATH
  export BISON_PKGDATADIR=$HOSTTOOLS/usr/share/bison
  export M4=$HOSTTOOLS/usr/bin/m4
  export LD_LIBRARY_PATH=$HOSTTOOLS/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
fi
